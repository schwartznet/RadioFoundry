# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
# DM-32UV feature defaults (config/features.mk lists them all). 880 KB of code space before the codec slot, so RAM is
# the limit: 211,456 B below the codec's RAM window (boards/dm32/memory.ld, docs/spec/hardware-dm32.md 17.1), the
# RTOS heap's 33 KB among them (freertos_board.h). Every feature the radio has hardware and glue for is on, and the
# image (P25, P25 trunking and NXDN among them) keeps about 920 B of it free: a feature that needs more RAM cuts some first, or shrinks the heap if
# tasks.heap_min_free shows room (tests/hil/test_task_stacks.py). The codec's encoder and decoder share one state block
# (platform/hrc7000/vocoder.c), which P25 borrows while it runs
# The host link runs on the programming cable's UART0; USB, PPP and TCP_CONNS follow the platform
# (platform/hrc7000/config.mk)
# The 240x320 panel at full resolution in 16 colors (display_dm32.c, board.mk). The 16x32 font is the large class's
# channel name; text is anti-aliased, and lists and labels are one size up (9x18)
CONFIG_FONT_XL ?= y
CONFIG_FONT_AA ?= y
# FONT_BIG needs FONT_AA: off with it
CONFIG_FONT_BIG ?= $(CONFIG_FONT_AA)
# The bezel hides the panel's edges, in panel pixels: text 6 px from the left or right edge was still clipped on the
# radio, so 10 px left and right (the 8 px measured on the right leaves no more 8 px columns), 5 px top and bottom
CONFIG_DISPLAY_INSET_LEFT ?= 10
CONFIG_DISPLAY_INSET_RIGHT ?= 10
CONFIG_DISPLAY_INSET_TOP ?= 5
CONFIG_DISPLAY_INSET_BOTTOM ?= 5
# The frame buffer holds only the safe area inside those insets, 4 bits a pixel with each row rounded up to whole bytes:
# 220 x 310, 34,100 B at the defaults instead of the whole panel's 38,400. Nothing is drawn in the insets; the panel's
# own memory keeps their background. It is worked out here rather than written in board.mk because board.mk is read
# before this file, so a fixed number there fitted only the default insets: larger ones wasted RAM and smaller ones
# failed display_dm32.c's build-time check. tools/boards.py reads the number from MCU_DEFS, so it must be a literal
DM32_FB_BYTES := $(shell echo $$(( (240 - $(CONFIG_DISPLAY_INSET_LEFT) - $(CONFIG_DISPLAY_INSET_RIGHT) + 1) / 2 * \
	(320 - $(CONFIG_DISPLAY_INSET_TOP) - $(CONFIG_DISPLAY_INSET_BOTTOM)) )))
MCU_DEFS += -DGFX_FB_BYTES=$(DM32_FB_BYTES)u
# USRP voice over UDP: received audio alone is 352 B every 20 ms (about 17.6 KB/s before PPP, IP and UDP headers),
# more than the programming cable's 115200 baud PPP link carries (about 11.5 KB/s each way)
CONFIG_NET_USRP ?= n
# VOX reads the microphone level through hal_power_t.mic_level, which this board doesn't have yet
CONFIG_VOX ?= n
# Fork: link time optimization on the DM-32 (upstream builds the HR_C7000 radios without it; LTO=0 builds the plain
# way). About 48 KB less flash and 12 KB less RAM with the fork's features; three radios ran it on air for 12 hours
# (2026-12-06/07: 12 rekeys, no reset or fault). The DM-32 only: the platform's other radios are untried with it
LTO ?= 1
# Fork: no Spanish on the DM-32 in any preset (the user's rule for the fork; Off Grid already leaves it out). With
# the fork's features every other switch on, the Full preset was 4.9 KB over the flash with it (about 28 KB)
CONFIG_LANG_ES ?= n
# Fork: no SNMP agent on the DM-32 (Off Grid already leaves it out with the PC network link). With zones over the
# air, key expiry, the secure net and Get status in (feat/otar a259275bd), the Full preset was 1,412 B over the
# 880 KB; this frees 9,288 B. Measured against hotspot split (18.9 KB), satellite TLE (34 KB) and mDNS (7.3 KB)
CONFIG_SNMP ?= n
# Fork: no mDNS responder on the DM-32. With net policy in (feat/otar b637b0fd2) the Full preset kept only 1,940 B
# of the 880 KB; this frees 7,316 B (and 336 B of RAM). Its only job here is the rfoundry-<id>.local name over the
# programming cable's PPP link, which already hands the PC the radio's address; HTTP, TFTP, the debug link and the
# hotspot over UDP stay. Measured against GPS sky view (6.8 KB), open-firmware CPS (7.3 KB) and TFTP (9.1 KB)
CONFIG_MDNS ?= n
BOARD_DEFAULT_OFF += MDNS	# Off by default on this radio for flash room beside the key features. The PC reaches the radio by its address over the cable link instead of the rfoundry-<id>.local name.
# The platform's three TCP connections; a fourth costs about 1.4 KB of main RAM. ci's maximal configuration has
# every switch but USB and USB_NETWORK (platform/hrc7000/config.mk), and NAND_STORAGE (below), and keeps about
# 520 B free
# Left out of tools/ci.sh's maximal configuration, which no longer fits the 880 KB with the key features in: OTAR
# (docs/spec/otar.md; about 73 KB there, with its text in every language) and two of the languages, French and
# Italian (about 22 KB and 25 KB). The maximal build then keeps 22,812 B free, with Chinese, the only radio that
# builds it per push, and every other key feature in. OTAR stays on in the default image, which is built and
# stack-checked per push too, and another radio's maximal build on this platform has all three
MAXIMAL_SKIP := OTAR LANG_FR LANG_IT
# MAXIMAL_SKIP only keeps ci.sh from turning a switch on, and OTAR is on by default here: MAXIMAL_VARS turns it off
MAXIMAL_VARS := CONFIG_OTAR=n
BOARD_UNSUPPORTED += NAND_STORAGE	# the data flash is SPI NOR, GD25Q128 class (docs/spec/hardware-dm32.md 10)
# What the hardware can do but this radio's driver or glue doesn't yet (docs/build-config.md, "Unsupported, not
# written, unconfirmed"): off by default, and off in ci's maximal configuration too
BOARD_NOT_WRITTEN += VOX	# no hal_power_t.mic_level hook yet
BOARD_NOT_WRITTEN += AUDIO_PROBE	# no board.audio_tap yet
BOARD_NOT_WRITTEN += NET_USRP	# USRP's 8 kHz PCM both ways needs more than the host link's 115200 baud
BOARD_UNSUPPORTED += BT	# no Bluetooth module (none fitted on the radios checked)
BOARD_UNSUPPORTED += BT_AUDIO	# no Bluetooth module (none fitted on the radios checked)
BOARD_UNSUPPORTED += BT_HOSTLINK	# no Bluetooth module (none fitted on the radios checked)
BOARD_UNSUPPORTED += BT01	# no Bluetooth module (none fitted on the radios checked)
BOARD_UNSUPPORTED += BT01_RF	# no Bluetooth module (none fitted on the radios checked)
BOARD_UNSUPPORTED += SPEAKER_SELECT	# no speaker besides the one in the radio
# Bench knobs, both on the classic RF section: DM32_DMR_AF_RX_GAIN (radio_dm32.c: the modem's AF receive gain, RF_MODE
# bits 23:16, 0-255) and DM32_DMR_AF_LEVEL (the FD6818's AF level into the modem in DMR, 0x48 bits 3:0, 0-15; the
# driver's FD6818_DMR_AF_LEVEL). A value out of range stops the build
ifneq ($(DM32_DMR_AF_RX_GAIN),)
MCU_DEFS += -DDM32_DMR_AF_RX_GAIN=$(DM32_DMR_AF_RX_GAIN)
endif
ifneq ($(DM32_DMR_AF_LEVEL),)
MCU_DEFS += -DFD6818_DMR_AF_LEVEL=$(DM32_DMR_AF_LEVEL)
endif
# the RF driver reports a synthesizer without lock (fd6818_lock_lost): the lock watch, with RX_EXT
BOARD_SYNTH_LOCK := y
