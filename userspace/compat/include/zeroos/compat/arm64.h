/* Bounded AArch64 instruction decoder/reference interpreter.
 * This is a correctness POC only: it is not a binary translator, JIT, Android
 * runtime, or authorization to execute APK code. Unsupported encodings fail. */
#ifndef ZEROOS_COMPAT_ARM64_H
#define ZEROOS_COMPAT_ARM64_H

#include <stdint.h>

#define ZARM64_OK 0
#define ZARM64_STOP 1
#define ZARM64_BADARG (-1)
#define ZARM64_UNSUPPORTED (-2)
#define ZARM64_PC_RANGE (-3)
#define ZARM64_STEP_LIMIT (-4)

struct zarm64_state {
    uint64_t x[31];
    uint64_t sp;
    uint64_t pc; /* byte offset from code[0] */
};

/* Decode and execute only the explicitly implemented instruction subset:
 * NOP, MOVZ, MOVK, ADD/SUB immediate (without flags), B, BL and RET. */
int zarm64_step(const uint32_t *code, uint32_t code_words,
                struct zarm64_state *state);
int zarm64_run(const uint32_t *code, uint32_t code_words,
               struct zarm64_state *state, uint32_t max_steps,
               uint32_t *out_steps);

#endif
