// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The debug link's chip commands, the portable parts (dl_chip.h)
#include "debuglink/dl_chip.h"
#include "debuglink/debuglink_proto.h"

static bool inside(uint32_t addr, uint32_t len, uint32_t lo, uint32_t hi)
{
	// len >= 1; no overflow: addr <= hi and len - 1 <= hi - addr
	return addr >= lo && addr <= hi && (len - 1u) <= (hi - addr);
}

bool dl_mem_allowed(uint32_t addr, uint32_t len, bool (*window)(unsigned i, hal_mem_window_t *w))
{
	hal_mem_window_t w;

	if (len == 0 || window == NULL) {
		return false;
	}
	for (unsigned i = 0; window(i, &w); i++) {
		if (inside(addr, len, w.lo, w.hi)) {
			return !w.words || ((addr | len) & 3u) == 0;
		}
	}
	return false;
}

uint8_t dl_reboot_check(uint8_t mode, uint32_t token, const hal_chip_t *chip, bool transmitting)
{
	if (chip == NULL) {
		return DL_REBOOT_NO_CHIP;
	}
	if (token != chip->uid[0]) {
		return DL_REBOOT_BAD_TOKEN;
	}
	if (transmitting) {
		return DL_REBOOT_TX;
	}
	// With RDP level 1 the ROM bootloader refuses flash access, and its read-unprotect command mass-erases all of
	// flash, the stock bootloader included: never offer the ROM path then. Level 2 disables the ROM bootloader. A chip
	// without option bytes has no such ROM path to offer
	if (mode == HAL_REBOOT_ROM_DFU && (chip->family != HAL_CHIP_STM32F4 || dl_rdp_level(chip->optcr) != 0)) {
		return DL_REBOOT_RDP;
	}
	return DL_REBOOT_OK;
}

bool dl_keypin_refuses(uint8_t cmd, const uint8_t *req, uint16_t len)
{
	switch (cmd) {
	case DL_CMD_CRASH:
	case DL_CMD_CHIP_REG:
		return true;
	case DL_CMD_RX2:
		return len >= 1 && req[0] == DL_RX2_OP_BRIDGE;
	case DL_CMD_REBOOT:
		return len >= 1 && req[0] == HAL_REBOOT_ROM_DFU;
	case DL_CMD_T3:
		return len >= 1 && req[0] == DL_T3_AUTH;
	case DL_CMD_AUDIO_PROBE:
		// The modem chip's registers and RAM (as CHIP_REG), the board's pins, and the PCM stream, which carries
		// received voice after decryption. STATUS (levels and counters) answers
		return len >= 1 && req[0] != DL_PROBE_OP_STATUS;
	case DL_CMD_SPLIT:
		return len >= 1 && req[0] == DL_SPLIT_OP_VARIANT;	// raw modem register writes at the next key-up
	case DL_CMD_STORAGE:
		// The claim erases the settings ring, where the PIN and the mark of lost settings are (key-pin.md 5.1): on a
		// locked radio only its owner starts one, by OK held on the PIN screen. INFO answers; READ is its handler's
		return len >= 1 && req[0] == DL_STORAGE_OP_CLAIM;
	default:
		return false;
	}
}
