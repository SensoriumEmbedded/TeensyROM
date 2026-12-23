import assert from 'node:assert/strict';

// Teensyduino 1.61.0 clears a USB receive buffer (RAM2) from the data cache before it hands the
// buffer to the USB controller, and never after the packet has landed. Any read of the buffer in
// between, a speculative one included, puts its old bytes back in the cache, and the CPU then takes
// them for the packet. Seen on hardware: 32 bytes of a serial transfer to the board came out as
// what that buffer had held one round earlier. These patches clear the packet's bytes again in
// rx_event(), before anything looks at them. Applied to the build's private copy of the core only.
//
// Nothing the CPU wrote can be lost: a buffer is written by the CPU only while rx_event() is adding
// a later packet to it, and it isn't the controller's again until it has been read.

const ANCHOR = '\tprintf("rx event, len=%d, i=%d\\n", len, i);\n';

// Each file's buffer size, as its own rx_queue_transfer() spells it.
const RX_BUFFER_SIZE = {
  'usb_serial.c': 'CDC_RX_SIZE_480',
  'usb_serial2.c': 'CDC_RX_SIZE_480',
  'usb_seremu.c': 'SEREMU_RX_SIZE',
  'usb_midi.c': 'MIDI_RX_SIZE_480',
};

export const USB_RX_CACHE_FILES = Object.keys(RX_BUFFER_SIZE);

export function patchUsbRxCache(source, file) {
  const buffer = `rx_buffer + i * ${RX_BUFFER_SIZE[file]}`;
  for (const text of [ANCHOR, `void *buffer = ${buffer};\n`]) {
    assert.equal(source.split(text).length, 2,
      `Expected Teensy core text not found in ${file}, or found more than once: ${text}`);
  }
  return source.replace(ANCHOR, () => `${ANCHOR}\tif (len > 0) arm_dcache_delete(${buffer}, len);\n`);
}
