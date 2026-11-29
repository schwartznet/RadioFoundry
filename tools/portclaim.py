#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
"""portclaim: who has which radio's serial port, and reserving one for a while (docs/dev/port-claims.md).

    portclaim.py list [--json]                                        every port that is open in a tool or reserved
    portclaim.py claim PORT --owner X [--minutes N] [--note TEXT]     reserve PORT for X (default 60 minutes)
    portclaim.py release PORT [--owner X]                             end the reservation

Every tool here that opens a radio's serial port takes a claim first (tools/rfoundry/rfoundry/portclaim.py, where the
rules are). Exit status 0, 75 when the port is somebody else's (--force overrides), 2 on a usage error.
"""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "rfoundry"))
from rfoundry import portclaim  # noqa: E402

if __name__ == "__main__":
    sys.exit(portclaim.main())
