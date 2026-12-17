# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
## title: NXDN Type-C test
## summary: For testing only: follows calls on an NXDN Type-C (NEXEDGE) trunked system. Receive only, checked against recordings, not yet proven on the air.
## test: yes
##
## A release variant (make VARIANT=nxdntrunk), this fork only. Unlike the others it turns a feature on: the standard
## images leave Type-C trunking out until it is proven on a live system.

# NXDN Type-C trunked receive (docs/spec/nxdn-type-c-codeplug.md): parks on the control channel and follows group calls.
# On only where the radio has NXDN
CONFIG_NXDN_TRUNK_C ?= $(CONFIG_NXDN)
