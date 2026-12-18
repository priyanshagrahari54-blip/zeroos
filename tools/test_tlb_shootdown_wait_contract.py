#!/usr/bin/env python3
"""Source-level regression for the TLB shootdown lock/wait deadlock."""
from pathlib import Path

source = Path("kernel/tlb.c").read_text(encoding="utf-8")


def function(name, next_name):
    start = source.index(name)
    end = source.index(next_name, start)
    return source[start:end]


slot = function("static int request_slot_lock(", "/* Caller owns tlb_lock")
start = function("static int request_remote_start_locked(", "/* Wait with no global TLB lock")
wait = function("static int request_remote_wait(", "int tlb_init(")
invalidate = function("int tlb_invalidate_page(", "int tlb_flush_all(")
flush = function("int tlb_flush_all(", "uint32_t tlb_online_count(")

assert "request_busy" in slot and "request_poisoned" in slot
assert slot.index("spin_unlock_irqrestore(&tlb_lock,flags);") < slot.index("relax_local();")
assert "if (!(flags&(1ULL<<9)))" in slot
assert "relax_local();" not in start
assert "request_busy=1;" in start
assert "request_poisoned=1;" in start
assert wait.index("for (uint64_t spins=") < wait.index("spin_lock_irqsave(&tlb_lock)")
assert "request_busy=0;" in wait
timeout = wait.index("request_poisoned=1;")
assert timeout >= 0
assert "__atomic_store_n(&request.target_mask,0,__ATOMIC_RELEASE);" not in wait[timeout:]
assert invalidate.index("spin_unlock_irqrestore(&tlb_lock,flags);") < invalidate.index("request_remote_wait(")
assert flush.index("spin_unlock_irqrestore(&tlb_lock,flags);") < flush.index("request_remote_wait(")
for name in ("int tlb_register_cpu(", "int tlb_unregister_cpu(",
             "int tlb_unregister_current_cpu(", "int tlb_install_ipi_sender("):
    body = source[source.index(name):]
    guard = body.find("if (request_busy || request_poisoned)")
    assert guard >= 0, f"missing in-flight mailbox guard in {name}"

print("TLB shootdown unlocked-wait contract: PASS")
