/* Private to time/. */
#ifndef TIME_IMPL_H
#define TIME_IMPL_H

#include "libc.h"
#include <time.h>

static inline int is_leap(int64_t y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }
int64_t __days_from_civil(int64_t y, unsigned m, unsigned d);
int __seconds_to_tm(int64_t t, struct tm *tm);          /* UTC; -1 and EOVERFLOW */
int64_t __tm_to_seconds(const struct tm *tm);           /* normalises any values */

#endif
