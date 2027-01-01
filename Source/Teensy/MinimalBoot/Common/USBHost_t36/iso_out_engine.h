// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Wes Biggs, Kelly Fox
//
// The isochronous OUT engine of iso_out.h, from Wes Biggs's teensyrom-snoop
// (MIT). ehci.cpp includes this at its end, because the engine shares that
// file's periodic table and bandwidth bookkeeping.
//
// Every slot of the periodic table starts with one siTD, ahead of the
// interrupt QHs, that goes out in the slot's frame when it is active.
#pragma once

#include "iso_out.h"
#include "iso_out_frames.h"

#define ISO_SLOTS PERIODIC_LIST_SIZE
#define ISO_DEPTH 4
#define LINK_TYPE_SITD 4u

// In DTCM, not RAM2: add_qh_to_periodic_schedule() writes the link of whatever precedes a QH,
// and the controller has to see that without a cache flush.
static iso_sitd_t iso_sitds[ISO_SLOTS] __attribute__ ((aligned(32)));
// Aligned to its size, so no packet crosses a 4 KB page.
DMAMEM static uint8_t iso_packets[ISO_SLOTS][ISO_OUT_MAX_PACKET] __attribute__ ((aligned(ISO_OUT_MAX_PACKET)));

static struct {
	bool running;
	iso_route_t route;
	iso_out_fill_t fill;
	void *context;
	uint32_t bandwidth;     // of each start-split, in uframe_bandwidth's units
	uint32_t next_slot;
	uint32_t queued_slots;  // bit n: slot n holds a packet of this stream
	iso_out_stats_t stats;
} iso;

class UsbHostInterruptMasked {
public:
	UsbHostInterruptMasked() : was_enabled(NVIC_IS_ENABLED(IRQ_USBHS)) { NVIC_DISABLE_IRQ(IRQ_USBHS); }
	~UsbHostInterruptMasked() { if (was_enabled) NVIC_ENABLE_IRQ(IRQ_USBHS); }
private:
	const bool was_enabled;
};

static uint32_t iso_current_slot()
{
	return (USBHS_FRINDEX >> 3) & (ISO_SLOTS - 1);
}

static FLASHMEM void iso_adjust_bandwidth(int32_t change)
{
	const uint32_t splits = sitd_start_splits(iso.route.length);
	for (uint32_t slot = 0; slot < ISO_SLOTS; slot++) {
		for (uint32_t split = 0; split < splits; split++) {
			uframe_bandwidth[slot * 8 + iso.route.first_microframe + split] += change;
		}
	}
}

static FLASHMEM void iso_link_sitds()
{
	for (uint32_t slot = 0; slot < ISO_SLOTS; slot++) {
		iso_sitd_t *sitd = &iso_sitds[slot];
		sitd->state = 0;
		sitd->back = SITD_NO_LINK;
		sitd->next = periodictable[slot];
		__asm__ volatile("dsb" ::: "memory");
		periodictable[slot] = (uint32_t)sitd | LINK_TYPE_SITD;
	}
}

static FLASHMEM void iso_unlink_sitds()
{
	for (uint32_t slot = 0; slot < ISO_SLOTS; slot++) {
		iso_sitds[slot].state = 0;
		periodictable[slot] = iso_sitds[slot].next;
	}
}

static void iso_count_result(uint32_t slot)
{
	if (!(iso.queued_slots & 1u << slot)) return;
	if (iso_sitds[slot].state & (SITD_ERRORS | SITD_ACTIVE)) iso.stats.errors++;
	else iso.stats.sent++;
}

static void iso_queue_packet(uint32_t slot)
{
	uint8_t *packet = iso_packets[slot];
	iso.fill(iso.context, packet, iso.route.length);
	arm_dcache_flush(packet, iso.route.length);

	iso_sitd_t *sitd = &iso_sitds[slot];
	sitd_set_route(sitd, &iso.route, (uint32_t)packet);
	__asm__ volatile("dsb" ::: "memory");
	sitd->state = sitd_active_state(iso.route.length);
	iso.queued_slots |= 1u << slot;
}

static void iso_out_refill()
{
	if (!iso.running) return;
	const iso_plan_t plan = iso_plan(iso_current_slot(), &iso.next_slot, ISO_SLOTS, ISO_DEPTH);
	iso.stats.missed += plan.missed;
	for (uint32_t n = 0; n < plan.fill; n++) {
		iso_count_result(iso.next_slot);
		iso_queue_packet(iso.next_slot);
		iso.next_slot = (iso.next_slot + 1) & (ISO_SLOTS - 1);
	}
}

FLASHMEM bool iso_out_start(Device_t *device, uint32_t endpoint, uint32_t length, iso_out_fill_t fill, void *context)
{
	const bool full_speed = device->speed == 0;
	if (iso.running || !full_speed || length == 0 || length > ISO_OUT_MAX_PACKET) return false;

	const uint32_t payload = length < SITD_BYTES_PER_START_SPLIT ? length : SITD_BYTES_PER_START_SPLIT;
	const uint32_t bandwidth = (100 + 32 + ((payload * 76459) >> 16)) >> 5;  // as an interrupt OUT pipe's stime
	uint32_t first_microframe = 0;
	if (!iso_find_microframe(uframe_bandwidth, ISO_SLOTS, sitd_start_splits(length), bandwidth, &first_microframe)) return false;

	UsbHostInterruptMasked masked;
	iso.route = { device->address, (uint8_t)endpoint, device->hub_address, device->hub_port, length, first_microframe };
	iso.fill = fill;
	iso.context = context;
	iso.bandwidth = bandwidth;
	iso.queued_slots = 0;
	iso.stats = {};
	iso_adjust_bandwidth(bandwidth);
	iso_link_sitds();
	iso.next_slot = (iso_current_slot() + 2) & (ISO_SLOTS - 1);
	iso.running = true;
	iso_out_refill();
	return true;
}

FLASHMEM void iso_out_stop(void)
{
	UsbHostInterruptMasked masked;
	if (!iso.running) return;
	iso.running = false;
	iso_unlink_sitds();
	iso_adjust_bandwidth(-(int32_t)iso.bandwidth);
}

FLASHMEM iso_out_stats_t iso_out_stats(void)
{
	UsbHostInterruptMasked masked;
	return iso.stats;
}
