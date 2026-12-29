/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* What radio_C62.cpp uses of Zephyr's PWM, for tests on the host */
#ifndef C62_STUB_PWM_H
#define C62_STUB_PWM_H

#include <stdint.h>

struct pwm_dt_spec {
    int unused;
};
static const struct pwm_dt_spec pwm_rf_apc = { 0 };

#define PWM_USEC(us) ((us) * 1000u)
#define pwm_set_dt(spec, period, pulse) \
    ((void)(spec), (void)(period), (void)(pulse), 0)

#endif /* C62_STUB_PWM_H */
