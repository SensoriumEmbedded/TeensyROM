import test from 'node:test';
import assert from 'node:assert/strict';
import {
  patchUsbDescForKeyboard, patchUsbKeyboardC, patchUsbDescC, USB_KEYBOARD_TYPE,
} from './usb-keyboard.mjs';
import { STOCK_USB_KEYBOARD_C, STOCK_USB_DESC_C, STOCK_USB_DESC_H } from './usb-keyboard.fixture.mjs';

test('usb_desc.h gains the keyboard type, ahead of USB_MIDI4_SERIAL, on its own product ID', () => {
  const patched = patchUsbDescForKeyboard(STOCK_USB_DESC_H);
  const block = patched.slice(patched.indexOf(`#elif defined(${USB_KEYBOARD_TYPE})`),
    patched.indexOf('#elif defined(USB_MIDI4_SERIAL)'));
  assert.match(block, /PRODUCT_ID\s+0x048E/);
  assert.match(block, /KEYBOARD_INTERFACE\s+3/);
  assert.match(block, /KEYBOARD_ENDPOINT\s+5/);
  assert.match(block, /NUM_INTERFACE\s+4/);
  assert.ok(patched.startsWith(STOCK_USB_DESC_H.slice(0, STOCK_USB_DESC_H.indexOf('#elif defined(USB_MIDI4_SERIAL)'))),
    'Serial + MIDI is left as it was');
});

test('usb_desc.h is refused when already patched, when the anchor moved, or when 048E is taken', () => {
  assert.throws(() => patchUsbDescForKeyboard(patchUsbDescForKeyboard(STOCK_USB_DESC_H)), /already defines/);
  assert.throws(() => patchUsbDescForKeyboard(STOCK_USB_DESC_H.replace('USB_MIDI4_SERIAL', 'USB_MIDI4')), /not found/);
  assert.throws(() => patchUsbDescForKeyboard(STOCK_USB_DESC_H.replace(/PRODUCT_ID\s+0x0489/, 'PRODUCT_ID\t\t0x048E')),
    /already uses product ID/);
});

test('usb_keyboard.c keeps four report slots and sends from flash', () => {
  const patched = patchUsbKeyboardC(STOCK_USB_KEYBOARD_C);
  assert.match(patched, /\n#define TX_NUM     4\n/);
  assert.match(patched, /\nFLASHMEM int usb_keyboard_send\(void\)\n\{\n/);
});

test('the keyboard report descriptor stays in flash', () => {
  assert.match(patchUsbDescC(STOCK_USB_DESC_C), /\nstatic const uint8_t keyboard_report_desc\[\] PROGMEM = \{\n/);
});

test('CRLF sources patch the same as LF ones', () => {
  const crlf = (s) => s.replace(/\n/g, '\r\n');
  assert.equal(patchUsbKeyboardC(crlf(STOCK_USB_KEYBOARD_C)), patchUsbKeyboardC(STOCK_USB_KEYBOARD_C));
  assert.equal(patchUsbDescC(crlf(STOCK_USB_DESC_C)), patchUsbDescC(STOCK_USB_DESC_C));
});

test('a core whose text has drifted fails the build instead of shipping unpatched', () => {
  assert.throws(() => patchUsbKeyboardC(STOCK_USB_KEYBOARD_C.replace('TX_NUM     12', 'TX_NUM     16')), /not found/);
  assert.throws(() => patchUsbKeyboardC(STOCK_USB_KEYBOARD_C.replace('int usb_keyboard_send(void)', 'int usb_keyboard_send()')),
    /not found/);
  assert.throws(() => patchUsbDescC(STOCK_USB_DESC_C.replace('static uint8_t', 'static const uint8_t')), /not found/);
});
