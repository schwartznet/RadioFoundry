# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
# The fork's feature switches: defaults, dependency checks and build values. config/features.mk includes this at its
# end, so upstream's features.mk keeps one line for the fork. The defaults are recursive (?=), so they may name
# upstream switches defined earlier; a board's config.mk, a variant or the command line still wins. Tools that read
# features.mk as text (site/rfoundrysite/repo.py, tools/bringup.py) read this file after it.

# key check values: six hex digits per stored key, so two radios can see they hold the same key (Settings > Privacy >
# Key check and Stored keys; docs/spec/key-check.md). Lists privacy key slots and traffic keys, where the build has them
CONFIG_KEY_CHECK ?= y
# key fill between radios over DMR data: X25519, a six-digit code the users compare, the key sent encrypted and
# authenticated (Tools > Keys: Receive a key, Send a key; docs/spec/key-fill.md). Needs DMR and KEY_CHECK
CONFIG_KEY_FILL ?= $(if $(filter y,$(CONFIG_DMR)),$(CONFIG_KEY_CHECK),n)
# group key fill: one radio broadcasts a stored AES-256 key to every radio listening on the same AES channel; each
# receiver shows the sender and check value and saves it under a key ID of its user's choice (Tools > Keys >
# Receive group key, Send a key > Send to group; docs/spec/group-key-fill.md). Needs KEY_FILL and DMR_AES
CONFIG_GROUP_KEY_FILL ?= $(if $(and $(filter y,$(CONFIG_KEY_FILL)),$(filter y,$(CONFIG_DMR_AES))),y,n)
# OTAR keysets: a managed AES system's active, next and previous keys, the changeover by clock or by hand, the
# previous key erased after the overlap; phase 2: the radio's X25519 key pair, a net's roster, joining in person by
# key fill (Tools > Keys > Rekey, Net; docs/spec/otar.md). Needs DMR_AES and KEY_FILL
CONFIG_OTAR ?= $(if $(and $(filter y,$(CONFIG_DMR_AES)),$(filter y,$(CONFIG_KEY_FILL))),y,n)
# OTAR key expiry: a net control gives a member a limit (Net > Members > a member > Key expiry: off, 2 h to 7 days);
# a member out of touch with its net longer than that erases the net's keys, and the net control holds it for
# approval before it sends it a key again (docs/spec/otar.md 46). Needs OTAR
CONFIG_OTAR_EXPIRY ?= $(CONFIG_OTAR)
# Auto DMR ID: Tools > Auto DMR ID sets this radio's DMR ID from its chip unique ID, BASE + a hash of the UID % SPAN
# (docs/spec/auto-dmr-id.md; tools/dmrid_from_uid.py computes the same). Off by default; needs DMR
# local build: on for our fleet (upstream-style default off on feat/auto-dmr-id). On the MD-9600 too: it was off there
# for 776 B (7e48b9dc5) until satellite tracking left that radio's default build (boards/md9600/config.mk)
CONFIG_AUTO_DMR_ID ?= y
# emergency wipe: a 4-digit wipe code and # on Home or while locked erases the keys (and by default the codeplug) from
# the flash and RAM, then restarts (Settings > Privacy; docs/spec/zeroize.md). Needs UI_SETTINGS (the code is set there)
CONFIG_ZEROIZE ?= $(CONFIG_UI_SETTINGS)
# key PIN: an optional 4-8 digit PIN typed before Settings > Privacy or Tools > Keys opens (docs/spec/key-pin.md).
# On with the settings menu wherever DMR privacy (the key store, and key fill with it) is. Needs UI_SETTINGS and
# DMR_PRIVACY (the PIN is set in Settings > Privacy)
CONFIG_KEY_PIN ?= $(if $(and $(filter y,$(CONFIG_UI_SETTINGS)),$(filter y,$(CONFIG_DMR)),$(filter y,$(CONFIG_DMR_PRIVACY))),y,n)
# radio silence: a setting (Settings > Privacy, or a side key) under which the radio transmits only what its user
# starts: no automatic replies, registrations, beacons, probes, repeating or host traffic (docs/spec/radio-silence.md)
CONFIG_RADIO_SILENCE ?= y
# per-channel DMR voice privacy: a channel picks its own scheme and key (Kenwood 15-bit scrambler, kind 6; Motorola /
# Anytone Basic Privacy, kind 7) instead of only the radio-wide Settings > Privacy, matching commercial radios and the
# fengcps editor so codeplugs interoperate (docs/spec/channel-modes.md, dmr-voice.md 5). The keys live in a type-6
# system's traffic-key list. Needs DMR_PRIVACY (the schemes) and DMR (the records). On wherever both are on. It was
# off on the MD-UV380 for flash (about 1 KB); the English-only build (CONFIG_LANG_ES=n, commit 894f5397b) freed ~34 KB,
# so it now fits there too with ~29 KB to spare.
CONFIG_DMR_CHAN_PRIVACY ?= $(if $(and $(filter y,$(CONFIG_DMR)),$(filter y,$(CONFIG_DMR_PRIVACY))),y,n)
# the radio-wide basic privacy key (Settings > Privacy > Key type, Key): a fallback scrambler for every DMR channel
# without a key of its own. Off where channels name their own key (DMR_CHAN_PRIVACY): every encrypted channel names
# its key, so a hidden radio-wide one would only scramble channels meant to be clear. The rows are gone and a key
# left in slot 1 by an older build is ignored (kept, listed in Stored keys, erased by a zeroize)
CONFIG_RADIO_BP ?= $(if $(and $(filter y,$(CONFIG_DMR_PRIVACY)),$(filter-out y,$(CONFIG_DMR_CHAN_PRIVACY))),y,n)
# TX past bands: Settings > Advanced > TX past bands lets the radio transmit on 16-65, 174-400 and 480-1000 MHz (never
# the broadcast or air band), FM only, at the lowest power levels, refused when the synthesizer doesn't lock; and
# RX past bands reaches 1 GHz (docs/spec/tx-ext.md). Off until the user turns it on. Only the DM-32 (its FD6818 tunes
# 16 MHz and up, hardware-dm32.md 8.3). Needs UI_SETTINGS
CONFIG_TX_EXT ?= $(if $(filter dm32,$(BOARD)),$(CONFIG_UI_SETTINGS),n)

# lone worker: Settings > Talk > Lone worker (Off, 5-60 min). No key pressed for that long: "Are you OK?" for 30 s,
# then the emergency the emergency key sends (docs/spec/lone-worker.md). Needs UI_SETTINGS and DMR (the alarm)
CONFIG_LONE_WORKER ?= $(if $(and $(filter y,$(CONFIG_UI_SETTINGS)),$(filter y,$(CONFIG_DMR))),y,n)
# survival mode: Settings > Power > Survival mode (Off, On, Auto at the low battery warning): the screen dim and soon
# dark, the GPS off unless the net needs it, scan and dual watch stopped (docs/spec/survival-mode.md). Needs UI_SETTINGS
CONFIG_SURVIVAL ?= $(CONFIG_UI_SETTINGS)

FORK_FEATURES := KEY_CHECK KEY_FILL GROUP_KEY_FILL OTAR OTAR_EXPIRY ZEROIZE KEY_PIN AUTO_DMR_ID RADIO_SILENCE DMR_CHAN_PRIVACY RADIO_BP TX_EXT LONE_WORKER SURVIVAL
FEATURES += KEY_CHECK KEY_FILL GROUP_KEY_FILL OTAR OTAR_EXPIRY ZEROIZE KEY_PIN AUTO_DMR_ID RADIO_SILENCE DMR_CHAN_PRIVACY RADIO_BP TX_EXT LONE_WORKER SURVIVAL

# Dependencies
$(if $(and $(call feature_on,KEY_FILL),$(if $(call feature_on,DMR),,x)),$(error CONFIG_KEY_FILL=y needs CONFIG_DMR=y))
$(if $(and $(call feature_on,ZEROIZE),$(if $(call feature_on,UI_SETTINGS),,x)),$(error CONFIG_ZEROIZE=y needs CONFIG_UI_SETTINGS=y))
$(if $(and $(call feature_on,KEY_PIN),$(if $(and $(call feature_on,UI_SETTINGS),$(call feature_on,DMR_PRIVACY)),,x)),$(error CONFIG_KEY_PIN=y needs CONFIG_UI_SETTINGS=y and CONFIG_DMR_PRIVACY=y))
$(if $(and $(call feature_on,LONE_WORKER),$(if $(and $(call feature_on,UI_SETTINGS),$(call feature_on,DMR)),,x)),$(error CONFIG_LONE_WORKER=y needs CONFIG_UI_SETTINGS=y and CONFIG_DMR=y))
$(if $(and $(call feature_on,SURVIVAL),$(if $(call feature_on,UI_SETTINGS),,x)),$(error CONFIG_SURVIVAL=y needs CONFIG_UI_SETTINGS=y))
$(if $(and $(call feature_on,AUTO_DMR_ID),$(if $(call feature_on,DMR),,x)),$(error CONFIG_AUTO_DMR_ID=y needs CONFIG_DMR=y))
$(if $(and $(call feature_on,KEY_FILL),$(if $(call feature_on,KEY_CHECK),,x)),$(error CONFIG_KEY_FILL=y needs CONFIG_KEY_CHECK=y))
$(if $(and $(call feature_on,GROUP_KEY_FILL),$(if $(and $(call feature_on,KEY_FILL),$(call feature_on,DMR_AES)),,x)),$(error CONFIG_GROUP_KEY_FILL=y needs CONFIG_KEY_FILL=y and CONFIG_DMR_AES=y))
$(if $(and $(call feature_on,OTAR),$(if $(and $(call feature_on,DMR_AES),$(call feature_on,KEY_FILL)),,x)),$(error CONFIG_OTAR=y needs CONFIG_DMR_AES=y and CONFIG_KEY_FILL=y))
$(if $(and $(call feature_on,OTAR_EXPIRY),$(if $(call feature_on,OTAR),,x)),$(error CONFIG_OTAR_EXPIRY=y needs CONFIG_OTAR=y))
$(if $(and $(call feature_on,DMR_CHAN_PRIVACY),$(if $(and $(call feature_on,DMR),$(call feature_on,DMR_PRIVACY)),,x)),$(error CONFIG_DMR_CHAN_PRIVACY=y needs CONFIG_DMR=y and CONFIG_DMR_PRIVACY=y))
$(if $(and $(call feature_on,TX_EXT),$(if $(call feature_on,UI_SETTINGS),,x)),$(error CONFIG_TX_EXT=y needs CONFIG_UI_SETTINGS=y))

# Derived: key fill runs over the shared packet data code (features.mk's CONFIG_DMR_DATA_CORE)
ifneq ($(call feature_on,KEY_FILL),)
CONFIG_DMR_DATA_CORE := y
FEATURE_DEFS := $(patsubst -DCONFIG_DMR_DATA_CORE=0,-DCONFIG_DMR_DATA_CORE=1,$(FEATURE_DEFS))
endif
FEATURE_DEFS += $(foreach f,$(FORK_FEATURES),-DCONFIG_$(f)=$(if $(call feature_on,$(f)),1,0))

## Numeric build values
# Auto DMR ID's range (docs/spec/auto-dmr-id.md): IDs BASE to BASE + SPAN - 1
CONFIG_AUTO_DMR_ID_BASE ?= 4670000
CONFIG_AUTO_DMR_ID_SPAN ?= 10000
# The traffic keys an AES channel holds (docs/spec/dmr-voice.md 5.1): its TX key and up to this many less one more
# of its system's, so calls on any of them play, chosen by the PI header's key ID. 34 bytes of RAM each, 1 to 16
CONFIG_DMR_AES_KEYS ?= 4
FORK_VALUES := AUTO_DMR_ID_BASE AUTO_DMR_ID_SPAN DMR_AES_KEYS
VALUES += $(FORK_VALUES)
FEATURE_DEFS += $(foreach v,$(FORK_VALUES),-DCONFIG_$(v)=$(strip $(CONFIG_$(v))))

# The AT-D578UV's Artery build sizes its UI task stack to upstream's deepest chain (boards/d578uva/board.mk, 524
# words). OTAR's net service is deeper there (ui_svc_net_tick > engine_tick > on_member > pair_keys > key_of, 1,840
# bytes): 548 words with make stack-check's overhead and margin, 16 bytes to spare, from the RTOS heap's spare
ifeq ($(BOARD)$(CONFIG_OTAR),d578uvay)
MCU_DEFS += -UUI_TASK_STACK_WORDS -DUI_TASK_STACK_WORDS=548
endif
