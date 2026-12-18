#!/usr/bin/env python3
"""Source contract for TLB shootdown lock lifetime and IRQ-safe waiting."""
from pathlib import Path

src = Path("kernel/tlb.c").read_text(encoding="utf-8")

def body(name, next_name):
    start = src.index(name)
    end = src.index(next_name, start)
    return src[start:end]

slot = body("static int request_slot_lock(", "/* Caller holds tlb_lock")
start = body("static int request_remote_start_locked(", "/* Called only after tlb_lock")
wait = body("static int request_remote_wait(", "int tlb_init(")
invalidate = body("int tlb_invalidate_page(", "int tlb_flush_all(")
flush = body("int tlb_flush_all(", "uint32_t tlb_online_count(")

assert "spin_unlock_irqrestore(&tlb_lock,flags);" in slot
assert slot.index("spin_unlock_irqrestore(&tlb_lock,flags);") < slot.index("relax_local();")
assert "if (!(flags&(1ULL<<9)))" in slot
assert "request_busy" in slot and "request_poisoned" in slot
assert "relax_local();" not in start
assert "for (uint64_t spins=" in wait
assert wait.index("for (uint64_t spins=") < wait.index("spin_lock_irqsave(&tlb_lock)")
assert "request_poisoned=1;" in wait
assert invalidate.index("spin_unlock_irqrestore(&tlb_lock,flags);") < invalidate.index("request_remote_wait(")
assert flush.index("spin_unlock_irqrestore(&tlb_lock,flags);") < flush.index("request_remote_wait(")
print("TLB shootdown lock-release contract: PASS")
