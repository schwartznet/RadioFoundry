// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Two string-building steps the fork's menus do often, kept as calls rather than repeated at each site (smaller)
#ifndef UI_MENUS_SB_H
#define UI_MENUS_SB_H

#include "fmt.h"

// s, then v in decimal
static __attribute__((noinline, unused)) void sb_str_u(sbuf_t *b, const char *s, uint32_t v)
{
	sb_str(b, s);
	sb_u32(b, v, 1);
}

// A new line, then s
static __attribute__((noinline, unused)) void sb_line(sbuf_t *b, const char *s)
{
	sb_chr(b, '\n');
	sb_str(b, s);
}

#endif
