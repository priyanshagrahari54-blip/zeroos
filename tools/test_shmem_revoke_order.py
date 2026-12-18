#!/usr/bin/env python3
"""Guard shared-memory teardown against partial revoke before validation."""
from pathlib import Path

source = Path("kernel/shmem.c").read_text(encoding="utf-8")
start = source.index("int shmem_process_revoke(")
end = source.index("\nint shmem_debug_validate(", start)
body = source[start:end]

first_translate = body.find("vmm_space_translate(")
first_unmap = body.find("vmm_space_unmap_page(")
resident_check = body.find("owner->resident_pages<pages_to_unmap")
first_mapping_clear = body.find("mapping->used=0;")
assert first_translate >= 0
assert resident_check >= 0
assert first_unmap > resident_check
assert first_mapping_clear > first_unmap
assert body.count("for (uint32_t page=0; page<mapping->page_count; ++page)") == 2
assert "pages_to_unmap+=mapping->page_count;" in body
assert body.find("for (uint32_t i=0;") < first_unmap

print("shared-memory revoke preflight contract: PASS")
