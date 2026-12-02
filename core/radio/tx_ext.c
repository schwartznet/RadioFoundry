// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// TX past bands (board_fork.h, docs/spec/tx-ext.md): a board without it. The DM-32's board.c has its own
#include "board_fork.h"
#include "config.h"
#if CONFIG_TX_EXT

__attribute__((weak)) bool board_tx_ext_have(void)
{
	return false;
}

__attribute__((weak)) void board_tx_ext_set(bool on)
{
	(void)on;
}
#endif
