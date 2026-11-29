# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
## title: Off Grid
## summary: For use away from the internet and a PC network. Leaves out hotspot mode, the PC network link and its services, the APRS iGate, and Spanish.
## first: yes
##
## A release variant (make VARIANT=offgrid), this fork only: not for an upstream pull request. Variants only turn
## features off; the board's own limits still apply. Each switch below carries the reason the site shows next to it.
## This fork's bench images are built with it. On the DM-32 it frees about 163 KB of flash and 27 KB of RAM.

# MMDVM hotspot mode over the host port, and split duplex with it
CONFIG_HOTSPOT ?= n
# The PC network link (PPP on the HR_C7000 radios, USB network elsewhere) and every service riding it: the IP gateway,
# TCP, the web page and web control, rigctld, APRS-IS, KISS over TCP, mDNS, TFTP, SNMP, control station
CONFIG_NET_PPP ?= n
CONFIG_USB_NETWORK ?= n
# The APRS iGate, which needs the internet
CONFIG_APRS_IGATE ?= n
# Spanish on the radio: English only
CONFIG_LANG_ES ?= n
