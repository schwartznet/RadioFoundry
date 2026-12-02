// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// 220 MHz transmit (board_fork.h, docs/spec/tx-220.md): a board without the band. The DM-32's board.c has its own
#include "board_fork.h"
#include "config.h"
#if CONFIG_TX_220

__attribute__((weak)) bool board_tx220_have(void)
{
	return false;
}

__attribute__((weak)) void board_tx220_set(bool on)
{
	(void)on;
}
#endif
