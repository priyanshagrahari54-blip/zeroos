#include <assert.h>
#include <stdio.h>
#include "i915_ironlake_core.h"

int main(void) {
    /* 1. Native G560 1366x768 @ 60 Hz with 64B-aligned stride. */
    uint32_t stride_1366 = (1366U * 4U + 63U) & ~63U; /* 5504 */
    assert(ilk_mode_valid(1366U, 768U, 60U, stride_1366) == 1);
    assert(ilk_mode_valid(1366U, 768U, 60U, 1366U * 4U) == 0); /* not 64B aligned */
    assert(ilk_mode_valid(3840U, 2160U, 60U, 3840U * 4U) == 0); /* outside Gen5 */
    assert(ilk_mode_valid(1024U, 768U, 60U, 4096U) == 1);

    /* 2. Hardware cursor sign-bit encoding. */
    assert(ilk_cursor_pos_encode(10, 20) == ((20U << 16) | 10U));
    assert(ilk_cursor_pos_encode(-5, -12) ==
           (((ILK_CURSOR_POS_SIGN | 12U) << 16) | (ILK_CURSOR_POS_SIGN | 5U)));

    /* 3. Backlight PWM duty clamping. */
    assert(ilk_pwm_duty_encode(1000U, 0U) == 0U);
    assert(ilk_pwm_duty_encode(1000U, 50U) == 500U);
    assert(ilk_pwm_duty_encode(1000U, 150U) == 1000U);

    /* 4. 0% CPU Hardware Pipe Gamma LUT (Warm/Night Eye Protection). */
    assert(ilk_gamma_lut_entry(200U, 100U, 100U, 100U) ==
           ((200U << 16) | (200U << 8) | 200U));
    uint32_t warm = ilk_gamma_lut_entry(200U, 100U, 85U, 65U);
    assert(((warm >> 16) & 0xFFU) == 200U);
    assert(((warm >> 8) & 0xFFU) == 170U);
    assert((warm & 0xFFU) == 130U);

    puts("i915-ironlake-core-test: PASS");
    return 0;
}
