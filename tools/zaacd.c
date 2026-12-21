/* zaac CLI: decode ADTS .aac -> raw s16le (interleaved) on stdout/file.
 * usage: zaacd in.aac out.pcm */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zeroos/desktop/zaac.h>

int main(int argc, char **argv) {
    FILE *fi, *fo;
    long fsz;
    unsigned char *buf;
    uint32_t off = 0;
    struct zaac_ctx c;
    int frames = 0;

    if (argc < 3) { fprintf(stderr, "usage: zaacd in.aac out.pcm\n"); return 2; }
    fi = fopen(argv[1], "rb");
    if (!fi) { perror("open in"); return 2; }
    fseek(fi, 0, SEEK_END); fsz = ftell(fi); fseek(fi, 0, SEEK_SET);
    buf = malloc((size_t)fsz);
    if (!buf || fread(buf, 1, (size_t)fsz, fi) != (size_t)fsz) { fprintf(stderr, "read fail\n"); return 2; }
    fclose(fi);
    fo = fopen(argv[2], "wb");
    if (!fo) { perror("open out"); return 2; }

    if (zaac_init(&c, 44100, 2) < 0) { fprintf(stderr, "init fail\n"); return 2; }

    while (off + 7 <= (uint32_t)fsz) {
        uint32_t hlen, flen;
        int r;
        if (!(buf[off] == 0xFF && (buf[off + 1] & 0xF0) == 0xF0)) {
            fprintf(stderr, "lost sync @%u\n", off);
            break;
        }
        hlen = (buf[off + 1] & 0x01) ? 7 : 9;
        flen = ((uint32_t)(buf[off + 3] & 3) << 11) |
               ((uint32_t)buf[off + 4] << 3) | ((buf[off + 5] >> 5) & 7);
        if (flen < hlen || off + flen > (uint32_t)fsz) break;
        r = zaac_decode(&c, buf + off, flen);
        if (r < 0) { fprintf(stderr, "decode err %d @frame %d\n", r, frames); return 1; }
        if (r == 1) {
            fwrite(c.pcm, 2, (size_t)c.pcm_samples * c.channels, fo);
            frames++;
        }
        off += flen;
    }
    fclose(fo);
    fprintf(stderr, "frames=%d ch=%d\n", frames, c.channels);
    return 0;
}
