#ifndef ZEROOS_DESKTOP_ZWGSL_H
#define ZEROOS_DESKTOP_ZWGSL_H

/* zwgsl — WGSL subset -> flat IR compiler (zbrowser "zwgsl").
 *
 * Compiles @vertex / @fragment entry points from a WGSL subset into a
 * fixed-pool IR that zwebgl2 (or zwebgpu) interprets per vertex/fragment.
 *
 * Accepted grammar (everything bounds-checked, zero heap):
 *   - global:  struct Name { field : type, ... }   (std140 layout)
 *              @group(0) @binding(0) var<uniform> name : Name;
 *              var tex : texture_2d<f32>;  @group(0) @binding(1) var smp : sampler;
 *   - types:   f32, i32, bool, vec2/3/4<f32>, mat2x2/mat3x3/mat4x4<f32>
 *   - entry:   @vertex fn name(@location(N) x : T, ...) -> @builtin(position) vec4<f32>
 *              @fragment fn name(@location(N) x : T, ...)
 *                -> @location(0) vec4<f32>   (or @builtin(frag_depth) f32 tail)
 *   - stmts:   let x = E;  var x : T = E;  x = E;  x.field = E;
 *              return E;  discard;  if (B) { .. } else { .. }
 *   - exprs:   literals, identifiers, swizzles (.xyzw/.rgba), field access,
 *              member struct access (one level), + - * /, unary -, comparisons,
 *              calls: vec2/3/4<f32>(...), mat2/3/4(...), dot, normalize,
 *              length, max, min, abs, sqrt, floor, mix, clamp, step,
 *              textureSample(tex, smp, uv)
 *
 * std140 (matches WGSL/WebGL uniform layout): float/int 4, vec2 8,
 * vec3 16-aligned but 12 bytes used, vec4 16, mat4 4 x 16 columns,
 * struct = rounded up to 16 (zwgsl_layout() computes offsets).
 *
 * IR: one op = 16 bytes (op, dst, a, b, imm). Pool: ZWGSL_IR_MAX 8192 ops
 * shared by all programs; each program owns an [start,len) window. Registers
 * are vec4<f32> slots (ZWGSL_REGS 48) — scalars live in .x.
 *
 * Errors: -ZD_EINVAL syntax/semantics, -ZD_EOVERFLOW pools/bounds. */

#include <zeroos/desktop/common.h>

#define ZWGSL_IR_MAX     8192
#define ZWGSL_REGS       48
#define ZWGSL_MAX_UNIFORMS 64
#define ZWGSL_MAX_ATTRS  8
#define ZWGSL_MAX_VARYS  16
#define ZWGSL_MAX_FIELDS 16
#define ZWGSL_MAX_STRUCTS 8

/* ---- IR opcodes ---- */
enum zwgsl_op {
    ZWGSL_OP_NOP = 0,
    ZWGSL_OP_MOV,        /* dst = a */
    ZWGSL_OP_INS,        /* dst = a; dst[imm] = b.x */
    ZWGSL_OP_ADD,        /* dst = a + b (componentwise) */
    ZWGSL_OP_SUB,
    ZWGSL_OP_MUL,
    ZWGSL_OP_DIV,
    ZWGSL_OP_NEG,        /* dst = -a */
    ZWGSL_OP_SWIZ,       /* dst = swizzle(a, imm): imm = 4 x 2-bit src comps */
    ZWGSL_OP_DOT,        /* dst.x = dot4(a,b) broadcast */
    ZWGSL_OP_DOT3,
    ZWGSL_OP_NORM,       /* dst = normalize(a) */
    ZWGSL_OP_LEN,        /* dst.x = length(a) */
    ZWGSL_OP_MAX,        /* dst = max(a,b) componentwise */
    ZWGSL_OP_MIN,
    ZWGSL_OP_ABS,
    ZWGSL_OP_SQRT,
    ZWGSL_OP_FLOOR,
    ZWGSL_OP_MIX,        /* dst = mix(a,b,imm-as-scalar-reg) packed: a,b,c */
    ZWGSL_OP_CLAMP,      /* dst = clamp(a, b.x, regs[imm].x) */
    ZWGSL_OP_STEP,       /* dst = step(a.x, b) */
    ZWGSL_OP_CMP,        /* dst.x = a < b (1.0/0.0) */
    ZWGSL_OP_LOAD_ATTR,  /* dst = attr[imm] (vertex fetch; a = base index) */
    ZWGSL_OP_LOAD_UNIF,  /* dst = uniforms.vec4[imm] */
    ZWGSL_OP_LOAD_SCAL,  /* dst.x = uniform scalar at float index imm */
    ZWGSL_OP_LOAD_VARY,  /* dst = varying[imm] (fragment stage) */
    ZWGSL_OP_STORE_VARY, /* varying[imm] = a (vertex stage) */
    ZWGSL_OP_STORE_POS,  /* gl_Position = a */
    ZWGSL_OP_STORE_FRAG, /* frag color = a */
    ZWGSL_OP_TEX,        /* dst = textureSample(tex0, a.xy) */
    ZWGSL_OP_JZ,         /* if a.x == 0 jump to imm */
    ZWGSL_OP_JMP,        /* jump to imm */
    ZWGSL_OP_RET,
    /* GLSL ES 3.00 builtins (§4.2); componentwise unless noted */
    ZWGSL_OP_RADIANS,
    ZWGSL_OP_DEGREES,
    ZWGSL_OP_SIN,
    ZWGSL_OP_COS,
    ZWGSL_OP_TAN,
    ZWGSL_OP_ASIN,
    ZWGSL_OP_ACOS,
    ZWGSL_OP_ATAN,       /* atan(a) */
    ZWGSL_OP_ATAN2,      /* atan(a, b) = atan2(y=a, x=b) */
    ZWGSL_OP_POW,        /* pow(a, b) */
    ZWGSL_OP_EXP,
    ZWGSL_OP_LOG,
    ZWGSL_OP_EXP2,
    ZWGSL_OP_LOG2,
    ZWGSL_OP_INVERSESQRT,
    ZWGSL_OP_SIGN,
    ZWGSL_OP_CEIL,
    ZWGSL_OP_FRACT,
    ZWGSL_OP_MOD,        /* a - b*floor(a/b) */
    ZWGSL_OP_SMOOTHSTEP, /* smoothstep(a, b, regs[imm]) */
    ZWGSL_OP_DISTANCE,   /* d.x = length(a-b) */
    ZWGSL_OP_CROSS,      /* cross(a, b) xyz */
    ZWGSL_OP_REFLECT,    /* I - 2*dot(N,I)*N  (a=I, b=N) */
    ZWGSL_OP_REFRACT,    /* refract(a, b, regs[imm].x) */
    ZWGSL_OP_TEXBIAS,    /* texture(tex, a.xy, regs[imm].x); bias ignored */
    ZWGSL_OP_TEXLOD,     /* textureLod: LOD-0 only (documented) */
    ZWGSL_OP_LD_PTR,     /* dst = regs[(int)regs[a].x + (b==255?0:(int)regs[b].x)] */
    ZWGSL_OP_ST_PTR      /* regs[(int)regs[a].x + (imm==255?0:(int)regs[imm].x)] = regs[b] */
};

struct zwgsl_opq {
    uint8_t op;
    uint8_t dst;
    uint8_t a;
    uint8_t b;
    uint32_t imm;
};

struct zwgsl_field {
    char name[24];
    uint32_t offset;    /* std140 byte offset */
    uint32_t size;      /* std140 size */
    uint8_t kind;       /* 0 f32, 1 vec2, 2 vec3, 3 vec4, 4 mat4, 5 mat3, 6 mat2 */
    uint8_t fattr;      /* 0 none, 1 @builtin(position), 2 @location */
    uint8_t fidx;       /* location index */
};

struct zwgsl_uniform {
    char name[24];
    uint32_t offset;    /* byte offset in std140 block */
    uint32_t size;
    uint8_t kind;
    uint8_t is_struct;
    uint8_t is_uni_block; /* 1 = the var<uniform> instance (std140 block) */
    uint8_t field_count;
    struct zwgsl_field fields[ZWGSL_MAX_FIELDS];
};

struct zwgsl_prog {
    uint32_t vs_start, vs_len;   /* IR window for the vertex entry */
    uint32_t fs_start, fs_len;   /* IR window for the fragment entry */
    uint8_t attr_count;          /* @location count (vertex inputs) */
    uint8_t attr_size[ZWGSL_MAX_ATTRS];  /* floats per attr (3=vec3, 4=vec4) */
    char attr_names[ZWGSL_MAX_ATTRS][24];
    uint8_t vary_count;
    uint8_t vary_size[ZWGSL_MAX_VARYS];
    char vary_names[ZWGSL_MAX_VARYS][24];
    uint8_t uni_count;
    struct zwgsl_uniform unis[ZWGSL_MAX_UNIFORMS];
    uint32_t uni_size;           /* std140 block bytes (rounded to 16) */
    uint8_t reg_n;               /* regs 0..reg_n-1 used by either entry;
                                  * a run must clear only these */
};

/* Shared IR pool (one for the process; programs take windows). */
struct zwgsl_ir {
    struct zwgsl_opq ops[ZWGSL_IR_MAX];
    uint32_t used;
};

void zwgsl_ir_reset(struct zwgsl_ir *ir);

/* Compile one module (WGSL text) into prog's IR windows. */
int zgsl_compile(struct zwgsl_ir *ir, struct zwgsl_prog *prog,
                 const char *src, uint32_t len);
int zwgsl_compile(struct zwgsl_ir *ir, struct zwgsl_prog *prog,
                  const char *src, uint32_t len); /* alias of zgsl_compile */

/* std140 layout of a struct declaration (unit test + uniform upload). */
uint32_t zwgsl_layout(struct zwgsl_uniform *u); /* -> total size */

/* Interpretation (used by zwebgl2; also unit-tested directly). */
struct zwgsl_vctx {
    float regs[ZWGSL_REGS][4];
    float varyings[ZWGSL_MAX_VARYS][4];
    float uniforms[256];     /* the float[256] uniform store (1KB) */
    const float *attrs[ZWGSL_MAX_ATTRS];
    uint32_t attr_stride[ZWGSL_MAX_ATTRS]; /* floats between vertices */
    float pos[4];
    float frag[4];
    float depth;
    int discard;
    /* texture unit 0 (rgba8), sampled by OP_TEX/TEXBIAS/TEXLOD */
    const uint8_t *tex;
    int tex_w, tex_h;
    int tex_wrap_s, tex_wrap_t; /* 0 = clamp, 1 = repeat */
};

/* SSE2 4-wide kernel (§4.2 second executor, same IR + same semantics;
 * vec4 <-> __m128).  Falls back to zwgsl_run on non-SSE2 targets. */
int zwgsl_run_sse2(const struct zwgsl_ir *ir, uint32_t start, uint32_t len,
                   struct zwgsl_vctx *ctx);
/* register-window variant: only regs 0..nregs-1 are loaded/stored (the
 * caller clears exactly those, per prog->reg_n) */
int zwgsl_run_sse2n(const struct zwgsl_ir *ir, uint32_t start, uint32_t len,
                    struct zwgsl_vctx *ctx, uint8_t nregs);

int zwgsl_run(const struct zwgsl_ir *ir, uint32_t start, uint32_t len,
              struct zwgsl_vctx *ctx);

#endif
