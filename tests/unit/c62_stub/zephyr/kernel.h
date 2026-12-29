/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* What radio_C62.cpp uses of Zephyr, for tests on the host */
#ifndef C62_STUB_KERNEL_H
#define C62_STUB_KERNEL_H

#include <stdio.h>

#define printk printf
#define k_usleep(us) ((void)(us))

#endif /* C62_STUB_KERNEL_H */
