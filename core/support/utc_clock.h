// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The radio's UTC clock (docs/spec/otar.md 7.4): a time from a source, carried forward on the millisecond clock. RAM
// only: after a restart it waits for its next source, or the board's backed real-time clock (hal_rtc.h) gives it. One writer (the radio task); readers on any task take a copy
#ifndef RFOUNDRY_UTC_CLOCK_H
#define RFOUNDRY_UTC_CLOCK_H

#include <stdbool.h>
#include <stdint.h>

enum { UTC_SRC_NONE, UTC_SRC_GPS, UTC_SRC_HAND, UTC_SRC_RTC, UTC_SRC_NET };	// NET: a net control's TIME (otar.md 7.4)

// The time is unix_s at millisecond now_ms, from src
void utc_clock_set(int64_t unix_s, uint32_t now_ms, uint8_t src);
// UTC seconds now; false (and *unix_s untouched) when no source set it since the start. *src may be NULL
bool utc_clock_now(uint32_t now_ms, int64_t *unix_s, uint8_t *src);
// The writer's task, every so often (the radio task's poll): the time carried past the millisecond clock's wrap. A
// clock left alone for UTC_KEEP_MS has its base moved up to now, so a time set once still counts after 49.7 days
#define UTC_KEEP_MS	(24u * 86400u * 1000u)
void utc_clock_keep(uint32_t now_ms);
// Forget the time (a test, or the emergency wipe's restart)
void utc_clock_clear(void);

#endif
