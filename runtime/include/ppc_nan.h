/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <stdint.h>
#include <string.h>

#define PPC_NAN_QUIET_BIT 0x0008000000000000ull
#define PPC_NAN_DEFAULT 0x7FF8000000000000ull

static inline double ppc_nan_quiet(double d) {
    uint64_t u;
    memcpy(&u, &d, 8);
    u |= PPC_NAN_QUIET_BIT;
    memcpy(&d, &u, 8);
    return d;
}

static inline double ppc_nan_default(void) {
    uint64_t u = PPC_NAN_DEFAULT;
    double d;
    memcpy(&d, &u, 8);
    return d;
}

static inline double ppc_nan(double a, double b, double c) {
    return a != a ? ppc_nan_quiet(a) : b != b ? ppc_nan_quiet(b) : c != c ? ppc_nan_quiet(c) : ppc_nan_default();
}
