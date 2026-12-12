/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
typedef struct {
 int (*gnm_load)(void);             /* positive module handle is success */
 int (*gnm_inventory)(void);        /* independently enumerate same handle */
 int (*core)(void);                 /* Sysmodule calls require exactly zero */
 int (*wrap)(void);
 int (*videodec)(void);
 int (*videodec_inventory)(void);
} HwiDependencyOps;
int hwi_native_dependencies(const HwiDependencyOps*);
