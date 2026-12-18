/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 The RadioFoundry Authors */
/* AnyTone AT-D578UV, Artery builds, with the 384 KB of SRAM the part gives when its option byte EOPB0 reads 010
 * (bits 2:0; the AT32F435/437 reference manual, 1024 KB of flash and above: 384 KB SRAM, 256 KB zero-wait flash).
 * Built with D578UVA_SRAM_384=y (board.mk). The vendor bootloader starts no application whose initial stack pointer
 * lies above 128 KB, so the image's vector table keeps one inside it and the reset handler checks EOPB0 before it
 * moves the stack to the top (platform/at32f43x/startup.c, AT32_SRAM_384). Otherwise as memory.ld */
MEMORY
{
	FLASH  (rx)  : ORIGIN = __app_start, LENGTH = 0x08100000 - __app_start
	RAM    (xrw) : ORIGIN = 0x20000000, LENGTH = 384K - 272
	KEPT   (rw)  : ORIGIN = 0x20000000 + 384K - 272, LENGTH = 272
}

INCLUDE common.ld
