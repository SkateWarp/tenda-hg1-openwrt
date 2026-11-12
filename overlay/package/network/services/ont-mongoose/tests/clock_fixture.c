/* SPDX-License-Identifier: GPL-2.0-only */
#include "mongoose.h"
#include <assert.h>

static unsigned calls;
int __wrap_clock_gettime(clockid_t clock, struct timespec *ts)
{
    assert(clock == CLOCK_MONOTONIC);
    ts->tv_sec = 1234 + calls;
    ts->tv_nsec = calls ? 1000000 : 999999999;
    calls++;
    return 0;
}

int __wrap_gettimeofday(struct timeval *tv, void *tz)
{
    (void)tv;
    (void)tz;
    assert(!"wall-clock access in monotonic timer");
    return -1;
}

int main(void)
{
    assert(!strcmp(MG_VERSION, "7.23"));
    assert(mg_millis() == 1234999);
    assert(mg_millis() == 1235001);
    assert(calls == 2);
    return 0;
}
