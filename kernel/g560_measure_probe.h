#ifndef ZEROOS_G560_MEASURE_PROBE_H
#define ZEROOS_G560_MEASURE_PROBE_H

/* Physical G560 measurement probe launcher. Compiled in only under
 * ZEROOS_TEST_G560_MEASURE_PROBE (make iso-g560-measure); the default
 * build carries an empty translation unit. See
 * kernel/g560_measure_probe.c for the exact serial markers the
 * host-side collector (tools/g560_collect.py) parses. */
void g560_measure_probe_start(void);

#endif
