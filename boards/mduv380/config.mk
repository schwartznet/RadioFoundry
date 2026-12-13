# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
# MD-UV380 feature defaults (config/features.mk lists them all). 720 KB for code and read-only data: flash sectors 3-9;
# the codec sectors 10 and 11 are never linked into (boards/mduv380/memory.ld, docs/spec/codec-placement.md).
# 160x128 display, every row visible. The fault trace, the large font and LTO follow the platform
# (platform/stm32f4/config.mk)
# Safe area: the TYT housing's edge crowds the top row and the two left columns; unconfirmed on this radio
# (hardware-mduv380.md 4)
CONFIG_DISPLAY_INSET ?= 0
CONFIG_DISPLAY_INSET_TOP ?= 1
CONFIG_DISPLAY_INSET_LEFT ?= 2
# Fork: no Spanish on the MD-UV380 (the user's English-only rule for the fork, as on the DM-32). The board still had it
# on by oversight; with Spanish the default image overflowed flash by 3,668 B and did not link. Off frees about 34 KB,
# restoring headroom and making the key features' flash arithmetic above comfortable again (measured 2026-12-03).
CONFIG_LANG_ES ?= n
# APRS receive takes the HR_C6000's FM receive audio from the I2S stream (docs/spec/aprs.md 5.3). The iGate (RF to
# APRS-IS through tools/aprs_gate.py, 1.9 KB) is off by default
CONFIG_APRS_IGATE ?= n
# The key features (config/features.mk: KEY_CHECK, KEY_FILL, GROUP_KEY_FILL, OTAR, ZEROIZE, KEY_PIN) beside everything
# else don't fit this radio: with all of them the default image was 67,352 B of flash and 5,220 B of RAM past the regions
# (boards/mduv380/memory.ld; measured 2026-11-28, docs/feature-matrix.md has each switch's cost). Two switches are off
# by default for it, the smallest set that fits and keeps key fill:
#  - OTAR (docs/spec/otar.md), about 55 KB of flash and 3.7 KB of RAM: the largest key feature and the first to go.
#  - split-duplex hotspot (docs/spec/split-duplex.md), about 19 KB of flash and 4.4 KB of RAM. With OTAR off the image
#    was still 11,992 B of flash and 1,492 B of RAM over. Group key fill and the key PIN off would give the flash back, but
#    the RAM only comes back with key fill itself (1.6 KB): this switch frees both and keeps every other key
#    feature. The simplex hotspot stays, as on the radios whose split glue isn't written.
# With both off the default image leaves 7,332 B of flash and 2,884 B of RAM. Either builds in a custom image that
# turns enough else off (OTAR beside the Off Grid variant: make VARIANT=offgrid CONFIG_OTAR=y)
CONFIG_OTAR ?= n
BOARD_DEFAULT_OFF += OTAR	# Off by default on this radio: its 720 KB of program memory has no room for it beside the other features. Key fill, group key fill, the key PIN and the emergency wipe stay on.
CONFIG_HOTSPOT_SPLIT ?= n
BOARD_DEFAULT_OFF += HOTSPOT_SPLIT	# Off by default on this radio to leave memory for key fill, the key PIN and the emergency wipe: its 128 KB of RAM holds one or the other. The simplex hotspot stays on.
# The maximal build leaves satellite tracking out (about 28 KB): see MAXIMAL_SKIP below
MAXIMAL_VARS := LTO=1 CONFIG_SATELLITE_TLE=n
# Left out of tools/ci.sh's maximal configuration: PPP stands in for the USB network adapter on UART-only radios
# (docs/spec/ppp.md), and this one has the adapter; the APRS iGate is off by default (above); French, off by
# default; Chinese stays out too (its glyph table does not fit beside the rest). OTAR and split-duplex hotspot are
# off by default for room (above) and the maximal build has no room for them either: with both left out it was
# still 25 KB over, so Italian (about 26 KB) and satellite tracking (MAXIMAL_VARS) stay out as well, and it keeps
# 27,280 B free. Other radios' maximal builds on this platform and the other have all four between them; the other key
# features stay in this one
MAXIMAL_SKIP := NET_PPP APRS_IGATE LANG_FR LANG_IT LANG_DEFAULT_IT LANG_ZH LANG_DEFAULT_ZH OTAR HOTSPOT_SPLIT

# What the radio's hardware can't do, one switch per line with the reason (tools/boards.py checks there is one;
# docs/build-config.md, "Unsupported, not written, unconfirmed"): ci's maximal configuration leaves these off
BOARD_UNSUPPORTED += FONT_XL	# the 160x128 panel is too small for the large font (it is for 240 px and wider)
BOARD_UNSUPPORTED += FONT_BIG	# the 9x18 font is drawn only on panels 220 px and wider; this one is 160x128
CONFIG_AM_RX ?= n
BOARD_UNSUPPORTED += AM_RX	# no air band receiver: the AT1846S is FM only (docs/spec/airband-and-broadcast.md)
CONFIG_BCAST_FM ?= n
BOARD_UNSUPPORTED += BCAST_FM	# no broadcast receiver (docs/spec/airband-and-broadcast.md)
BOARD_UNSUPPORTED += NAND_STORAGE	# the data flash is a 16 MB SPI NOR (docs/spec/hardware-mduv380.md, the overview)
BOARD_UNSUPPORTED += VIBRATE	# no vibration motor (docs/user/23-radios.md, What the MD-UV380 lacks)
BOARD_UNSUPPORTED += BT	# no Bluetooth module
BOARD_UNSUPPORTED += BT_AUDIO	# no Bluetooth module
BOARD_UNSUPPORTED += BT_HOSTLINK	# no Bluetooth module
BOARD_UNSUPPORTED += BT01	# no Bluetooth module
BOARD_UNSUPPORTED += BT01_RF	# no Bluetooth module
BOARD_UNSUPPORTED += SPEAKER_SELECT	# no speaker besides the one in the radio
BOARD_UNSUPPORTED += FAULT_TRACE	# needs a host UART: the host port is USB, and the one UART is the G models' GPS line

# Chinese (CONFIG_LANG_ZH): a 160x128 panel is the 160 px class, whose layout moves its words up to the 8x16 font while
# a wide language is in use (core/ui/ui_screens.c, docs/spec/ui.md 2.5), so a 16 px CJK glyph fits; Home then has no
# zone line and a list shows 5 rows instead of 7. Off by default like on every radio. Its glyph table (about 27 KB,
# docs/feature-matrix.md) is far smaller than the old GB2312 one: the `chinese` CI extra builds it beside the default build
