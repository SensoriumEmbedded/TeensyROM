// rx_event() from Teensyduino 1.61.0's cores/teensy4, cut down to the text tools/lib/usb-rx-cache.mjs
// has to find and the first read of the packet.
export const STOCK_SERIAL_RX_EVENT = `static void rx_event(transfer_t *t)
{
	int len = rx_packet_size - ((t->status >> 16) & 0x7FFF);
	int i = t->callback_param;
	printf("rx event, len=%d, i=%d\\n", len, i);
	if (len > 0) {
				memcpy(rx_buffer + ii * CDC_RX_SIZE_480 + count,
					rx_buffer + i * CDC_RX_SIZE_480, len);
`;
export const STOCK_AUDIO_RX_EVENT = `static void rx_event(transfer_t *t)
{
	if (t) {
		int len = AUDIO_RX_SIZE - ((rx_transfer.status >> 16) & 0x7FFF);
		usb_audio_receive_callback(len);
	}
`;
