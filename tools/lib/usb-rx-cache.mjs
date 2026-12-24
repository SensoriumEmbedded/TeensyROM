import assert from 'node:assert/strict';

// The Teensy core drops a USB receive buffer from the data cache when it queues the
// buffer, but not again once the packet has landed. The Cortex-M7 may read a line ahead
// of use in between, and the packet is then read as what the buffer held before it.
// Applied to the build's private copy of the core only.

const indexedBy = (slotSize) => ({
  before: '\tint i = t->callback_param;\n',
  drop: `\tarm_dcache_delete(rx_buffer + i * ${slotSize}, ${slotSize});\n`,
});

const RX_EVENTS = {
  'usb_serial.c': indexedBy('CDC_RX_SIZE_480'),
  'usb_serial2.c': indexedBy('CDC_RX_SIZE_480'),
  'usb_serial3.c': indexedBy('CDC_RX_SIZE_480'),
  'usb_seremu.c': indexedBy('SEREMU_RX_SIZE'),
  'usb_midi.c': indexedBy('MIDI_RX_SIZE_480'),
  'usb_rawhid.c': indexedBy('RAWHID_RX_SIZE'),
  'usb_mtp.c': indexedBy('MTP_RX_SIZE_480'),
  'usb_flightsim.cpp': indexedBy('FLIGHTSIM_RX_SIZE'),
  'usb_audio.cpp': {
    before: 'static void rx_event(transfer_t *t)\n{\n\tif (t) {\n',
    drop: '\t\tarm_dcache_delete(rx_buffer, AUDIO_RX_SIZE);\n',
  },
};

export const USB_RX_CACHE_FILES = Object.keys(RX_EVENTS);

export function patchUsbRxCache(source, file) {
  const { before, drop } = RX_EVENTS[file];
  assert.equal(source.split(before).length, 2,
    `Expected Teensy core text not found, or found more than once, in ${file}: ${before}`);
  return source.replace(before, before + drop);
}
