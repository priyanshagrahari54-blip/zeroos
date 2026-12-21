/* ELF32 Multiboot1 trampoline for QEMU -kernel.
 *
 * QEMU's multiboot loader only accepts 32-bit ELF kernels, while ZEROOS is
 * ELF64. This stub is a valid ELF32 multiboot image: QEMU loads it, we copy
 * the embedded ZEROOS ELF64 segments to their physical addresses and jump to
 * its entry with the original Multiboot1 handoff (EAX=0x2BADB002, EBX=info)
 * preserved — kernel.c converts that handoff into Multiboot2 tags itself.
 *
 * The blob lives at 0x1000000 (16 MiB, inside the kernel's 1 GiB identity
 * map) so the stub itself stays clear of the kernel's 1 MiB load address.
 * Entry/stack setup is in mb1_entry.S; this file is called as
 * stub_main(mb_magic, mb_info) with a valid stack.
 */

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef unsigned short u16;

/* Multiboot1 header — must sit in the first 8 KiB of the file. */
__attribute__((section(".multiboot"), aligned(4), used))
static const struct {
    u32 magic, flags, checksum;
} mb1_header = { 0x1BADB002u, 0x00000003u, -(0x1BADB002u + 0x00000003u) };

/* Embedded ZEROOS ELF64 (provided by mb1_embed.o / .incbin). */
extern const u8 kernel_blob[];
extern const u8 kernel_blob_end[];

u32 stub_main(u32 mb_magic, u32 mb_info);

u32 stub_main(u32 mb_magic, u32 mb_info)
{
    const u8 *elf = kernel_blob;
    const u64 blob_size = (u64)(kernel_blob_end - kernel_blob);
    u64 entry, phoff;
    u16 phnum, phentsize;
    u32 i;

    (void)mb_info;
    if (mb_magic != 0x2BADB002u || blob_size < 64)
        return 0;

    /* ELF64 header: e_entry@24, e_phoff@32, e_phentsize@54, e_phnum@56. */
    if (elf[0] != 0x7f || elf[1] != 'E' || elf[2] != 'L' || elf[3] != 'F' ||
        elf[4] != 2 || elf[5] != 1)
        return 0;
    entry = *(const u64 *)(elf + 24);
    phoff = *(const u64 *)(elf + 32);
    phentsize = *(const u16 *)(elf + 54);
    phnum = *(const u16 *)(elf + 56);
    if (entry > 0xffffffffull || phentsize < 56 || phoff > blob_size ||
        (u64)phnum * phentsize > blob_size - phoff)
        return 0;

    for (i = 0; i < phnum; ++i) {
        const u8 *ph = elf + phoff + (u64)i * phentsize;
        u64 off, pa, filesz, memsz;
        u8 *dst;
        const u8 *src;
        u64 k;

        if (*(const u32 *)ph != 1) /* PT_LOAD */
            continue;
        off = *(const u64 *)(ph + 8);
        pa = *(const u64 *)(ph + 24);
        filesz = *(const u64 *)(ph + 32);
        memsz = *(const u64 *)(ph + 40);
        /* The target kernel's bootstrap maps only the first GiB, and the
         * direct loader is intentionally limited to that physical window. */
        if (filesz > memsz || off > blob_size || filesz > blob_size - off ||
            pa >= 0x40000000ull || memsz > 0x40000000ull - pa)
            return 0;
        src = elf + off;
        dst = (u8 *)(u32)pa;
        for (k = 0; k < filesz; ++k)
            dst[k] = src[k];
        for (k = filesz; k < memsz; ++k)
            dst[k] = 0;
    }

    /* Return the target entry; mb1_entry.S performs the handoff jump with
     * the Multiboot1 magic/info restored into EAX/EBX. */
    return (u32)entry;
}
