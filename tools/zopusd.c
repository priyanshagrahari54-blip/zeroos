/* zopusd - host-side Opus decode CLI for golden testing.
 * Reads an Ogg Opus file, decodes every packet with zopus, trims the
 * pre-skip and end-granule like a real player (RFC 7845), writes raw
 * interleaved s16le PCM to the output.
 * Usage: zopusd in.opus out.pcm [rate] [channels]
 * Diagnostics to stderr; stdout stays clean. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <zeroos/desktop/zopus.h>

static struct zopus_ctx ctx; /* ~110KB bss */
static uint8_t pkt[1275 * 6 + 64];
static uint8_t filebuf[64u << 20];
static int16_t pcm_all[48u << 20]; /* 24M samples (~4 min mono 48k) */

static uint32_t rd32le(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}
static uint64_t rd64le(const uint8_t *p) {
  return (uint64_t)rd32le(p) | ((uint64_t)rd32le(p + 4) << 32);
}

int main(int argc, char **argv) {
  FILE *fi, *fo;
  long fsz;
  size_t got;
  uint32_t off;
  uint32_t rate = 48000;
  int channels = 2;
  uint32_t npkts = 0, nsamp = 0;
  uint32_t preskip = 0, out_rate = 48000;
  uint64_t granule = 0;
  int have_preskip = 0;
  int raw = 0;
  int rc;

  if (argc < 3) {
    fprintf(stderr, "usage: zopusd in.opus out.pcm [rate] [channels]\n");
    return 2;
  }
  { int i; for (i = 3; i < argc; i++) if (strcmp(argv[i], "--raw") == 0) raw = 1; }
  if (argc > 3 && strcmp(argv[3], "--raw") != 0) rate = (uint32_t)strtoul(argv[3], NULL, 0);
  if (argc > 4 && strcmp(argv[4], "--raw") != 0) channels = (int)strtol(argv[4], NULL, 0);

  fi = fopen(argv[1], "rb");
  if (!fi) { fprintf(stderr, "open %s failed\n", argv[1]); return 1; }
  fo = fopen(argv[2], "wb");
  if (!fo) { fprintf(stderr, "open %s failed\n", argv[2]); return 1; }
  fseek(fi, 0, SEEK_END);
  fsz = ftell(fi);
  fseek(fi, 0, SEEK_SET);
  if (fsz <= 0 || (size_t)fsz > sizeof(filebuf)) { fprintf(stderr, "bad size\n"); return 1; }
  got = fread(filebuf, 1, (size_t)fsz, fi);
  fclose(fi);
  if (got != (size_t)fsz) { fprintf(stderr, "short read\n"); return 1; }

  rc = zopus_init(&ctx, rate, (uint8_t)channels);
  if (rc) { fprintf(stderr, "zopus_init rc=%d\n", rc); return 1; }

  off = 0;
  {
    uint32_t pkt_len = 0;
    while (off + 27 <= (uint32_t)fsz) {
      uint32_t nseg, seg_off, i, body_off, body_len;
      uint64_t gp;
      if (memcmp(filebuf + off, "OggS", 4) != 0) {
        fprintf(stderr, "bad page sync at %u\n", off);
        return 1;
      }
      gp = rd64le(filebuf + off + 6);
      nseg = filebuf[off + 26];
      if (off + 27 + nseg > (uint32_t)fsz) { fprintf(stderr, "trunc\n"); return 1; }
      body_off = off + 27 + nseg;
      body_len = 0;
      seg_off = off + 27;
      for (i = 0; i < nseg; ++i) {
        uint8_t l = filebuf[seg_off + i];
        if (pkt_len + l > sizeof(pkt)) { fprintf(stderr, "pkt overflow\n"); return 1; }
        memcpy(pkt + pkt_len, filebuf + body_off + body_len, l);
        pkt_len += l;
        body_len += l;
        if (l < 255) {
          if (pkt_len >= 8 && memcmp(pkt, "OpusHead", 8) == 0) {
            preskip = (uint32_t)pkt[10] | ((uint32_t)pkt[11] << 8);
            out_rate = (uint32_t)pkt[12] | ((uint32_t)pkt[13] << 8);
            have_preskip = 1;
            fprintf(stderr, "opushead fs=%u preskip=%u stream-ch=%d\n",
                    (unsigned)out_rate, (unsigned)preskip, pkt[9]);
          } else if (pkt_len >= 8 && memcmp(pkt, "OpusTags", 8) == 0) {
            /* skip */
          } else if (pkt_len > 1) {
            int r = zopus_decode(&ctx, pkt, pkt_len);
            if (r < 0) {
              fprintf(stderr, "decode pkt %u rc=%d\n", npkts, r);
              return 1;
            }
            if ((nsamp + (uint32_t)r) * channels > sizeof(pcm_all) / 2) {
              fprintf(stderr, "pcm overflow\n");
              return 1;
            }
            memcpy(pcm_all + (size_t)nsamp * channels, ctx.pcm,
                   (size_t)r * channels * 2);
            nsamp += (uint32_t)r;
            npkts++;
          }
          pkt_len = 0;
        }
      }
      if (gp != (uint64_t)-1 && gp != 0) granule = gp;
      off = body_off + body_len;
    }
  }

  /* RFC 7845 trimming: pre-skip at the start, end granule at the tail.
   * --raw skips trimming (unit-test vectors want the plain packet decode). */
  if (raw) {
    fwrite(pcm_all, 2, (size_t)nsamp * channels, fo);
    fprintf(stderr, "decoded %u packets, wrote %u samples/ch raw\n", npkts, nsamp);
    fclose(fo);
    return 0;
  }
  {
    uint32_t skip_out = 0, keep;
    uint64_t final48;
    if (have_preskip) {
      skip_out = (uint32_t)(((uint64_t)preskip * rate + 24000) / 48000);
      if (skip_out > nsamp) skip_out = nsamp;
    }
    final48 = granule > preskip ? granule - preskip : 0;
    keep = (uint32_t)((final48 * rate + 24000) / 48000);
    if (keep == 0 || keep > nsamp - skip_out) keep = nsamp - skip_out;
    fwrite(pcm_all + (size_t)skip_out * channels, 2,
           (size_t)keep * channels, fo);
    fprintf(stderr, "decoded %u packets, %u samples/ch raw, wrote %u after trim\n",
            npkts, nsamp, keep);
  }
  fclose(fo);
  return 0;
}
