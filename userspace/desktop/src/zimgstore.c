/* zimgstore.c — decoded-image registry (freestanding). */
#include "zeroos/desktop/zimgstore.h"
#include <stdlib.h>
#include "zeroos/desktop/common.h"
#include "zeroos/desktop/zgif.h"

static struct zimgstore_img g_imgs[ZIMGSTORE_MAX];
static uint32_t g_img_dirty;

static void zis_memset(void *d, int v, size_t n) {
    uint8_t *p = (uint8_t *)d;
    while (n--)
        *p++ = (uint8_t)v;
}
static void zis_memcpy(void *d, const void *s, size_t n) {
    uint8_t *a = (uint8_t *)d;
    const uint8_t *b = (const uint8_t *)s;
    while (n--)
        *a++ = *b++;
}

void zimgstore_init_all(void) {
    int i;
    for (i = 0; i < ZIMGSTORE_MAX; ++i)
        if (g_imgs[i].anim_raw)
            free(g_imgs[i].anim_raw);
    zis_memset(g_imgs, 0, sizeof(g_imgs));
    {
        for (i = 0; i < ZIMGSTORE_MAX; ++i)
            g_imgs[i].owner_node = -1;
    }
    g_img_dirty = 0;
}

static int zis_streq(const char *a, const char *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}
static void zis_strcpy(char *d, uint32_t cap, const char *s) {
    uint32_t i = 0;
    if (!cap)
        return;
    while (s && s[i] && i + 1 < cap) {
        d[i] = s[i];
        i++;
    }
    d[i] = 0;
}

int zimgstore_by_url(const char *url) {
    int i;
    if (!url)
        return -1;
    for (i = 0; i < ZIMGSTORE_MAX; ++i)
        if (g_imgs[i].used && zis_streq(g_imgs[i].url, url))
            return i;
    return -1;
}

int zimgstore_put(const char *url, const uint32_t *px, int32_t w, int32_t h) {
    int i, slot = -1;
    if (!px || !url || w <= 0 || h <= 0 || w > ZIMG_MAX_DIM ||
        h > ZIMG_MAX_DIM)
        return -1;
    i = zimgstore_by_url(url);
    if (i >= 0)
        return i; /* dedup */
    for (i = 0; i < ZIMGSTORE_MAX; ++i)
        if (!g_imgs[i].used) {
            slot = i;
            break;
        }
    if (slot < 0)
        return -1;
    if (g_imgs[slot].anim_raw) {
        free(g_imgs[slot].anim_raw);
        g_imgs[slot].anim_raw = 0;
    }
    g_imgs[slot].used = 1;
    g_imgs[slot].w = w;
    g_imgs[slot].h = h;
    g_imgs[slot].owner_node = -1;
    g_imgs[slot].anim = 0;
    g_imgs[slot].anim_frames = 0;
    g_imgs[slot].anim_cur = 0;
    g_imgs[slot].anim_next_ms = 0;
    zis_strcpy(g_imgs[slot].url, sizeof(g_imgs[slot].url), url);
    zis_memcpy(g_imgs[slot].px, px, (size_t)w * (size_t)h * 4);
    g_img_dirty++;
    return slot;
}

void zimgstore_set_anim(int id, const uint8_t *raw, uint32_t raw_len,
                        int frames) {
    uint8_t *copy;
    if (id < 0 || id >= ZIMGSTORE_MAX || !g_imgs[id].used || !raw ||
        frames < 2)
        return;
    copy = (uint8_t *)malloc(raw_len);
    if (!copy)
        return;
    zis_memcpy(copy, raw, raw_len);
    if (g_imgs[id].anim_raw)
        free(g_imgs[id].anim_raw);
    g_imgs[id].anim_raw = copy;
    g_imgs[id].anim_raw_len = raw_len;
    g_imgs[id].anim = 1;
    g_imgs[id].anim_frames = (int16_t)(frames > ZGIF_MAX_FRAMES
                                           ? ZGIF_MAX_FRAMES
                                           : frames);
    g_imgs[id].anim_cur = 0;
    g_imgs[id].anim_next_ms = 0; /* tick will set the first deadline */
}

int zimgstore_anim_tick(uint32_t now_ms) {
    int i, changed = 0;
    for (i = 0; i < ZIMGSTORE_MAX; ++i) {
        struct zimgstore_img *im = &g_imgs[i];
        if (!im->used || !im->anim || !im->anim_raw)
            continue;
        if (im->anim_next_ms == 0) {
            int d = zgif_frame_delay(im->anim_raw, im->anim_raw_len, 0);
            im->anim_next_ms = now_ms + (d > 0 ? (uint32_t)d : 100);
            continue;
        }
        if ((int32_t)(now_ms - im->anim_next_ms) >= 0) {
            int next = im->anim_cur + 1;
            int d;
            if (next >= im->anim_frames)
                next = 0;
            if (zgif_decode_frame(im->anim_raw, im->anim_raw_len, next,
                                  im->px) == 0) {
                im->anim_cur = (int16_t)next;
                changed = 1;
            }
            d = zgif_frame_delay(im->anim_raw, im->anim_raw_len,
                                 im->anim_cur);
            im->anim_next_ms = now_ms + (d > 0 ? (uint32_t)d : 100);
        }
    }
    if (changed)
        g_img_dirty++;
    return changed;
}

int zimgstore_by_node(int32_t node) {
    int i;
    for (i = 0; i < ZIMGSTORE_MAX; ++i)
        if (g_imgs[i].used && g_imgs[i].owner_node == node)
            return i;
    return -1;
}

void zimgstore_set_owner(int id, int32_t node) {
    if (id < 0 || id >= ZIMGSTORE_MAX || !g_imgs[id].used)
        return;
    g_imgs[id].owner_node = node;
    g_img_dirty++;
}

struct zimgstore_img *zimgstore_get(int id) {
    if (id < 0 || id >= ZIMGSTORE_MAX || !g_imgs[id].used)
        return 0;
    return &g_imgs[id];
}

void zimgstore_clear_owners(void) {
    int i;
    for (i = 0; i < ZIMGSTORE_MAX; ++i)
        g_imgs[i].owner_node = -1;
}

uint32_t zimgstore_take_dirty(void) {
    uint32_t d = g_img_dirty;
    g_img_dirty = 0;
    return d;
}
