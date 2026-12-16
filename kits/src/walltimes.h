/**
 * @file walltimes.h
 * @brief Force-included into memspeed.c (`-include walltimes.h`) to time it by wall clock.
 *
 * memspeed.c times each size with times() and tms_utime. On this arm64 kernel
 * (hrev60072+2735, b75462f9a9) user CPU time is booked as system time (a
 * user-mode bash loop of 9.9 s reports user 0.003 s, sys 9.88 s), so
 * tms_utime barely moves and memspeed reports figures like 3.6 TB/s.
 * memspeed is single-threaded and CPU-bound, so wall time is a fair
 * substitute. This header replaces times() with a function that puts the
 * CLOCK_MONOTONIC time in microseconds (CLK_TCK is 1000000 on Haiku) into
 * tms_utime. The benchmark source itself is unchanged.
 */
#ifndef BENCH_WALLTIMES_H
#define BENCH_WALLTIMES_H

#include <sys/times.h>	/* included first, so the macro below cannot rename its declaration */
#include <time.h>

/** @brief times() replacement: wall clock in microseconds in tms_utime and as the return value. */
static inline clock_t
bench_wall_times(struct tms* buffer)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	clock_t now = (clock_t)ts.tv_sec * 1000000 + (clock_t)(ts.tv_nsec / 1000);
	buffer->tms_utime = now;
	buffer->tms_stime = 0;
	buffer->tms_cutime = 0;
	buffer->tms_cstime = 0;
	return now;
}

#define times(buffer) bench_wall_times(buffer)

#endif
