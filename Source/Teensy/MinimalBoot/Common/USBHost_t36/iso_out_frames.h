// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Wes Biggs, Kelly Fox
//
// The arithmetic of isochronous OUT, apart from the controller so that it runs
// in a host test: siTD contents (EHCI 1.0, section 3.4), which microframe
// to start in and which frames to queue. From Wes Biggs's teensyrom-snoop (MIT).
#pragma once

#include <stdint.h>

#define SITD_BYTES_PER_START_SPLIT 188  // EHCI 1.0, 4.12.3.1
#define SITD_LAST_START_MICROFRAME 5
#define SITD_NO_LINK 1u

// A hub's transaction translator loses a packet of two start-splits that begins in microframe 0
// (seen with a Terminus FE1.1s).
#define ISO_FIRST_MICROFRAME 1
#define MICROFRAME_BANDWIDTH_LIMIT 187  // 80%, as allocate_interrupt_pipe_bandwidth() allows

#define SITD_INTERRUPT_ON_COMPLETE 0x80000000u
#define SITD_ACTIVE 0x80u
#define SITD_ERRORS 0x7Cu  // ERR, data buffer, babble, transaction error, missed microframe

typedef struct {
	volatile uint32_t next;
	volatile uint32_t address;
	volatile uint32_t masks;
	volatile uint32_t state;
	volatile uint32_t buffer;
	volatile uint32_t buffer_end;
	volatile uint32_t back;
	uint32_t unused;
} iso_sitd_t;

typedef struct {
	uint8_t device, endpoint, hub, hub_port;
	uint32_t length;
	uint32_t first_microframe;
} iso_route_t;

static inline uint32_t sitd_start_splits(uint32_t length)
{
	return (length + SITD_BYTES_PER_START_SPLIT - 1) / SITD_BYTES_PER_START_SPLIT;
}

// Sets everything but the link and `state`, whose Active bit has to be written last.
static inline void sitd_set_route(iso_sitd_t *sitd, const iso_route_t *route, uint32_t buffer)
{
	const uint32_t splits = sitd_start_splits(route->length);
	const uint32_t position = splits > 1 ? 1u << 3 : 0;  // "begin" of several, or "all" in one

	sitd->address = (uint32_t)(route->hub_port & 0x7F) << 24 | (uint32_t)(route->hub & 0x7F) << 16
		| (uint32_t)(route->endpoint & 0x0F) << 8 | (route->device & 0x7F);
	sitd->masks = ((1u << splits) - 1) << route->first_microframe;
	sitd->buffer = buffer;
	sitd->buffer_end = ((buffer & 0xFFFFF000u) + 0x1000u) | position | splits;
	sitd->back = SITD_NO_LINK;
}

static inline uint32_t sitd_active_state(uint32_t length)
{
	return SITD_INTERRUPT_ON_COMPLETE | length << 16 | SITD_ACTIVE;
}

// `used` holds eight microframes for each slot.
static FLASHMEM uint32_t iso_busiest_microframe(const uint8_t *used, uint32_t slots, uint32_t first, uint32_t splits)
{
	uint32_t busiest = 0;
	for (uint32_t slot = 0; slot < slots; slot++) {
		for (uint32_t split = 0; split < splits; split++) {
			const uint32_t bandwidth = used[slot * 8 + first + split];
			if (bandwidth > busiest) busiest = bandwidth;
		}
	}
	return busiest;
}

static FLASHMEM bool iso_find_microframe(const uint8_t *used, uint32_t slots, uint32_t splits, uint32_t bandwidth, uint32_t *first)
{
	uint32_t best = UINT32_MAX;
	for (uint32_t m = ISO_FIRST_MICROFRAME; m + splits - 1 <= SITD_LAST_START_MICROFRAME; m++) {
		const uint32_t total = iso_busiest_microframe(used, slots, m, splits) + bandwidth;
		if (total >= best) continue;
		best = total;
		*first = m;
	}
	return best <= MICROFRAME_BANDWIDTH_LIMIT;
}

typedef struct {
	uint32_t fill;    // slots to fill, from *next on
	uint32_t missed;  // frames that went out with nothing queued
} iso_plan_t;

// Keeps slots current+2 to current+depth queued: the controller may already
// have fetched current+1. `slots` is a power of two.
static inline iso_plan_t iso_plan(uint32_t current, uint32_t *next, uint32_t slots, uint32_t depth)
{
	const uint32_t mask = slots - 1;
	const uint32_t earliest = (current + 2) & mask;
	const uint32_t ahead = (*next - current) & mask;

	if (ahead >= 2 && ahead <= depth + 1) return { depth + 1 - ahead, 0 };

	const uint32_t missed = (earliest - *next) & mask;
	*next = earliest;
	return { depth - 1, missed };
}
