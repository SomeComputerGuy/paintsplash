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

static inline double ppc_nan2(double x, double y, double r) {
    if (__builtin_expect(x != x, 0)) return ppc_nan_quiet(x);
    if (__builtin_expect(y != y, 0)) return ppc_nan_quiet(y);
    if (__builtin_expect(r != r, 0)) return ppc_nan_default();
    return r;
}

static inline double ppc_nan3(double a, double b, double c, double r) {
    if (__builtin_expect(a != a, 0)) return ppc_nan_quiet(a);
    if (__builtin_expect(b != b, 0)) return ppc_nan_quiet(b);
    if (__builtin_expect(c != c, 0)) return ppc_nan_quiet(c);
    if (__builtin_expect(r != r, 0)) return ppc_nan_default();
    return r;
}
