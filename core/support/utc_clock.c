// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The radio's UTC clock: see utc_clock.h
#include "support/utc_clock.h"
#include "hal_rtc.h"

// A board without a backed real-time clock (board.toml clock rtc) holds nothing: its own hal_rtc_* replace these. A host
// test that stands in for the board's clock defines HAL_RTC_HOST (the host build drops the weak attribute)
#ifndef HAL_RTC_HOST
__attribute__((weak)) bool hal_rtc_get(int64_t *unix_s)
{
	(void)unix_s;
	return false;
}

__attribute__((weak)) bool hal_rtc_set(int64_t unix_s)
{
	(void)unix_s;
	return false;
}
#endif

// Written by one task. A reader may see a half-written pair across a set; the set moves the time by little (a GPS
// fix every minute), and the sequence count makes a reader that raced it try once more
static volatile uint32_t seq;
static volatile int64_t base_s;
static volatile uint32_t base_ms;
static volatile uint8_t source;

void utc_clock_set(int64_t unix_s, uint32_t now_ms, uint8_t src)
{
	seq++;
	base_s = unix_s;
	base_ms = now_ms;
	source = src;
	seq++;
}

// Milliseconds from the base to now. A caller on another task took its `now` before the writer set a base with a
// later one (a GPS fix every minute, a TIME): the unsigned difference of a now a few ms older than the base reads as
// 49.7 days, and the time went out that far ahead (a TIME to a member without a clock, which then refused every right
// one). A now up to UTC_BEHIND_MS before the base is the base's own instant: 0. Anything else is time that passed
// (utc_clock_keep moves the base up every UTC_KEEP_MS, 24 days, so a real difference stays far below the wrap)
#define UTC_BEHIND_MS	60000u
static uint32_t since(uint32_t now_ms, uint32_t base)
{
	uint32_t d = now_ms - base;
	return (uint32_t)(0u - d) <= UTC_BEHIND_MS ? 0u : d;
}

bool utc_clock_now(uint32_t now_ms, int64_t *unix_s, uint8_t *src)
{
	for (int tries = 0; tries < 3; tries++) {
		uint32_t s0 = seq;
		uint8_t from = source;
		int64_t b = base_s;
		uint32_t ms = base_ms;
		if (s0 != seq || (s0 & 1u))
			continue;
		if (from == UTC_SRC_NONE)
			return false;
		*unix_s = b + (int64_t)(since(now_ms, ms) / 1000u);
		if (src != 0)
			*src = from;
		return true;
	}
	return false;
}

// The millisecond clock wraps after 49.7 days: a time set once (by hand, by TIME, by the board's clock at the start)
// and never again would jump back by that much. The base moves up with the clock, in whole seconds, long before
void utc_clock_keep(uint32_t now_ms)
{
	uint32_t passed = since(now_ms, base_ms);	// (a now just before the base must not move it up by 49.7 days)
	if (source == UTC_SRC_NONE || passed < UTC_KEEP_MS)
		return;
	seq++;
	base_s += (int64_t)(passed / 1000u);
	base_ms += passed / 1000u * 1000u;
	seq++;
}

void utc_clock_clear(void)
{
	seq++;
	source = UTC_SRC_NONE;
	seq++;
}
