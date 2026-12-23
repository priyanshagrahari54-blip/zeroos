/* zrealweb.c — real-website end-to-end: raw HTML file -> zd_webdom parse
 * -> zd_weblayout -> zd_weblayout_paint -> PNG + stats.  This is the
 * browser stack rendering a REAL page (tools/realweb/*.html snapshots
 * fetched from live sites) with zero external libraries.
 *
 * Usage: zrealweb <page.html> [out.png] [width]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zeroos/desktop/webdom.h"
#include "zeroos/desktop/weblayout.h"
#include "zeroos/desktop/compositor.h"

/* --- minimal PNG writer (stored-deflate zlib blocks) --- */
static uint32_t zrw_crc32(const uint8_t *p, size_t n) {
  uint32_t c = 0xffffffffu;
  size_t i;
  int k;
  for (i = 0; i < n; ++i) {
    c ^= p[i];
    for (k = 0; k < 8; ++k)
      c = (c >> 1) ^ (0xedb88320u & (uint32_t)-(int)(c & 1));
  }
  return c ^ 0xffffffffu;
}
static void zrw_put32(FILE *f, uint32_t v) {
  fputc((int)(v >> 24), f); fputc((int)(v >> 16), f);
  fputc((int)(v >> 8), f); fputc((int)v, f);
}
static void zrw_chunk(FILE *f, const char *type, const uint8_t *data,
                      uint32_t n) {
  uint8_t *buf = (uint8_t *)malloc(4 + n);
  uint32_t crc;
  memcpy(buf, type, 4);
  if (n) memcpy(buf + 4, data, n);
  crc = zrw_crc32(buf, 4 + n);
  free(buf);
  zrw_put32(f, n);
  fwrite(type, 1, 4, f);
  if (n) fwrite(data, 1, n, f);
  zrw_put32(f, crc);
}
static int zrw_png(const char *path, const struct zd_bitmap *bm) {
  FILE *f = fopen(path, "wb");
  uint32_t w = (uint32_t)bm->width, h = (uint32_t)bm->height;
  uint32_t raw_len = h * (1 + 3 * w), adler = 1;
  uint8_t *raw = (uint8_t *)malloc(raw_len);
  uint8_t ihdr[13], zhdr[2] = { 0x78, 0x01 };
  uint32_t y, x, off = 0, nblocks;
  uint8_t *zstream;
  if (!f) { free(raw); return -1; }
  for (y = 0; y < h; ++y) {
    raw[off++] = 0; /* filter: none */
    for (x = 0; x < w; ++x) {
      uint32_t p = bm->pixels[y * (uint32_t)bm->stride_px + x];
      raw[off++] = (uint8_t)(p >> 16);
      raw[off++] = (uint8_t)(p >> 8);
      raw[off++] = (uint8_t)p;
    }
  }
  { uint32_t a = 1, b = 0;
    for (x = 0; x < raw_len; ++x) { a = (a + raw[x]) % 65521u; b = (b + a) % 65521u; }
    adler = (b << 16) | a; }
  nblocks = (raw_len + 65534) / 65535;
  zstream = (uint8_t *)malloc(2 + nblocks * 5 + raw_len + 4);
  off = 0;
  zstream[off++] = zhdr[0]; zstream[off++] = zhdr[1];
  { uint32_t pos = 0, nb = nblocks;
    while (pos < raw_len) {
      uint32_t n = raw_len - pos;
      uint8_t bfinal;
      if (n > 65535u) n = 65535u;
      bfinal = (pos + n >= raw_len) ? 1 : 0;
      zstream[off++] = bfinal;
      zstream[off++] = (uint8_t)n; zstream[off++] = (uint8_t)(n >> 8);
      zstream[off++] = (uint8_t)~n; zstream[off++] = (uint8_t)(~n >> 8);
      memcpy(zstream + off, raw + pos, n); off += n;
      pos += n;
      (void)nb;
    } }
  zstream[off++] = (uint8_t)(adler >> 24); zstream[off++] = (uint8_t)(adler >> 16);
  zstream[off++] = (uint8_t)(adler >> 8); zstream[off++] = (uint8_t)adler;
  fwrite("\211PNG\r\n\032\n", 1, 8, f);
  ihdr[0] = (uint8_t)(w >> 24); ihdr[1] = (uint8_t)(w >> 16);
  ihdr[2] = (uint8_t)(w >> 8); ihdr[3] = (uint8_t)w;
  ihdr[4] = (uint8_t)(h >> 24); ihdr[5] = (uint8_t)(h >> 16);
  ihdr[6] = (uint8_t)(h >> 8); ihdr[7] = (uint8_t)h;
  ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
  zrw_chunk(f, "IHDR", ihdr, 13);
  zrw_chunk(f, "IDAT", zstream, off);
  zrw_chunk(f, "IEND", NULL, 0);
  fclose(f);
  free(raw); free(zstream);
  return 0;
}

int main(int argc, char **argv) {
  static struct zd_webdom dom;
  static struct zd_weblayout lo;
  static struct zd_bitmap bm;
  static uint32_t pixels[1280 * 2048];
  struct zd_weblayout_viewport vp;
  struct zd_weblayout_theme theme;
  FILE *f;
  char *html;
  long len;
  int rc, done = 0;
  uint32_t fnv = 2166136261u, i, checksum;
  const char *in_path, *out_path = "realweb.png";
  int32_t width = 1280;

  if (argc < 2) { fprintf(stderr, "usage: zrealweb <page.html> [out.png] [width]\n"); return 2; }
  in_path = argv[1];
  if (argc >= 3) out_path = argv[2];
  if (argc >= 4) width = (int32_t)atoi(argv[3]);

  f = fopen(in_path, "rb");
  if (!f) { fprintf(stderr, "cannot open %s\n", in_path); return 2; }
  fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
  html = (char *)malloc((size_t)len + 1);
  if (fread(html, 1, (size_t)len, f) != (size_t)len) { fclose(f); return 2; }
  html[len] = 0;
  fclose(f);

  zd_webdom_init(&dom);
  while (!done) {
    rc = zd_webdom_parse(&dom, html, (uint32_t)len, 65536);
    if (rc < 0) { fprintf(stderr, "parse error %d\n", rc); return 1; }
    done = rc;
  }

  zd_weblayout_init(&lo);
  vp.width = width;
  vp.height = 768;
  vp.base_scale = 2;
  theme.bg = 0x00ffffff; theme.fg = 0x001b1f24; theme.muted = 0x0057606a;
  theme.link = 0x000969da; theme.accent = 0x00cf222e;
  theme.border = 0x00d0d7de; theme.fill = 0x00f6f8fa;
  rc = zd_weblayout_run(&lo, &dom, &vp);
  if (rc != 0) { fprintf(stderr, "layout error %d\n", rc); return 1; }

  bm.pixels = pixels;
  bm.width = width;
  bm.height = zd_weblayout_content_height(&lo);
  if (bm.height > 2048) bm.height = 2048;
  bm.stride_px = width;
  zd_draw_clear(&bm, theme.bg);
  zd_weblayout_paint(&lo, &bm, 0, &theme);

  for (i = 0; i < (uint32_t)(bm.width * bm.height); ++i) {
    fnv ^= pixels[i];
    fnv *= 16777619u;
  }
  checksum = fnv;

  if (zrw_png(out_path, &bm) != 0) { fprintf(stderr, "png write failed\n"); return 1; }

  printf("zrealweb: %s -> %s %dx%d ops=%u text=%u links=%u nodes=%u attrs=%u "
         "doctext=%u height=%d fnv=%08x\n",
         in_path, out_path, bm.width, bm.height, lo.op_count, lo.text_len,
         zd_webdom_link_count(&dom), dom.node_count, dom.attr_count,
         dom.text_len, zd_weblayout_content_height(&lo), checksum);
  (void)theme;
  free(html);
  return 0;
}
