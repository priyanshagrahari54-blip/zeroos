/* zimgstore.h — decoded-image registry for ZeroBrowser.
 *
 * Same pattern as zcanvas: the engine (weblayout/paint) is freestanding,
 * so decoded images live in a fixed registry that the browser fills after
 * fetching + decoding.  Layout records the owning DOM node in the op;
 * paint resolves node -> pixels and scales into the op rect.
 *
 * 8 images, up to 512x512 each (1 MiB per slot, static).  Bigger images
 * are downscaled by the browser before storing.  Deduplicated by URL so
 * re-layouts and repeats cost nothing.
 */
#ifndef ZEROOS_DESKTOP_ZIMGSTORE_H
#define ZEROOS_DESKTOP_ZIMGSTORE_H

#include <stdint.h>

#define ZIMGSTORE_MAX 8
#define ZIMG_MAX_DIM 512

struct zimgstore_img {
    int used;
    int32_t w, h;
    int32_t owner_node; /* DOM <img> node, -1 = none */
    char url[256];
    uint32_t px[ZIMG_MAX_DIM * ZIMG_MAX_DIM]; /* 0x00RRGGBB */
    /* animated GIF state (raw bytes kept for frame stepping) */
    uint8_t anim;
    int16_t anim_frames, anim_cur;
    uint32_t anim_next_ms;
    uint8_t *anim_raw;
    uint32_t anim_raw_len;
};

void zimgstore_init_all(void);

/* Store a decoded image (dedup by url).  Returns id or <0 when full. */
int zimgstore_put(const char *url, const uint32_t *px, int32_t w, int32_t h);

int zimgstore_by_url(const char *url);
int zimgstore_by_node(int32_t node); /* id or -1 */
void zimgstore_set_owner(int id, int32_t node);
struct zimgstore_img *zimgstore_get(int id);
void zimgstore_clear_owners(void);   /* new page: drop node bindings */
uint32_t zimgstore_take_dirty(void);

/* Animated GIF support: attach the raw GIF bytes to a stored image and
 * drive frame changes.  zimgstore_anim_tick(now) advances any animation
 * whose delay elapsed and bumps the dirty counter (returns 1 if any frame
 * changed). */
void zimgstore_set_anim(int id, const uint8_t *raw, uint32_t raw_len,
                        int frames);
int zimgstore_anim_tick(uint32_t now_ms);

#endif
