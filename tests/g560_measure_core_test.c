/* Host test for kernel/g560_measure_core.c: the pure gauge behind the
 * physical G560 evidence probe. Pins the fail-honest contract: absent
 * samples count as gaps and never become aggregates, the first valid
 * sample seeds peak/min, and the mean is exact integer arithmetic. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "../kernel/g560_measure_core.h"

int main(void)
{
    struct zeroos_g560_measure_gauge g;

    /* Empty gauge: no data, mean must not be read as a measurement. */
    zeroos_g560_gauge_init(&g);
    assert(g.samples == 0 && g.gaps == 0);
    assert(zeroos_g560_gauge_has_data(&g) == 0);
    assert(zeroos_g560_gauge_mean_mc(&g) == 0);

    /* Invalid samples are gaps only. */
    zeroos_g560_gauge_sample(&g, 0, 999999);
    zeroos_g560_gauge_sample(&g, 0, -5000);
    assert(g.samples == 0 && g.gaps == 2);
    assert(zeroos_g560_gauge_has_data(&g) == 0);

    /* First valid sample seeds peak and min. */
    zeroos_g560_gauge_sample(&g, 1, 45000);
    assert(g.samples == 1);
    assert(g.peak_mc == 45000 && g.min_mc == 45000);
    assert(zeroos_g560_gauge_mean_mc(&g) == 45000);

    /* Peak/min/mean over a mixed run, incl. a negative reading. */
    zeroos_g560_gauge_sample(&g, 1, 52000);
    zeroos_g560_gauge_sample(&g, 1, 38000);
    zeroos_g560_gauge_sample(&g, 1, -2000);
    zeroos_g560_gauge_sample(&g, 0, 52000);
    assert(g.samples == 4 && g.gaps == 3);
    assert(g.peak_mc == 52000 && g.min_mc == -2000);
    /* (45000 + 52000 + 38000 - 2000) / 4 = 133000 / 4 = 33250 */
    assert(zeroos_g560_gauge_mean_mc(&g) == 33250);

    /* Truncating mean toward zero for negative sums. */
    zeroos_g560_gauge_init(&g);
    zeroos_g560_gauge_sample(&g, 1, -5001);
    zeroos_g560_gauge_sample(&g, 1, -1);
    assert(zeroos_g560_gauge_mean_mc(&g) == -2501);

    /* Null gauge is a safe no-op everywhere. */
    zeroos_g560_gauge_sample(0, 1, 45000);
    zeroos_g560_gauge_init(0);
    assert(zeroos_g560_gauge_has_data(0) == 0);
    assert(zeroos_g560_gauge_mean_mc(0) == 0);

    puts("g560_measure_core_test: PASS");
    return 0;
}
