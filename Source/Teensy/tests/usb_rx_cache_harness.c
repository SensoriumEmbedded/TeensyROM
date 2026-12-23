// The core's rx_queue_transfer() and rx_event(), stock or patched (RX_CODE), over a RAM2 the CPU
// sees only through its cache: a packet lands in ram[], the CPU's reads and writes go to rx_buffer[],
// and only arm_dcache_delete() brings a line of ram[] into it. That is a buffer every line of which
// was read between the clear in rx_queue_transfer() and the packet landing.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CDC_RX_SIZE_480 512
#define MIDI_RX_SIZE_480 512
#define SEREMU_RX_SIZE 32
#define CDC_RX_ENDPOINT 0
#define CDC2_RX_ENDPOINT 0
#define MIDI_RX_ENDPOINT 0
#define SEREMU_RX_ENDPOINT 0
#define IRQ_USB1 0
#define NVIC_DISABLE_IRQ(n)
#define NVIC_ENABLE_IRQ(n)
#define RX_NUM 8
#define printf(...) // the core's debug prints

typedef struct { uint32_t status; int callback_param; } transfer_t;
static transfer_t rx_transfer[RX_NUM];
static uint8_t rx_buffer[RX_NUM * BUFFER_SIZE], ram[RX_NUM * BUFFER_SIZE];
static uint16_t rx_count[RX_NUM], rx_index[RX_NUM], rx_packet_size = BUFFER_SIZE;
static uint8_t rx_head, rx_tail, rx_list[RX_NUM + 1];
static uint32_t rx_available;
static int queue[64], queued;

static void usb_prepare_transfer(transfer_t *t, void *data, uint32_t len, int param) { t->callback_param = param; }
static void usb_receive(int endpoint, transfer_t *t) { queue[queued++] = t->callback_param; }

static void arm_dcache_delete(void *addr, uint32_t size)
{
	uint32_t from = (uint32_t)((uint8_t *)addr - rx_buffer) & ~31u, to = (uint32_t)((uint8_t *)addr - rx_buffer) + size;
	for (; from < to; from += 32) memcpy(rx_buffer + from, ram + from, 32);
}

static void rx_event(transfer_t *t);
#include RX_CODE
#undef printf

// The next queued buffer gets a packet of len bytes, each `value`.
static void packet(int len, uint8_t value)
{
	int i = queue[0];
	memmove(queue, queue + 1, sizeof(queue) - sizeof(queue[0]));
	queued--;
	memset(ram + i * BUFFER_SIZE, value, len);
	rx_transfer[i].status = (uint32_t)(BUFFER_SIZE - len) << 16;
	rx_event(&rx_transfer[i]);
}

// Reads the oldest buffer to its end and hands it back; how many of its bytes are not as expected.
static int take(int first_len, uint8_t first, int len, uint8_t then)
{
	if (rx_tail == rx_head) return -1;
	if (++rx_tail > RX_NUM) rx_tail = 0;
	int i = rx_list[rx_tail], wrong = 0;
	for (int n = 0; n < len; n++) wrong += rx_buffer[i * BUFFER_SIZE + n] != (n < first_len ? first : then);
	rx_queue_transfer(i);
	return wrong;
}

int main(void)
{
	int wrong = 0;
	for (int i = 0; i < RX_NUM; i++) rx_queue_transfer(i);
	for (int n = 1; n <= 3 * RX_NUM; n++) { // whole packets, each read before the next lands
		packet(BUFFER_SIZE, n);
		wrong += take(BUFFER_SIZE, n, BUFFER_SIZE, 0);
	}
	printf("whole %d\n", wrong);
#if BUFFER_SIZE > 32
	wrong = 0;
	for (int n = 1; n <= 3 * RX_NUM; n++) { // short ones, a second landing before the first is read
		packet(40, n);
		packet(100, 0x80 + n);
		if (JOINS) wrong += take(40, n, 140, 0x80 + n);
		else { wrong += take(40, n, 40, 0); wrong += take(100, 0x80 + n, 100, 0); }
	}
	printf("short %d\n", wrong);
#endif
	return 0;
}
