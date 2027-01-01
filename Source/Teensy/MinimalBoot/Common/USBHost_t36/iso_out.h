// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Wes Biggs, Kelly Fox
//
// Isochronous OUT to one full-speed device, such as a USB audio dongle: one
// packet every 1 ms frame, for a driver built on USBHost_t36. Compiled in only
// with USBHOST_ISO_OUT defined (build-firmware.mjs --host-usbhost-iso).
//
// From Wes Biggs's teensyrom-snoop (MIT).
#pragma once

#include <stdint.h>
#include "USBHost_t36.h"

#define ISO_OUT_MAX_PACKET 256

// Fills one packet. Called from the USB host interrupt, so it belongs in RAM1
// and must return well inside a frame.
typedef void (*iso_out_fill_t)(void *context, uint8_t *packet, uint32_t length);

typedef struct {
	uint32_t sent;    // packets the controller sent without flagging an error
	uint32_t errors;  // packets it flagged, or never sent
	uint32_t missed;  // frames with nothing queued, modulo the 32-frame schedule for each stall
} iso_out_stats_t;

// Sends `length` bytes to OUT endpoint `endpoint` of `device` in every frame.
// False when a stream already runs, the device is not full speed, or the
// schedule has no room.
bool iso_out_start(Device_t *device, uint32_t endpoint, uint32_t length, iso_out_fill_t fill, void *context);

// The device's driver calls this from disconnect().
void iso_out_stop(void);

// Counts since the last start.
iso_out_stats_t iso_out_stats(void);
