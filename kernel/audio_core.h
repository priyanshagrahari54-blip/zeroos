#ifndef ZEROOS_AUDIO_CORE_H
#define ZEROOS_AUDIO_CORE_H
#include "types.h"
#define AUDIO_RING_MAX_FRAMES 4096
/* Lock-free SPSC ring (audit D-29): exactly one producer may call
 * audio_ring_write and exactly one consumer audio_ring_read at a time;
 * concurrent multi-producer/multi-consumer use races on read_at/write_at/
 * used and is a contract violation, not a tolerated mode. */
struct audio_ring { int16_t *samples; uint32_t capacity,read_at,write_at,used,underruns,overruns; };
int audio_ring_init(struct audio_ring *r,int16_t *storage,uint32_t frames);
uint32_t audio_ring_write(struct audio_ring *r,const int16_t *samples,uint32_t frames);
uint32_t audio_ring_read(struct audio_ring *r,int16_t *samples,uint32_t frames);
#endif
