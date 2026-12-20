#ifndef ZEROOS_FPU_H
#define ZEROOS_FPU_H

#include "types.h"

/* Legacy x87/MMX/SSE state saved by FXSAVE64. AVX/XSAVE state is deliberately
 * not enabled until a larger, capability-sized state contract is available. */
#define ZEROOS_FPU_STATE_BYTES 512U
#define ZEROOS_FPU_STATE_ALIGNMENT 16U

struct fpu_state {
    uint8_t bytes[ZEROOS_FPU_STATE_BYTES];
    uint32_t cookie;
    uint32_t reserved;
} __attribute__((aligned(ZEROOS_FPU_STATE_ALIGNMENT)));

/* Initialize the BSP's safe default image after cpu_init(). Every AP must
 * call fpu_cpu_init() before it is published online. */
int fpu_system_init(void);
int fpu_cpu_init(void);
int fpu_state_reset(struct fpu_state *state);
int fpu_state_valid(const struct fpu_state *state);
void fpu_state_clear(struct fpu_state *state);
/* Save outgoing architectural state and load incoming state on this CPU.
 * Call only with interrupts disabled and while the scheduler owns both tasks. */
int fpu_task_switch(struct fpu_state *outgoing,
                    const struct fpu_state *incoming);

#endif
