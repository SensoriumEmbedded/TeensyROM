import test from 'node:test';
import assert from 'node:assert/strict';
import { patchUsbRxCache, USB_RX_CACHE_FILES } from './usb-rx-cache.mjs';
import { STOCK_USB_RX } from './usb-rx-cache.fixture.mjs';

test('the second clear comes in rx_event(), before the buffer is read or counted', () => {
  for (const file of USB_RX_CACHE_FILES) {
    const patched = patchUsbRxCache(STOCK_USB_RX[file], file);
    const event = patched.slice(patched.indexOf('static void rx_event('));
    const clear = event.indexOf('if (len > 0) arm_dcache_delete(rx_buffer + i * ');
    assert.ok(clear > 0, file);
    for (const use of ['memcpy(', 'rx_head = head;', 'rx_buffer[']) {
      const at = event.indexOf(use);
      assert.ok(at < 0 || clear < at, `${file}: ${use}`);
    }
  }
});

test('a core whose text has drifted fails the build instead of shipping unpatched', () => {
  for (const file of USB_RX_CACHE_FILES) {
    const stock = STOCK_USB_RX[file];
    assert.throws(() => patchUsbRxCache(stock.replace('rx event, len=', 'rx event len='), file), /not found/);
    assert.throws(() => patchUsbRxCache(stock.replace('void *buffer = rx_buffer', 'void *buffer = rx_buffers'), file), /not found/);
    assert.throws(() => patchUsbRxCache(stock + stock, file), /more than once/);
  }
});
