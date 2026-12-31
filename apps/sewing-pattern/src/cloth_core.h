/*
 * cloth_core.h — shared constants of the sewing-pattern Modern C+ core. The
 * Cloth solver class and its pattern classes are defined in cloth_core.cp.
 */
#ifndef CLOTH_CORE_H
#define CLOTH_CORE_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "cplus/cplus.h"

#define SEW_MAX_COLS 40
#define SEW_MAX_ROWS 28
#define SEW_MAX_PARTICLES (SEW_MAX_COLS * SEW_MAX_ROWS)
#define SEW_MAX_CONSTRAINTS (SEW_MAX_PARTICLES * 3)
#define SEW_FIXED_DT (1.0f / 60.0f)
#define SEW_GRAVITY 900.0f
#define SEW_DAMPING 0.985f
#define SEW_DEFAULT_ITERS 8
#define SEW_HANDLES 3

#endif
