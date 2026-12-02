#!/usr/bin/env python3
# Host client for the hekate/Nyx USB bench control gadget (see docs/bench-control.md).
#
# Copyright (c) 2026 JumpLink
#
# This program is free software; you can redistribute it and/or modify it
# under the terms and conditions of the GNU General Public License,
# version 2, as published by the Free Software Foundation.

import argparse
import sys

import usb.core
import usb.util

VID = 0x11EC
PID = 0xA7E3
EP_OUT = 0x01
EP_IN = 0x81
READ_SIZE = 4096


def find_device(timeout_ms):
    dev = usb.core.find(idVendor=VID, idProduct=PID)
    if dev is None:
        sys.exit("benchctl: no bench control device (%04x:%04x) found" % (VID, PID))
    # The host's kernel already selected configuration 1 at enumeration.
    # A second SET_CONFIGURATION resets the gadget's endpoints and drops the
    # pending bulk read, so only send it when nothing is configured.
    try:
        configured = dev.get_active_configuration() is not None
    except usb.core.USBError:
        configured = False
    if not configured:
        dev.set_configuration()
    return dev


def transact(dev, line, timeout_ms):
    dev.write(EP_OUT, (line + "\n").encode("ascii"), timeout_ms)
    data = bytes(dev.read(EP_IN, READ_SIZE, timeout_ms)).decode("ascii", "replace")
    return data.splitlines()


def main():
    ap = argparse.ArgumentParser(description="Control hekate/Nyx over USB bench control.")
    ap.add_argument("--timeout", type=int, default=5000, help="USB timeout in ms (default 5000)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("ping")
    sub.add_parser("list")
    boot = sub.add_parser("boot")
    boot.add_argument("id")
    sub.add_parser("ums")
    sub.add_parser("info")
    sub.add_parser("rcm")
    sub.add_parser("poweroff")
    args = ap.parse_args()

    line = {
        "ping": "PING",
        "list": "LIST",
        "boot": "BOOT " + getattr(args, "id", ""),
        "ums": "UMS SD",
        "info": "INFO",
        "rcm": "REBOOT RCM",
        "poweroff": "POWEROFF",
    }[args.cmd]

    dev = find_device(args.timeout)
    try:
        lines = transact(dev, line, args.timeout)
    except usb.core.USBError as e:
        sys.exit("benchctl: USB error: %s" % e)

    for l in lines:
        print(l)
    if not lines or not (lines[-1] == "OK" or lines[-1].startswith("OK ")):
        sys.exit(1)


if __name__ == "__main__":
    main()
