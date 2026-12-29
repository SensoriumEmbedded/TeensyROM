import test from 'node:test';
import assert from 'node:assert/strict';
import { patchUsbRxCache, USB_RX_CACHE_FILES } from './usb-rx-cache.mjs';
import { STOCK_AUDIO_RX_EVENT, STOCK_SERIAL_RX_EVENT } from './usb-rx-cache.fixture.mjs';

test('a received serial packet is dropped from the cache before anything reads it', () => {
  const patched = patchUsbRxCache(STOCK_SERIAL_RX_EVENT, 'usb_serial.c');
  const drop = patched.indexOf('arm_dcache_delete(rx_buffer + i * CDC_RX_SIZE_480, CDC_RX_SIZE_480);');
  assert.ok(drop > patched.indexOf('int i = t->callback_param;'));
  assert.ok(drop < patched.indexOf('memcpy('));
});

test('audio drops its one buffer only for a completed transfer, before the callback reads it', () => {
  const patched = patchUsbRxCache(STOCK_AUDIO_RX_EVENT, 'usb_audio.cpp');
  assert.match(patched, /if \(t\) \{\n\t\tarm_dcache_delete\(rx_buffer, AUDIO_RX_SIZE\);\n[\s\S]*usb_audio_receive_callback/);
});

test('a core whose text has drifted fails the build instead of shipping unpatched', () => {
  for (const file of USB_RX_CACHE_FILES) {
    assert.throws(() => patchUsbRxCache('void rx_event(void) {}\n', file), /not found/, file);
  }
});
