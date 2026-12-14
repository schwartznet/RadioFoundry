# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
## title: No P25
## summary: Leaves out P25. On a radio short of memory the room goes to other features: on the GD32 AT-D578UV, the BT01 mic's own link (its screen, menus and last call heard).
##
## A release variant (make VARIANT=nop25), this fork only. Variants only turn features off; the board's own limits
## still apply, and a board may give the room to a feature it otherwise leaves out (boards/d578uv/config.mk: BT01_RF).

# P25 conventional voice and everything built on it (trunking, Phase 2, P25 encryption)
CONFIG_P25 ?= n
