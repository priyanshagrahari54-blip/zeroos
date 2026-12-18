/*
 * ZEROOS dynamic-loader probe shared object (Stage 2).
 *
 * Linked as ET_DYN with SONAME libzero.so.1. It exports one function the
 * probe executable calls through the PLT, so the kernel's eager dynamic
 * binder has a real cross-object relocation to resolve.
 */
int zeroos_dyn_probe_helper(int value) {
    return value + 7;
}
