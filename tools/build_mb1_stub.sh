#!/usr/bin/env bash
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
KERNEL=${1:-$ROOT/build/zeroos.elf}
OUTPUT=${2:-$ROOT/build/zeroos-mb1.elf}
OUTDIR=$(dirname "$OUTPUT")
mkdir -p "$OUTDIR"
KERNEL=$(cd "$(dirname "$KERNEL")" && pwd)/$(basename "$KERNEL")

CC=${CC:-gcc}
LD=${LD:-ld}
AS=${AS:-as}

"$CC" -m32 -march=i386 -mno-sse -mno-mmx -msoft-float -O2 \
    -ffreestanding -fno-pic -fno-pie -fno-stack-protector -fno-builtin \
    -fno-asynchronous-unwind-tables -fno-unwind-tables \
    -Wall -Wextra -Werror -c "$ROOT/tools/mb1_stub.c" -o "$OUTDIR/mb1_stub.o"
"$CC" -m32 -march=i386 -c "$ROOT/tools/mb1_entry.S" -o "$OUTDIR/mb1_entry.o"

# The absolute path is quoted in assembler syntax, so paths containing spaces
# remain valid. The file is generated under the build directory, not tracked.
printf '.section .rodata\n.global kernel_blob\n.global kernel_blob_end\n.align 16\nkernel_blob:\n.incbin "%s"\nkernel_blob_end:\n.section .note.GNU-stack,"",@progbits\n' "$KERNEL" > "$OUTDIR/mb1_embed.generated.S"
"$CC" -m32 -march=i386 -c "$OUTDIR/mb1_embed.generated.S" -o "$OUTDIR/mb1_embed.o"
"$LD" -m elf_i386 --no-undefined -T "$ROOT/tools/mb1_stub.ld" \
    -o "$OUTPUT" "$OUTDIR/mb1_entry.o" "$OUTDIR/mb1_stub.o" "$OUTDIR/mb1_embed.o"

printf 'Multiboot1 trampoline: %s\n' "$OUTPUT"
readelf -h "$OUTPUT" | grep -E 'Class:|Machine:|Entry point'
readelf -l "$OUTPUT" | grep -E 'LOAD|MemSiz'
