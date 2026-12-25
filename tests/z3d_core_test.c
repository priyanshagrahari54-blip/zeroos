#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include "z3d_core.h"

#define W 320
#define H 240
static uint32_t fb_col[W * H];
static uint16_t fb_z[W * H];

int main(void) {
    /* 1. Quarter-wave Q16 trig sanity */
    assert(z3d_sin_q16(0) == 0);
    assert(z3d_sin_q16(64) == 65535);
    assert(z3d_sin_q16(128) == 0);
    assert(z3d_sin_q16(192) == -65535);
    assert(z3d_cos_q16(0) == 65535);
    assert(z3d_cos_q16(64) == 0);

    /* 2. Build MVP for a spinning 3D cube */
    struct z3d_mat4 ry, rx, tr, proj, mv, mvp, tmp;
    z3d_mat4_rotate_y(&ry, 28);
    z3d_mat4_rotate_x(&rx, 18);
    z3d_mat4_translate(&tr, 0, 0, 4 * Z3D_ONE);
    z3d_mat4_perspective(&proj, (Z3D_ONE * 3) / 2, (W * Z3D_ONE) / H,
                         Z3D_ONE / 2, 20 * Z3D_ONE);
    z3d_mat4_mul(&rx, &ry, &tmp);
    z3d_mat4_mul(&tr, &tmp, &mv);
    z3d_mat4_mul(&proj, &mv, &mvp);

    /* 3. Execute D3D10-style stateless command buffer */
    struct z3d_fb fb = { fb_col, fb_z, W, H, W };
    struct z3d_cmd_buf cb;
    struct z3d_stats st = { 0 };
    z3d_cmd_reset(&cb);
    assert(z3d_cmd_clear(&cb, 0x101820U) == 0);
    assert(z3d_cmd_set_light(&cb, (struct z3d_vec3){ -Z3D_ONE / 2, Z3D_ONE, -Z3D_ONE }, 80U) == 0);
    assert(z3d_cmd_set_mvp(&cb, &mvp) == 0);
    assert(z3d_cmd_draw_mesh(&cb, z3d_unit_cube_mesh(), 1U) == 0);
    assert(z3d_cmd_execute(&cb, &fb, &st) == 0);

    assert(st.cmds_executed == 4U);
    assert(st.tris_submitted == 12U);
    assert(st.tris_drawn >= 2U && st.tris_drawn <= 6U); /* closed cube backface culled! */
    assert(st.pixels_shaded > 1500U);
    assert(fb_col[0] == 0x101820U);                     /* corner stays cleared */
    assert(fb_col[(H / 2) * W + (W / 2)] != 0x101820U); /* center hits lit cube! */
    assert(fb_z[(H / 2) * W + (W / 2)] < 0xFFFFU);      /* Z-buffer written! */

    /* 4. Real Z-buffer occlusion check: near green covers far red, far red does NOT overwrite near green */
    z3d_clear(&fb, 0x000000U);
    z3d_draw_tri(&fb, 100, 100, 1000U, 200, 100, 1000U, 150, 200, 1000U, 0x00FF00U, &st);
    z3d_draw_tri(&fb, 100, 100, 5000U, 200, 100, 5000U, 150, 200, 5000U, 0xFF0000U, &st);
    assert(fb_col[130 * W + 150] == 0x00FF00U);

    /* 5. Intel Ironlake Gen5 3DPRIMITIVE + full RCS batch builder */
    uint32_t pkt[6];
    assert(z3d_ilk_encode_3dprimitive(Z3D_TOPO_TRILIST, 36U, 0U, 1U, pkt) == 0);
    assert(pkt[0] == (0x7B000004U | (Z3D_TOPO_TRILIST << 10)));
    assert(pkt[1] == 36U && pkt[3] == 1U);
    assert(z3d_ilk_mi_batch_end() == 0x05000000U);
    assert(z3d_ilk_encode_3dprimitive(Z3D_TOPO_TRILIST, 0U, 0U, 1U, pkt) == -1);

    uint32_t bstart[2];
    assert(z3d_ilk_encode_batch_start(0x00200000U, bstart) == 0);
    assert(bstart[0] == 0x18800000U && bstart[1] == 0x00200000U);
    assert(z3d_ilk_encode_batch_start(0x00200010U, bstart) == -1); /* unaligned */

    uint32_t batch[32];
    int dw = z3d_ilk_build_rcs_batch(0x00100000U, 0x00180000U, 24U, 24U * 36U,
                                     Z3D_TOPO_TRILIST, 36U, batch, 32U);
    assert(dw == 22);
    assert(batch[0] == 0x69040001U);           /* PIPELINE_SELECT 3D */
    assert(batch[1] == 0x61010006U);           /* STATE_BASE_ADDRESS */
    assert(batch[9] == 0x78080003U);           /* 3DSTATE_VERTEX_BUFFERS */
    assert(batch[dw - 2] == 0x02000000U);      /* MI_FLUSH */
    assert(batch[dw - 1] == 0x05000000U);      /* MI_BATCH_BUFFER_END */
    assert(z3d_ilk_build_rcs_batch(0x00100001U, 0x00180000U, 24U, 24U,
                                   Z3D_TOPO_TRILIST, 3U, batch, 32U) == -1);

    /* 6. Textured + Blinn-Phong specular + wireframe cube render check */
    uint32_t tex_px[16 * 16];
    for (uint32_t y = 0; y < 16U; ++y)
        for (uint32_t x = 0; x < 16U; ++x)
            tex_px[y * 16U + x] = (((x >> 2) ^ (y >> 2)) & 1U) ? 0x5EF5C4U : 0x1D3642U;
    struct z3d_tex tex = { tex_px, 16U, 16U, 15U, 15U };
    struct z3d_stats tst = { 0 };
    z3d_clear(&fb, 0x0E1820U);
    z3d_draw_mesh_textured(&fb, z3d_unit_cube_mesh(), &tex, &mvp,
                           (struct z3d_vec3){ -Z3D_ONE / 3, Z3D_ONE, Z3D_ONE * 2 / 3 },
                           90U, 140U, 1U, 0x4AE6F6U, &tst);
    assert(tst.tris_drawn >= 2U && tst.pixels_shaded > 1500U);
    assert(fb_col[(H / 2) * W + (W / 2)] != 0x0E1820U);

    printf("z3d-core-test: PASS (tris_drawn=%u culled=%u px=%u rcs_dw=%d)\n",
           st.tris_drawn, st.tris_culled, st.pixels_shaded, dw);
    return 0;
}
