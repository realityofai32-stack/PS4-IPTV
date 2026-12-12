/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <stdint.h>
int diag_log(const char *format, ...);
int diag_before(const char *operation);
int diag_after(const char *operation, int64_t result);
#ifdef HWDIAG_PIGLET
int piglet_control_open(void);
#endif
