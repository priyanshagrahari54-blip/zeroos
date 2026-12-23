#define _POSIX_C_SOURCE 199309L
/* bench_zglsl.c - S5B §4.4 bench (build: gcc -O2 -msse2 -Iuserspace/include -Iuserspace/desktop/include -Ikernel tools/bench_zglsl.c userspace/desktop/src/{zwebgl2,zglsl,zwgsl,common}.c -lm).  S5B §4.4 bench: 1080p textured quad (fill) + 50k triangles (vertex).
 * Every draw verified inside the timing loop. */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "zeroos/desktop/zwebgl2.h"

static struct zgl_ctx c;

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static const char VSQ[] =
    "layout(location=0) in vec2 pos;\n"
    "layout(location=1) in vec2 uv;\n"
    "out vec2 v_uv;\n"
    "void main() { v_uv = uv; gl_Position = vec4(pos, 0.0, 1.0); }";
static const char FSQ[] =
    "in vec2 v_uv;\n"
    "uniform sampler2D tex;\n"
    "uniform vec4 tint;\n"
    "out vec4 fc;\n"
    "void main() {\n"
    "  vec4 t = texture(tex, v_uv);\n"
    "  fc = vec4(mix(t.rgb, tint.rgb, 0.25), 1.0);\n"
    "}";
static const char VST[] =
    "layout(location=0) in vec2 pos;\n"
    "layout(location=1) in float z;\n"
    "void main() { gl_Position = vec4(pos, z, 1.0); }";
static const char FST[] =
    "out vec4 fc;\n"
    "void main() { fc = vec4(1.0, 0.0, 0.0, 1.0); }";

static int mk_prog(const char *vs, const char *fs) {
    int prog = zgl_create_program(&c);
    int v = zgl_create_shader(&c, ZGL_VERTEX_SHADER);
    int f = zgl_create_shader(&c, ZGL_FRAGMENT_SHADER);
    if (zgl_shader_source(&c, v, vs, (unsigned)strlen(vs)) != 0) return -1;
    if (zgl_shader_source(&c, f, fs, (unsigned)strlen(fs)) != 0) return -1;
    if (zgl_compile_shader(&c, v) != 0) return -1;
    if (zgl_compile_shader(&c, f) != 0) return -1;
    if (zgl_attach_shader(&c, prog, v) != 0) return -1;
    if (zgl_attach_shader(&c, prog, f) != 0) return -1;
    if (zgl_link_program(&c, prog) != 0) return -1;
    return prog;
}

int main(void) {
    /* 1080p textured quad */
    const float quad[16] = {-1, -1, 0, 1, 1, -1, 1, 1, -1, 1, 0, 0,
                            1, -1, 1, 1, 1, 1, 1, 0, -1, 1, 0, 0};
    uint8_t tex[64];
    int prog, buf, texo, loc, loct, i, iters, rc;
    double t0, t1, mpx;

    zgl_init(&c);
    zgl_viewport(&c, 0, 0, ZGL_W, ZGL_H);
    zgl_clear_color(&c, 0, 0, 0, 1);
    for (i = 0; i < 64; ++i) tex[i] = (uint8_t)(i * 4);

    prog = mk_prog(VSQ, FSQ);
    if (prog < 0) { printf("prog fail\n"); return 1; }
    zgl_use_program(&c, prog);
    buf = zgl_create_buffer(&c);
    loc = zgl_get_attrib_location(&c, prog, "pos");
    loct = zgl_get_attrib_location(&c, prog, "uv");
    zgl_bind_buffer(&c, buf);
    zgl_buffer_data(&c, quad, sizeof(quad));
    zgl_enable_vertex_array_attrib(&c, loc);
    zgl_enable_vertex_array_attrib(&c, loct);
    zgl_vertex_attrib_pointer(&c, loc, 2, 16, 0);
    zgl_vertex_attrib_pointer(&c, loct, 2, 16, 8);
    texo = zgl_create_texture(&c);
    zgl_bind_texture(&c, texo);
    zgl_tex_image2d(&c, texo, 4, 4, tex);
    zgl_tex_parameteri(&c, 0x2801, ZGL_NEAREST);
    zgl_tex_parameteri(&c, 0x2800, ZGL_NEAREST);
    i = zgl_get_uniform_location(&c, prog, "tex");
    zgl_uniform1i(&c, i, 0);
    i = zgl_get_uniform_location(&c, prog, "tint");
    zgl_uniform4fv(&c, i, (const float[]){1, 1, 1, 1}, 1);

    /* solid fill (the spec's fill metric): full-frame clears */
    {
        double f0, f1;
        f0 = now_ms();
        for (i = 0; i < 200; ++i)
            zgl_clear(&c, ZGL_COLOR_BUFFER_BIT);
        f1 = now_ms();
        printf("solid_fill: %.2f ms / 200 clears = %.0f Mpx/s\n",
               f1 - f0,
               (double)ZGL_W * ZGL_H * 200 / ((f1 - f0) * 1000.0));
    }

    /* warmup */
    rc = zgl_draw_arrays(&c, 0, 6);
    if (rc != 0) { printf("warmup draw fail %d\n", rc); return 1; }

    iters = 30;
    t0 = now_ms();
    for (i = 0; i < iters; ++i) {
        rc = zgl_draw_arrays(&c, 0, 6);
        if (rc != 0) { printf("draw fail %d @%d\n", rc, i); return 1; }
    }
    t1 = now_ms();
    mpx = (double)ZGL_W * ZGL_H * iters / ((t1 - t0) * 1000.0);
    printf("textured_quad: %.2f ms / %d draws = %.2f Mpx/s (shader+texture)\n",
           t1 - t0, iters, mpx);

    /* 50k triangles */
    {
        prog = mk_prog(VST, FST);
        if (prog < 0) { printf("prog2 fail\n"); return 1; }
        zgl_use_program(&c, prog);
        loc = zgl_get_attrib_location(&c, prog, "pos");
        loct = zgl_get_attrib_location(&c, prog, "z");
        zgl_enable_vertex_array_attrib(&c, loc);
        zgl_enable_vertex_array_attrib(&c, loct);
        {
            /* 227 tris * 3 verts * 12 bytes = 8172 <= 8192 */
            static float batch[227 * 9];
            int b, v, total = 0, batches = 0;
            double secs;
            t0 = now_ms();
            while (total < 50000) {
                int ntris = 227;
                if (total + ntris > 50000)
                    ntris = 50000 - total;
                for (b = 0; b < ntris * 9; b += 9) {
                    float x = (float)((total + b / 9) % 1900) / 950.0f - 1.0f;
                    batch[b + 0] = x;
                    batch[b + 1] = -0.9f;
                    batch[b + 2] = 0.5f;
                    batch[b + 3] = x + 0.001f;
                    batch[b + 4] = -0.9f;
                    batch[b + 5] = 0.5f;
                    batch[b + 6] = x;
                    batch[b + 7] = -0.896f;
                    batch[b + 8] = 0.5f;
                }
                rc = zgl_buffer_data(&c, batch, (unsigned)(ntris * 36));
                if (rc != 0) { printf("bdata fail\n"); return 1; }
                zgl_vertex_attrib_pointer(&c, loc, 2, 12, 0);
                zgl_vertex_attrib_pointer(&c, loct, 1, 12, 8);
                rc = zgl_draw_arrays(&c, 0, (unsigned)(ntris * 3));
                if (rc != 0) { printf("tdraw fail %d\n", rc); return 1; }
                total += ntris;
                batches++;
            }
            t1 = now_ms();
            secs = (t1 - t0) / 1000.0;
            printf("tri50k: %.2f ms / %d tris (%d batches) = %.2f Mvert/s\n",
                   t1 - t0, total, batches,
                   (double)(total * 3) / secs / 1e6);
        }
    }

    /* glsl compile cost */
    {
        double c0, c1;
        zgl_init(&c);
        c0 = now_ms();
        for (i = 0; i < 12; ++i) {
            int p2 = mk_prog(VSQ, FSQ);
            if (p2 < 0) { printf("cprog fail @%d\n", i); return 1; }
        }
        c1 = now_ms();
        printf("glsl_compile: %.3f us / pair (VS+FS, link with zglsl)\n",
               (c1 - c0) * 1000.0 / 12.0);
    }
    return 0;
}
