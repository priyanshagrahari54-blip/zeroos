#!/usr/bin/env python3
"""Static lock inventory and ordering audit for the ZEROOS kernel.

Section D of docs/ZEROOS_MASTER/ZEROOS_REMAINING_GAP_CLOSURE.md asks for a
complete lock inventory, a documented rank order, detection of lock-order
inversions, IRQ/NMI/sleep-context rules, and an atomic memory-ordering audit.
Hand-maintained tables drift, so every fact reported here is derived from the
kernel sources and from the single normative rank table in
kernel/lock_core.h.

Model
-----
* A *lock identity* is (file, canonical initialiser expression): the
  expression passed to spinlock_init_rank/kmutex_init_rank/rwlock_init/
  wait_queue_init/kcompletion_init. Every acquire/release expression is
  resolved to one of those identities within the same file: exact match
  first, then unique member-name match; an ambiguous or unknown match is a
  hard error (fail closed), never a silent guess.
* A *call* resolves to a same-file definition first (so two files may each
  have a static helper called `destroy_locked` without cross-contaminating
  the graph), then to every non-static definition of that name.
* Fatal functions (kernel_panic, ksync_panic, ...) do not return, so they are
  not expanded across: a rank inversion across a panic cannot deadlock.
* A function may acquire a lock, release it and re-acquire it (loops and
  retry paths); spans are sequential per lock identity, so each run to the
  next release is audited independently.

Failures (exit status 1)
------------------------
* an unranked spinlock/kmutex initialiser;
* a lock expression that cannot be resolved;
* a nested pair whose inner rank is not strictly greater than the outer rank;
* a direct blocking call while a spinlock is held.

``--write`` regenerates the generated tables inside
docs/ZEROOS_MASTER/LOCKING.md.
"""

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
KERNEL = ROOT / "kernel"
LOCK_CORE_H = KERNEL / "lock_core.h"
LOCKING_DOC = ROOT / "docs/ZEROOS_MASTER/LOCKING.md"

# Certification fixtures are shipped kernel code, so they are inventoried,
# but they deliberately block on kcompletion while holding locks.
TEST_FILES = {"test_block.c", "test_fs.c", "test_fs_malicious.c"}

NORETURN = {
    "kernel_panic", "ksync_panic", "task_context_panic", "halt_exception",
    "cpu_gs_transition_halt", "panic_diagnostics_dump", "zeroos_boot_halt",
}

SLEEP_CALLS = {
    "task_sleep_ticks", "task_sleep_until", "task_yield", "task_block",
    "task_block_irqsave", "wait_queue_block", "wait_queue_commit",
    "kcompletion_wait", "kmutex_lock",
}

ACQ_RE = re.compile(
    r"\b(spin_lock_irqsave|spin_lock|kmutex_lock|rwlock_write_lock|"
    r"rwlock_read_lock|spin_lock_bounded|spin_try_lock|kmutex_trylock|"
    r"rwlock_try_write)\s*\(\s*&([^,()]+?)\s*[,)]"
)
REL_RE = re.compile(
    r"\b(spin_unlock_irqrestore|spin_unlock|kmutex_unlock|"
    r"rwlock_write_unlock|rwlock_read_unlock)\s*\(\s*&([^,()]+?)\s*[,)]"
)
TRY_OPS = {"spin_try_lock", "spin_lock_bounded", "kmutex_trylock",
           "rwlock_try_write"}
CALL_RE = re.compile(r"\b([A-Za-z_][A-Za-z0-9_]*)\s*\(")
# Function-pointer dispatch through an ops table. The audit cannot see these
# with a plain call graph, and that is exactly where the storage order lives
# (vfs holds inode->lock and calls sb->ops->map_page into zjfs fs->lock;
# block holds device->lock and calls ops->submit into port->lock/q->lock).
# A dispatch site is `expr->member(` or `expr.member(` where `member` is a
# member of a table that the same file assigns with `.member=target`.
DISPATCH_RE = re.compile(
    r"(?:->|\.)\s*([A-Za-z_][A-Za-z0-9_]*)\s*\("
)
OPS_ASSIGN_RE = re.compile(
    r"\.([A-Za-z_][A-Za-z0-9_]*)\s*=\s*([A-Za-z_][A-Za-z0-9_]*)\s*[,}]"
)

KEYWORDS = {"if", "for", "while", "switch", "return", "sizeof", "typeof",
            "case", "do", "else", "__asm__", "asm", "volatile", "defined"}
ATOMIC_RE = re.compile(r"__atomic_[a-z_]+\s*\((?P<args>[^;]*)\)")
ORDER_RE = re.compile(r"(__ATOMIC_[A-Z_]+)")
INIT_RE = re.compile(
    r"\b(spinlock_init_rank|spinlock_init|kmutex_init_rank|kmutex_init|"
    r"rwlock_init|wait_queue_init|kcompletion_init)\s*\(\s*&([^,()]+?)\s*[,)]"
)
# A file-scope static lock can be zero-initialised in .bss and ranked by an
# explicit assignment (`net_lock.rank = LOCK_RANK_DEVICE;`) in the owning
# file's boot routine. Such a lock is inventoried from its declaration (the
# identity is the static name) and its rank is read from the assignment.
STATIC_LOCK_RE = re.compile(
    r"^\s*static\s+struct\s+(spinlock|kmutex)\s+([A-Za-z_][A-Za-z0-9_]*)\s*;",
    re.M,
)
RANK_ASSIGN_RE = re.compile(
    r"\b([A-Za-z_][A-Za-z0-9_]*)\.rank\s*=\s*(LOCK_RANK_[A-Z0-9_]+)\s*;"
)
# ksync.c's kmutex/completion internals: the spinlock inside a kmutex or
# kcompletion is taken with spin_lock_irqsave(&mutex->lock). Its rank is the
# concrete mutex's rank, so the static audit has no single value to use. It
# is modelled as LOCK_RANK_INTERNAL (taken and released inside one primitive
# call, never spanning caller code) and every path that nests through it is
# audited against the concrete mutex ranks instead.
# Diagnostic reporting helpers run outside the lock tracker by design (they
# report a violation and continue); they are not expanded so a violation path
# cannot manufacture a fake nesting edge through klog/serial output.
OPAQUE = {
    "spinlock_order_report", "spinlock_track_acquire", "spinlock_track_release",
    "lock_track_acquire", "lock_track_release",
}

# Cross-file aliases for lock expressions that name a shared field rather than
# the declaration site (e.g. fsyscall.c uses the struct vfs_inode mutex that
# vfs.c initialises as slot->lock).
EXPR_ALIASES = {
    ("fsyscall.c", "inode->lock"): ("vfs.c", "slot->lock"),
}

INTERNAL_IDENTITIES = {
    ("ksync.c", "mutex->lock"),
    ("ksync.c", "completion->lock"),
}

def strip_code(text):
    """Remove comments and string/char literals, preserving byte offsets."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("".join("\n" if ch == "\n" else " " for ch in text[i:j]))
            i = j
        elif c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif c in "\"'":
            quote = c
            j = i + 1
            while j < n and text[j] != quote:
                j += 2 if text[j] == "\\" else 1
            j = min(j + 1, n)
            out.append(" " * (j - i))
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def norm_expr(expr):
    """Normalise array subscripts and whitespace: runqueues[cpu].lock ->
    runqueues[].lock, so one identity covers every array slot."""
    e = re.sub(r"\[[^\]]*\]", "[]", expr.strip())
    return re.sub(r"\s+", "", e)


def leaf(expr):
    return re.split(r"->|\.", norm_expr(expr))[-1]


def split_functions(stripped):
    """Yield (name, is_static, body) for each top-level function."""
    funcs = []
    i, n = 0, len(stripped)
    depth = 0
    start = 0
    while i < n:
        c = stripped[i]
        if c == "{":
            if depth == 0:
                header = stripped[start:i]
                m = re.search(r"([A-Za-z_][A-Za-z0-9_]*)\s*\([^;{}]*\)\s*$",
                              header)
                if m and not re.search(r"\b(if|for|while|switch)\s*\(",
                                       header):
                    j = i + 1
                    level = 1
                    while j < n and level:
                        if stripped[j] == "{":
                            level += 1
                        elif stripped[j] == "}":
                            level -= 1
                        j += 1
                    is_static = bool(re.search(r"\bstatic\b", header))
                    funcs.append((m.group(1), is_static, stripped[i:j]))
                    i = j
                    start = i
                    continue
                depth += 1
            else:
                depth += 1
        elif c == "}":
            if depth == 0:
                start = i + 1
            else:
                depth -= 1
        elif c == ";" and depth == 0:
            start = i + 1
        i += 1
    return funcs


def parse_all(paths):
    files = []
    for p in paths:
        raw = p.read_text()
        stripped = strip_code(raw)
        functions = []
        for name, is_static, body in split_functions(stripped):
            functions.append({"file": p.name, "name": name,
                              "static": is_static, "body": body})
        ops = {}
        for m in OPS_ASSIGN_RE.finditer(stripped):
            member, target = m.group(1), m.group(2)
            if target == "0":
                continue
            # Only accept an assignment that names a real function in the
            # kernel (avoids data-member default initialisers such as
            # `.state=TASK_RUNNING` polluting the table).
            ops.setdefault(member, set()).add(target)
        files.append({"path": p, "name": p.name, "raw": raw,
                      "stripped": stripped, "functions": functions,
                      "ops": ops})
    return files


def build_identities(files):
    """Return (identities, unresolved, conflicts).

    identities[(file, canon)] = dict(kind, rank, init_op, expr)
    """
    identities = {}
    unresolved = []
    conflicts = []
    for f in files:
        table = {}
        for m in INIT_RE.finditer(f["stripped"]):
            op = m.group(1)
            expr = norm_expr(m.group(2))
            tail = f["stripped"][m.end():m.end() + 100].split(")", 1)[0]
            rank = None
            if op in ("spinlock_init_rank", "kmutex_init_rank"):
                ids = re.findall(r"[A-Z_][A-Z0-9_]+", tail)
                rank = ids[-1] if ids else None
            kind = {"spinlock_init_rank": "spin", "spinlock_init": "spin",
                    "kmutex_init_rank": "mutex", "kmutex_init": "mutex",
                    "rwlock_init": "rwlock", "wait_queue_init": "wait_queue",
                    "kcompletion_init": "completion"}[op]
            key = expr
            entry = {"kind": kind, "rank": rank, "init_op": op, "expr": expr}
            prev = table.get(key)
            if prev and prev["rank"] != rank:
                conflicts.append((f["name"], key, prev["rank"], rank))
            table[key] = entry
        # Static locks declared without an init call: ranked by an explicit
        # `.rank = LOCK_RANK_...` assignment in the same file, else a conflict.
        assigns = {m.group(1): m.group(2)
                   for m in RANK_ASSIGN_RE.finditer(f["stripped"])}
        for m in STATIC_LOCK_RE.finditer(f["stripped"]):
            name = m.group(2)
            if name in table:
                continue
            kind = {"spinlock": "spin", "kmutex": "mutex"}[m.group(1)]
            table[name] = {"kind": kind, "rank": assigns.get(name),
                           "init_op": "static", "expr": name}
        for key, entry in table.items():
            if entry["rank"] is None and (f["name"], key) in INTERNAL_IDENTITIES:
                entry["rank"] = "LOCK_RANK_INTERNAL"
            identities[(f["name"], key)] = entry
        for key, entry in table.items():
            if entry["kind"] in ("spin", "mutex") and entry["rank"] is None:
                unresolved.append((f["name"], f"unranked initialiser &{key}"))
    return identities, unresolved, conflicts


def resolve_expr(file_name, expr, identities):
    """Resolve an acquire/release expression to a lock identity in the file."""
    canon = norm_expr(expr)
    if (file_name, canon) in identities:
        return (file_name, canon)
    alias = EXPR_ALIASES.get((file_name, canon))
    if alias and alias in identities:
        return alias
    target_leaf = leaf(expr)
    same_file = [k for k in identities
                 if k[0] == file_name and leaf(k[1]) == target_leaf]
    if len(same_file) == 1:
        return same_file[0]
    if len(same_file) > 1:
        # Prefer an unambiguous exact-receiver match, else ambiguous.
        recv = canon.split(".")[0].split("->")[0]
        narrowed = [k for k in same_file
                    if k[1].split(".")[0].split("->")[0] == recv]
        if len(narrowed) == 1:
            return narrowed[0]
        return None
    anywhere = [k for k in identities if leaf(k[1]) == target_leaf]
    if len(anywhere) == 1:
        return anywhere[0]
    return None


def analyse(files, identities):
    """Return (functions_by_key, unresolved_exprs, spans_by_fn)."""
    unresolved = []
    index = {}
    for f in files:
        for fn in f["functions"]:
            index[(fn["file"], fn["name"])] = fn
    by_name = {}
    for f in files:
        for fn in f["functions"]:
            by_name.setdefault(fn["name"], []).append(fn)

    for f in files:
        for fn in f["functions"]:
            body = fn["body"]
            acqs = []
            for m in ACQ_RE.finditer(body):
                if m.group(1) in TRY_OPS:
                    continue
                acqs.append((m.start(), m.group(2).strip()))
            rels = [(m.start(), m.group(2).strip())
                    for m in REL_RE.finditer(body)]
            events = sorted([(p, "a", e) for p, e in acqs] +
                            [(p, "r", e) for p, e in rels])
            spans = []
            open_span = {}
            for pos, kind, expr in events:
                if kind == "a":
                    open_span[expr] = pos
                elif expr in open_span:
                    spans.append((expr, open_span.pop(expr), pos))
            for expr, pos in open_span.items():
                spans.append((expr, pos, len(body)))
            calls = []
            for m in CALL_RE.finditer(body):
                name = m.group(1)
                if name in KEYWORDS:
                    continue
                calls.append((m.start(), name))
            for m in DISPATCH_RE.finditer(body):
                member = m.group(1)
                if member in KEYWORDS:
                    continue
                calls.append((m.start(), "@member:" + member))
            fn["spans"] = spans
            fn["calls"] = calls
            for expr, start, end in spans:
                if resolve_expr(f["name"], expr, identities) is None:
                    unresolved.append((f["name"], fn["name"], expr))
    return index, by_name, unresolved


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--write", action="store_true")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    core = LOCK_CORE_H.read_text()
    ranks = {}
    for m in re.finditer(r"^\s*(LOCK_RANK_[A-Z0-9_]+)\s*=\s*(\d+)", core, re.M):
        ranks[m.group(1)] = int(m.group(2))
    for required in ("LOCK_RANK_UNCLASSIFIED", "LOCK_RANK_INTERNAL"):
        if required not in ranks:
            print(f"lock_inventory: {required} missing from kernel/lock_core.h",
                  file=sys.stderr)
            return 1

    paths = sorted(KERNEL.rglob("*.c"))
    files = parse_all(paths)
    identities, unresolved_init, conflicts = build_identities(files)
    index, by_name, unresolved_exprs = analyse(files, identities)

    # Function-pointer tables: member name -> set of implementing functions
    # (collected across all files, since the table lives in the driver while
    # the dispatch is in the layer above).
    members = {}
    for f in files:
        for member, targets in f["ops"].items():
            for target in targets:
                if target in by_name and (
                        target in index or any(
                            fn["name"] == target for fn in by_name[target])):
                    members.setdefault(member, set()).add(target)

    def _resolve_name(name, file_name):
        local = index.get((file_name, name))
        if local:
            return [local]
        return [cand for cand in by_name.get(name, []) if not cand["static"]]

    # Call resolution: same-file definition first, else all non-static defs.
    # An indirect ops dispatch (`->member(`) resolves to every kernel function
    # assigned to that member in any ops table.
    def callees(fn):
        out = []
        for pos, name in fn["calls"]:
            if name.startswith("@member:"):
                member = name[len("@member:"):]
                for target in members.get(member, ()):
                    # An ops-table target is named explicitly by the table,
                    # so a static driver function is a valid dispatch target.
                    cands = (by_name.get(target, [])
                             if not _resolve_name(target, fn["file"])
                             else _resolve_name(target, fn["file"]))
                    for cand in cands:
                        out.append((pos, cand))
                continue
            for cand in _resolve_name(name, fn["file"]):
                out.append((pos, cand))
        return out

    memo = {}

    def reachable(key, stack=None):
        """All (file, identity) lock pairs any transitive callee may hold."""
        if key in memo:
            return memo[key]
        if stack is None:
            stack = set()
        fn = index.get(key)
        if (fn is None or fn["name"] in NORETURN or fn["name"] in OPAQUE
                or key in stack):
            return set()
        stack.add(key)
        out = set()
        for expr, start, end in fn["spans"]:
            ident = resolve_expr(fn["file"], expr, identities)
            if ident:
                out.add(ident)
        for pos, callee in callees(fn):
            out |= reachable((callee["file"], callee["name"]), stack)
        memo[key] = out
        return out

    nesting = {}
    sleep_violations = []
    for f in files:
        if f["name"] in TEST_FILES:
            continue
        for fn in f["functions"]:
            for expr, start, end in fn["spans"]:
                ident = resolve_expr(f["name"], expr, identities)
                if ident is None:
                    continue
                entry = identities[ident]
                if entry["rank"] == "LOCK_RANK_INTERNAL":
                    continue
                for pos, callee in callees(fn):
                    if not (start < pos < end):
                        continue
                    if (callee["file"], callee["name"]) == (fn["file"], fn["name"]):
                        continue
                    if callee["name"] in NORETURN or callee["name"] in OPAQUE:
                        continue
                    if entry["kind"] != "mutex" and callee["name"] in SLEEP_CALLS:
                        sleep_violations.append(
                            (f"{fn['file']}:{fn['name']}", ident[1],
                             callee["name"]))
                    for inner in reachable((callee["file"], callee["name"])):
                        if inner == ident:
                            continue
                        if identities[inner]["rank"] == "LOCK_RANK_INTERNAL":
                            continue
                        nesting.setdefault((ident, inner), set()).add(
                            f"{fn['file']}:{fn['name']}->{callee['name']}")

    inversions = []
    for (oident, iident), sites in sorted(nesting.items()):
        orank = identities[oident]["rank"]
        irank = identities[iident]["rank"]
        ov = ranks.get(orank) if orank else None
        iv = ranks.get(irank) if irank else None
        if ov is None or iv is None or iv <= ov:
            inversions.append((oident, orank, ov, iident, irank, iv,
                               sorted(sites)[0]))

    # Atomic ordering audit.
    atomics = []
    for f in files:
        for m in ATOMIC_RE.finditer(f["raw"]):
            line = f["raw"][:m.start()].count("\n") + 1
            orders = ORDER_RE.findall(m.group("args") or "")
            atomics.append((f["path"].relative_to(ROOT).as_posix(), line,
                            m.group(0).split("(")[0].strip(),
                            ",".join(orders) if orders else "-"))

    non_irq_spin = []
    for f in files:
        if f["name"] in ("sync.c", "test_block.c", "test_fs.c"):
            continue
        for m in re.finditer(r"(?<![_a-z])spin_lock\s*\(\s*&", f["raw"]):
            line = f["raw"][:m.start()].count("\n") + 1
            non_irq_spin.append((f["path"].relative_to(ROOT).as_posix(), line))

    inventory = []
    for (file_name, canon), entry in sorted(identities.items()):
        inventory.append((file_name, canon, entry["kind"],
                          entry["rank"] or "UNRANKED"))

    if not args.quiet:
        print(f"lock_inventory: {len(inventory)} lock identities, "
              f"{len(nesting)} nesting pairs, {len(atomics)} atomic sites")
        print("nesting (outer -> inner):")
        for (oident, iident), sites in sorted(nesting.items()):
            print(f"  {oident[0]}:{oident[1]} ({identities[oident]['rank']})"
                  f" -> {iident[0]}:{iident[1]} ({identities[iident]['rank']})"
                  f"  [{sorted(sites)[0]}]")

    status = 0
    if conflicts:
        status = 1
        print("CONFLICTING RANKS FOR ONE LOCK IDENTITY:", file=sys.stderr)
        for c in conflicts:
            print(f"  {c}", file=sys.stderr)
    if unresolved_init:
        status = 1
        print("UNRANKED LOCK INITIALISERS:", file=sys.stderr)
        for row in unresolved_init:
            print(f"  {row[0]}: {row[1]}", file=sys.stderr)
    if unresolved_exprs:
        status = 1
        print("UNRESOLVED LOCK EXPRESSIONS:", file=sys.stderr)
        for row in sorted(set(unresolved_exprs)):
            print(f"  {row[0]}:{row[1]} uses &{row[2]}", file=sys.stderr)
    if inversions:
        status = 1
        print("RANK INVERSIONS:", file=sys.stderr)
        for oident, orank, ov, iident, irank, iv, site in inversions:
            print(f"  {oident[0]}:{oident[1]} ({orank}={ov}) -> "
                  f"{iident[0]}:{iident[1]} ({irank}={iv}) at {site}",
                  file=sys.stderr)
    if sleep_violations:
        status = 1
        print("SLEEP UNDER SPINLOCK:", file=sys.stderr)
        for site, lock, callee in sorted(set(sleep_violations)):
            print(f"  {site}: holds {lock} then calls {callee}", file=sys.stderr)

    if args.write:
        write_doc(inventory, nesting, inversions, atomics, identities,
                  non_irq_spin, sleep_violations, unresolved_init, conflicts)
    elif not args.quiet:
        print(f"non-irqsave spin_lock sites: {len(non_irq_spin)}")
        for path, line in non_irq_spin:
            print(f"  {path}:{line}")
    if status == 0 and args.quiet:
        print("lock_inventory: lock ordering audit PASS")
    return status


def replace_block(text, tag, body):
    begin = f"<!-- BEGIN {tag} -->"
    end = f"<!-- END {tag} -->"
    if begin not in text or end not in text:
        raise SystemExit(f"LOCKING.md missing markers for {tag}")
    head, rest = text.split(begin, 1)
    _, tail = rest.split(end, 1)
    return f"{head}{begin}\n{body}{end}{tail}"


def write_doc(inventory, nesting, inversions, atomics, identities,
              non_irq_spin, sleep_violations, unresolved_init, conflicts):
    doc = LOCKING_DOC.read_text()

    lines = ["| File | Lock | Kind | Rank |", "| --- | --- | --- | --- |"]
    for file_name, canon, kind, rank in inventory:
        lines.append(f"| `{file_name}` | `{canon}` | {kind} | `{rank}` |")
    doc = replace_block(doc, "LOCK_INVENTORY", "\n".join(lines) + "\n")

    lines = ["| Outer lock | Rank | Inner lock | Rank | First call site |",
             "| --- | --- | --- | --- | --- |"]
    for (oident, iident), sites in sorted(nesting.items()):
        lines.append(f"| `{oident[0]}:{oident[1]}` | "
                     f"`{identities[oident]['rank']}` | "
                     f"`{iident[0]}:{iident[1]}` | "
                     f"`{identities[iident]['rank']}` | "
                     f"`{sorted(sites)[0]}` |")
    doc = replace_block(doc, "LOCK_NESTING", "\n".join(lines) + "\n")

    by_order = {}
    for path, line, builtin, order in atomics:
        by_order.setdefault(order, []).append(f"`{path}:{line}` `{builtin}`")
    reasons = {
        "__ATOMIC_ACQUIRE": "load side of a lock-free publication / lock acquire",
        "__ATOMIC_RELEASE": "lock-free publication / lock release store",
        "__ATOMIC_ACQ_REL": "read-modify-write that both observes and publishes",
        "__ATOMIC_RELAXED": "statistics counters and spin probing that publish nothing",
        "__ATOMIC_SEQ_CST": "forbidden: no site justifies a total order",
        "-": "order supplied by a helper wrapper",
        "__ATOMIC_ACQUIRE,__ATOMIC_ACQUIRE": "acquire load with an acquire failure order: the caller re-checks the loaded value before using it",
        "__ATOMIC_ACQUIRE,__ATOMIC_RELAXED": "spinlock try-lock compare-exchange: acquire on success, relaxed on the failed probe",
        "__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE": "compare-exchange that observes and publishes on success and re-reads on failure",
        "__ATOMIC_RELEASE,__ATOMIC_RELAXED": "release store with a relaxed failure order (no failure path publishes)",
        "__ATOMIC_ACQ_REL,__ATOMIC_RELAXED": "read-modify-write that publishes on success only",
        "__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST": "forbidden: no site justifies a total order",
    }

    def reason_for(order):
        if order in reasons:
            return reasons[order]
        parts = [p for p in order.split(",") if p]
        if parts and all("SEQ_CST" in p for p in parts):
            return "forbidden: no site justifies a total order"
        if any("SEQ_CST" in p for p in parts):
            return "forbidden: seq-cst is not justified at any site"
        if any(p == "__ATOMIC_RELAXED" for p in parts):
            return "mixed acquire/release with a relaxed failure or probe order"
        return "unreviewed"
    lines = ["| Memory order | Sites | Why it is used |", "| --- | --- | --- |"]
    for order in sorted(by_order):
        lines.append(f"| `{order}` | {len(by_order[order])} | "
                     f"{reason_for(order)} |")
    lines.append("")
    for order in sorted(by_order):
        lines.append(f"- `{order}`: " + ", ".join(by_order[order]))
    lines.append("")
    lines.append(f"Forbidden `__ATOMIC_SEQ_CST` sites: "
                 f"{len(by_order.get('__ATOMIC_SEQ_CST', []))}")
    lines.append("")
    lines.append("Non-irqsave `spin_lock(&...)` call sites (interrupts already "
                 "disabled by the caller, or in an IRQ handler):")
    lines.append("")
    if non_irq_spin:
        for path, line in non_irq_spin:
            lines.append(f"- `{path}:{line}`")
    else:
        lines.append("- none")
    lines.append("")
    lines.append(f"Sleep-under-spinlock findings: {len(set(sleep_violations))}")
    lines.append(f"Rank inversions: {len(inversions)}")
    lines.append(f"Unranked initialisers: {len(unresolved_init)}; "
                 f"conflicting ranks: {len(conflicts)}")
    doc = replace_block(doc, "ATOMIC_ORDERS", "\n".join(lines) + "\n")
    LOCKING_DOC.write_text(doc)
    try:
        shown = LOCKING_DOC.relative_to(ROOT)
    except ValueError:
        shown = LOCKING_DOC
    print(f"lock_inventory: updated {shown}")


if __name__ == "__main__":
    sys.exit(main())
