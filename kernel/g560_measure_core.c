#include "g560_measure_core.h"

void zeroos_g560_gauge_init(struct zeroos_g560_measure_gauge *gauge)
{
    if (gauge == 0)
        return;
    gauge->samples = 0;
    gauge->gaps = 0;
    gauge->peak_mc = 0;
    gauge->min_mc = 0;
    gauge->sum_mc = 0;
}

void zeroos_g560_gauge_sample(struct zeroos_g560_measure_gauge *gauge,
                              int valid, int32_t temp_mc)
{
    if (gauge == 0) {
        return;
    }
    if (!valid) {
        gauge->gaps++;
        return;
    }
    if (gauge->samples == 0) {
        gauge->peak_mc = temp_mc;
        gauge->min_mc = temp_mc;
    } else {
        if (temp_mc > gauge->peak_mc)
            gauge->peak_mc = temp_mc;
        if (temp_mc < gauge->min_mc)
            gauge->min_mc = temp_mc;
    }
    gauge->samples++;
    gauge->sum_mc += temp_mc;
}

int32_t zeroos_g560_gauge_mean_mc(const struct zeroos_g560_measure_gauge *gauge)
{
    if (gauge == 0 || gauge->samples == 0)
        return 0;
    return (int32_t)(gauge->sum_mc / (int64_t)gauge->samples);
}

int zeroos_g560_gauge_has_data(const struct zeroos_g560_measure_gauge *gauge)
{
    return gauge != 0 && gauge->samples != 0;
}
