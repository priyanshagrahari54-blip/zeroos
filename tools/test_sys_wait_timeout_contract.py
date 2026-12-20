#!/usr/bin/env python3
"""Regression for wrap-safe finite ZEROOS_SYS_WAIT timeouts."""
from pathlib import Path

source = Path("kernel/syscall.c").read_text(encoding="utf-8")
start = source.index("    case ZEROOS_SYS_WAIT:")
end = source.index("    case ZEROOS_SYS_DISPLAY_INFO:", start)
body = source[start:end]

assert "uint64_t start_tick=0;" in body
assert "timeout>0x7fffffffffffffffULL" in body
assert "frame->rax=syscall_error(ZEROOS_EINVAL);" in body
assert "start_tick=timer_ticks();" in body
assert body.count("(timer_ticks()-start_tick)>=timeout") == 2
assert "deadline" not in body
assert "(long long)(" not in body

print("SYS_WAIT wrap-safe elapsed-tick contract: PASS")
