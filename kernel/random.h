#ifndef ZEROOS_RANDOM_H
#define ZEROOS_RANDOM_H
#include "types.h"

/* Bounded hardware random interface. RDRAND is the sole entropy source in
 * this implementation: no software entropy pool or fallback exists. A
 * platform that does not trust or expose RDRAND must treat it as unavailable.
 * Random 96-bit nonces have a collision probability, not guaranteed
 * uniqueness, and are insufficient for a strict persistent nonce policy. */
#define ZEROOS_RANDOM_MAX 256U
typedef int (*random_word_source)(void *ctx,uint64_t *word);
int random_fill_from_source(uint8_t *out,uint32_t length,
                            random_word_source source,void *ctx);
int random_hardware_available(void);
int random_hardware_fill(uint8_t *out,uint32_t length);
#endif
