/* zglsl — GLSL ES 3.00 subset -> zwgsl IR compiler (S5B §4.2).
 *
 * Compiles a vertex + fragment shader pair (GLSL ES 3.00 subset:
 * float vec2-4 int ivec2-4 bool bvec2-4 mat2-4 sampler2D, precision
 * highp/mediump/lowp ignored, in/out/uniform/const, layout(location=N),
 * decl/assign/if/else/for/while/return/break/continue/blocks, function
 * calls (inlined, definition before use), swizzles, constructors, the
 * full §4.2 builtin list, texture(sampler2D, vec2 [, float bias]) and
 * textureLod, gl_Position, gl_FragColor or a fragment `out`).
 *
 * The output IR runs on the SAME zwgsl_run interpreter (and the same
 * SSE2 kernel) as WGSL output.  Uniform layout: sequential float
 * packing in float[256]; matrices are N column vec4s (mat2=8, mat3=12,
 * mat4=16 floats) so uniformMatrixNfv uploads are column-major with
 * vec4 stride.  Varyings match by name between stages (VS `out` slot
 * order assigns slots; FS `in` names must match).  int/bool are carried
 * as floats (int division truncates to float division - documented
 * subset); `==` on vectors compares all lanes.
 */
#ifndef ZEROOS_DESKTOP_ZGLSL_H
#define ZEROOS_DESKTOP_ZGLSL_H

#include <zeroos/desktop/zwgsl.h>

int zglsl_compile2(struct zwgsl_ir *ir, struct zwgsl_prog *prog,
                   const char *vs, uint32_t vs_len,
                   const char *fs, uint32_t fs_len);

#endif
