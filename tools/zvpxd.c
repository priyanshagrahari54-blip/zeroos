/* zvpxd - host-side VP8 decode CLI for golden testing.
 * Reads an IVF file (VP80), decodes every frame with zvpx, writes the shown
 * frames as raw I420 (w*h*3/2 per frame) to the output.
 * Usage: zvpxd input.ivf output.yuv [max_frames]
 * Extra diagnostics go to stderr; stdout stays clean. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <zeroos/desktop/zvpx.h>

static uint32_t rd32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

int main(int argc, char **argv) {
  static struct zvpx_ctx ctx; /* ~14MB bss */
  static uint8_t framebuf[16u << 20];
  FILE *fi, *fo;
  uint8_t hdr[32];
  long fsz;
  unsigned nframes = 0, nshown = 0, maxf = 0xFFFFFFFFu;
  int rc;

  if (argc < 3) {
    fprintf(stderr, "usage: zvpxd in.ivf out.yuv [max_frames]\n");
    return 2;
  }
  if (argc > 3) maxf = (unsigned)strtoul(argv[3], NULL, 0);

  fi = fopen(argv[1], "rb");
  if (!fi) { fprintf(stderr, "open %s failed\n", argv[1]); return 1; }
  fo = fopen(argv[2], "wb");
  if (!fo) { fprintf(stderr, "open %s failed\n", argv[2]); return 1; }

  if (fread(hdr, 1, 32, fi) != 32 || memcmp(hdr, "DKIF", 4) != 0) {
    fprintf(stderr, "not an IVF file\n");
    return 1;
  }
  {
    unsigned w = hdr[12] | (hdr[13] << 8);
    unsigned h = hdr[14] | (hdr[15] << 8);
    fprintf(stderr, "ivf %ux%u fourcc %c%c%c%c\n", w, h, hdr[8], hdr[9],
            hdr[10], hdr[11]);
    if (hdr[8] != 'V' || hdr[9] != 'P' || hdr[10] != '8' || hdr[11] != '0') {
      fprintf(stderr, "warning: fourcc is not VP80\n");
    }
  }

  fseek(fi, 0, SEEK_END);
  fsz = ftell(fi);
  fseek(fi, 32, SEEK_SET);

  rc = zvpx_init(&ctx);
  if (rc) { fprintf(stderr, "zvpx_init rc=%d\n", rc); return 1; }

  while (ftell(fi) + 12 <= fsz && nframes < maxf) {
    uint8_t fh[12];
    uint32_t sz;
    struct zvpx_frame fr;

    if (fread(fh, 1, 12, fi) != 12) break;
    sz = rd32(fh);
    if (sz == 0 || sz > sizeof(framebuf)) {
      fprintf(stderr, "bad frame size %u at frame %u\n", sz, nframes);
      return 1;
    }
    if (fread(framebuf, 1, sz, fi) != sz) {
      fprintf(stderr, "truncated frame %u\n", nframes);
      return 1;
    }

    rc = zvpx_decode(&ctx, framebuf, sz);
    if (rc) {
      fprintf(stderr, "decode frame %u rc=%d\n", nframes, rc);
      return 1;
    }
    nframes++;

    if (zvpx_get_frame(&ctx, &fr) == 0) {
      int row;
      unsigned w = fr.w, h = fr.h;
      for (row = 0; row < (int)h; ++row)
        fwrite(fr.y + row * fr.y_stride, 1, w, fo);
      for (row = 0; row < (int)(h / 2); ++row)
        fwrite(fr.u + row * fr.uv_stride, 1, w / 2, fo);
      for (row = 0; row < (int)(h / 2); ++row)
        fwrite(fr.v + row * fr.uv_stride, 1, w / 2, fo);
      nshown++;
      if (nshown == 1)
        fprintf(stderr, "first shown frame %ux%u key=%u\n", w, h,
                fr.keyframe);
    }
  }

  fprintf(stderr, "decoded %u frames, wrote %u shown\n", nframes, nshown);
  fclose(fi);
  fclose(fo);
  return 0;
}
