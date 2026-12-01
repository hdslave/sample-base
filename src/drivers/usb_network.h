// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include <string>

// The USB-C network (usb0 at 192.168.155.1 with its DHCP server: SSH, an
// app's web page) belongs to the stock systemd-networkd. On firmware 1.4,
// Developer Mode mounts an overlay on /etc after boot
// (/usr/lib/az0x/user-access/enable.sh), which hides the transient
// /etc/machine-id systemd mounted there: the overlay shows the read-only
// root's empty file. The next time networkd configures usb0 (a gadget
// rebind, the cable plugged in again) its DHCPv6 client finds no machine id
// (ENOMEDIUM), and networkd gives the link up as failed: no address and no
// DHCP server until the next boot.
//
// keep_usb_network() mounts /run/machine-id over /etc/machine-id again when
// /etc's copy holds no id (read only, in memory, gone at the next boot), and
// asks networkd to configure usb0 again when it gave the link up. Call it
// before a gadget rebind. Returns what it did, empty when nothing was needed;
// `error` is set when a step failed.
std::string keep_usb_network(std::string& error);

// True when `text`, a machine-id file's contents, is an id: 32 lower-case
// hex digits and an optional newline.
bool machine_id_text(const std::string& text);
