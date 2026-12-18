/* libdynstub.so: the shared object the test dynamic executable links
 * against.  Its symbols cross the PLT/GOT (JUMP_SLOT/GLOB_DAT) and its
 * writable globals prove per-module RELATIVE relocations. */

int dynstub_data=7;

int dynstub_answer(void) {
    return 42;
}

/* Data crosses the boundary through an accessor: an extern *object*
 * reference from the executable would force an R_X86_64_COPY relocation,
 * which the v1 contract rejects fail-closed. */
int dynstub_data_value(void) {
    return dynstub_data;
}
