#ifndef ZEROOS_USER_DYNPROBE_H
#define ZEROOS_USER_DYNPROBE_H

/* Marker printed by the Ring-3 dynamic-executable probe after it has called
 * through a PLT slot resolved by the kernel's eager dynamic binder. Shared by
 * the probe source (userspace/elfprobe/probe.c), the kernel (through
 * kernel/elf_dyn_probe_image.h), the boot milestone list and the host
 * contract test so the four cannot drift apart. */
#define ZEROOS_ELF_DYN_PROBE_MARKER \
    "ZEROOS: dynamic loader probe passed."

#endif /* ZEROOS_USER_DYNPROBE_H */
