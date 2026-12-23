# ZEROOS: start here (any AI agent or human)

ZEROOS is a native x86-64 operating system: its own kernel, filesystem (ZJFS),
Ring-3 userspace and desktop. It is not a Linux distribution. This file is the
single entry point. It is short on purpose; read all of it.

## 1. First three steps, every session

1. Run `bash tools/ai_status.sh`. It prints the live state: `main` CI, every open
   PR, which PRs are duplicates and which are already in `main`.
2. Read [`docs/ZEROOS_MASTER/WORK_QUEUE.md`](docs/ZEROOS_MASTER/WORK_QUEUE.md) and
   take the **first open task** you can do. The owner's own request comes first.
3. Read the code for that task before you plan. Search for its callers.

If a document disagrees with the code or CI, the code and CI are right. Correct
the document in the same change.

## 2. Setup

A Codespace created from a branch with `.devcontainer/` has every tool already. On
any other Ubuntu 24.04 machine, which is also what CI uses:

    sudo apt-get update
    sudo apt-get install -y gcc binutils make python3 grub-pc-bin grub-common xorriso mtools qemu-system-x86

### Any agent, any branch

No branch is special. Each agent uses its own branch, and GitHub connects them:

- **Agent inside the Codespace** (or any shared checkout): one folder per branch, so
  several agents can work at the same time.

      bash tools/agent_branch.sh list             # recent branches
      bash tools/agent_branch.sh open <branch>    # continue existing work
      bash tools/agent_branch.sh new <branch>     # start from the latest main
      bash tools/agent_branch.sh test <branch>    # build and boot; also takes a PR number

- **Agent outside it** (Arena or another cloud tool): push your branch. CI builds and
  boots every push. Anyone in the Codespace can run `test` on it. If your platform
  fixes your branch, stay on that branch.
- Two agents never share one branch at the same time. Before you start, run `list`
  and `tools/ai_status.sh`, and leave recently active work alone.

## 3. Build and test

| Goal | Command | Needs |
|---|---|---|
| Fast compile and link checks | `make -j4 elf` | gcc, binutils |
| All source regression tests | `for t in tools/test_*.py; do python3 "$t" \|\| echo "FAILED $t"; done` | python3 |
| Every host gate | `make -j4 check` | GRUB tools |
| Same, on a host without GRUB | `make -j4 ZEROOS_ISO_ALLOW_UNBOOTABLE=1 check` | gcc, python3 |
| Production ISO | `make clean && make iso` | GRUB tools |
| **Real kernel boot** | `make clean && make check && make boot-test` | GRUB tools, QEMU |
| Desktop images without booting | `make ui-render` | gcc, python3 |

`make boot-test` is the gate that executes the kernel. A kernel can pass every
host gate and still hang at boot. If you cannot run QEMU, push your branch and
use the `ZEROOS Build` workflow as the boot evidence. Until it is green, report
"host-tested, boot not verified".

## 4. Where things are

| Path | Contents |
|---|---|
| `boot/`, `grub/` | Multiboot2 entry and GRUB configuration |
| `kernel/` | Scheduler, memory, processes, syscalls, IPC, drivers, network |
| `kernel/storage/` | AHCI, NVMe, block layer, page cache, VFS, GPT, ZJFS |
| `userspace/desktop/` | Compositor, shell, apps and their tests |
| `userspace/session/` | The Ring-3 session that the kernel starts |
| `userspace/compat/` | Windows and Android compatibility foundations |
| `tests/` | Host unit tests |
| `tools/` | Stage gates (`stage*_cert.sh`), source tests, ISO and boot tools |
| `docs/ZEROOS_MASTER/` | Specifications and evidence |

Read only the document you need:

- Rules: `RULES.md`, and `AGENTS.md` in the same folder for per-subsystem rules.
- Subsystems: `SCHEDULER.md`, `MEMORY.md`, `PROCESS.md`, `STORAGE.md`, `ZJFS.md`,
  `VFS.md`, `INTERRUPTS.md`, `USERSPACE.md`, `BUILD.md`.
- Status: `COMPLETION_MATRIX.md` (generated, never edit by hand) and
  `ZEROOS_CURRENT_IMPLEMENTATION_STATUS.md` (newest entries are not always first).
- Remaining work: `ZEROOS_REMAINING_GAP_CLOSURE.md`.
- `ZEROOS_AI_HANDOFF.md` is history. Its "next actions" are out of date.

## 5. How to do one task

1. Write down the invariant that is broken or missing.
2. Write a test that **fails** on the current code.
3. Make the smallest correct change. Do not reformat unrelated code.
4. Show the test passing, then run `make elf` and the full host gate.
5. Get a green QEMU boot, locally or in CI, for any change under `boot/`,
   `kernel/` or `userspace/session/`.
6. A new boot self-test needs its serial line in `tools/boot_milestones.txt`. A
   new `tools/test_*.py` needs a step in `.github/workflows/build.yml`.
7. Update the affected document and tick the task in `WORK_QUEUE.md`.
8. One topic per branch and per PR. Then take the next task.

Do not stop to ask about ordinary engineering choices. Ask the owner only for the
actions in section 7, or when an ABI or ownership rule is truly ambiguous.

## 6. Hard rules

- Never delete, skip or weaken a test, assertion or gate to get a green result.
- Never call a stub, mock or host-only model "implemented". Host-tested,
  QEMU-tested and hardware-tested are three different claims.
- Never invent a benchmark, CI run, hash or hardware result. Quote the command
  and the output that you saw.
- Kernel code is built with `-mgeneral-regs-only -nostdinc -Werror`: no floating
  point, no SIMD, no libc.
- Validate every userspace pointer and length. Every allocation has an owner, a
  bound and a release path, including on errors.
- No unbounded work and no waiting while a spinlock is held with IRQs disabled.
- Use events, not polling.
- `kernel/syscall.h` and `userspace/include/zeroos/syscall.h` must agree. Run
  `make userspace-abi-check userspace-abi-consistency`.
- Do not copy third-party code without a compatible, recorded license.
- Game controller support is out of scope.

## 7. Ask the owner first

- Merging or closing any PR, deleting branches, publishing a release.
- Force-pushing or rewriting shared history.
- Changing repository settings, secrets or branch protection.
- Removing a requirement or a public syscall.

Before you open a PR, run `tools/ai_status.sh` and check that nobody has already
done the work. Repeated PRs for the same fix are this repository's main source of
confusion. Update the existing PR instead of opening another.

## 8. End every session with this report

    Task:         <WORK_QUEUE id and title>
    Changed:      <files and why>
    Evidence:     <commands run and their real results; CI run link>
    Not verified: <what was not run, and why>
    Next:         <next open task id>
    Owner action: <merge, setting or hardware test needed, or "none">
