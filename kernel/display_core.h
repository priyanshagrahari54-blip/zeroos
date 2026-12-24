#ifndef ZEROOS_DISPLAY_CORE_H
#define ZEROOS_DISPLAY_CORE_H
#include "types.h"
#define DISPLAY_MAX_MODES 32
struct display_mode { uint32_t width,height,refresh_millihz,pixel_format; };
struct display_caps { struct display_mode modes[DISPLAY_MAX_MODES]; uint32_t count; uint8_t connected; };
int display_mode_valid(const struct display_mode *m,uint64_t max_frame_bytes);
int display_caps_add(struct display_caps *c,const struct display_mode *m,uint64_t max_frame_bytes);

/* Pixel-mapping present-request validation (Stage 5A scanout path).
 *
 * Single overflow-safe implementation of the DISPLAY_PRESENT bounds rules,
 * shared by the syscall handler and the host test so the arithmetic under
 * the scanout write can never drift between kernel and test. format must be
 * the ZEROOS_DISPLAY_FORMAT_* matching the scanout bpp; stride is the
 * caller's source buffer row pitch in bytes. The source is always XRGB8888
 * (4 bytes per pixel, audit D-65): the kernel converts to the native
 * scanout layout, so the stride floor is width*4 at every depth. Returns 1
 * when the request is safe to execute, 0 otherwise (caller maps 0 to
 * -ZEROOS_EINVAL). */
/* Presentation gate shared by the scanout path and the host test: a present
 * is admissible only while the scanout is live (PRESENT flag + mapped
 * framebuffer) and the shutdown STOP_DISPLAY phase has not stopped it
 * (section AF: reboot during an active GPU present must not race the power
 * cut with a half-written frame). Returns 1 when admissible, 0 otherwise. */
int display_present_admissible(int scanout_live,int shutdown_stopped);

int display_present_request_valid(uint32_t fb_width,uint32_t fb_height,
                                  uint32_t bpp,uint32_t format,
                                  uint32_t x,uint32_t y,
                                  uint32_t width,uint32_t height,
                                  uint32_t stride_bytes);
#endif
