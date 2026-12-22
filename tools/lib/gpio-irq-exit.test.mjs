import test from 'node:test';
import assert from 'node:assert/strict';
import { patchGpioIrqExit, dispatcherBarriers } from './gpio-irq-exit.mjs';
import { STOCK_INTERRUPT_C as STOCK } from './gpio-irq-exit.fixture.mjs';

// The end of irq_gpio6789 in a 0.9.1 TR+ main image
const DISASSEMBLY = `
Teensy.ino.elf:     file format elf32-littlearm

Disassembly of section .text.itcm:

00000e54 <irq_gpio6789>:
     e54:\tb5f8      \tpush\t{r3, r4, r5, r6, r7, lr}
     eec:\td1f4      \tbne.n\ted8 <irq_gpio6789+0x84>
     ef0:\tf3bf 8f4f \tdsb\tsy
     ef4:\tbdf8      \tpop\t{r3, r4, r5, r6, r7, pc}
`;

test('the closing dsb becomes a nop of the same size, and nothing else changes', () => {
  const patched = patchGpioIrqExit(STOCK);
  assert.doesNotMatch(patched, /"dsb"/);
  assert.equal(patched.replace('"nop.w"', '"dsb"'), STOCK);
  assert.match(patched, /isr_table_gpio4\);\n\tasm volatile \("nop\.w":::"memory"\);\n\}/);
});

test('a core whose text has drifted fails the build instead of shipping unpatched', () => {
  assert.throws(() => patchGpioIrqExit(STOCK.replace('"dsb"', '"dmb"')), /not found/);
  assert.throws(() => patchGpioIrqExit(STOCK + STOCK), /more than once/);
  assert.throws(() => patchGpioIrqExit(patchGpioIrqExit(STOCK)), /not found/);
});

test('a dispatcher that clears the status after its handlers is refused', () => {
  const clear = '\t\tgpio[ISR_INDEX] = status;\n';
  const late = STOCK.replace(clear, '').replace('\t\t}\n\t}\n}\n', '\t\t}\n' + clear + '\t}\n}\n');
  assert.ok(late.includes(clear));
  assert.throws(() => patchGpioIrqExit(late), /not found/);
});

test('a barrier left in the built dispatcher is found, dsb or dmb', () => {
  assert.deepEqual(dispatcherBarriers(DISASSEMBLY), [['dsb', 0xef0]]);
  assert.deepEqual(dispatcherBarriers(DISASSEMBLY.replace(/\n/g, '\r\n')), [['dsb', 0xef0]]);
  assert.deepEqual(dispatcherBarriers(DISASSEMBLY.replace('8f4f \tdsb', '8f5f \tdmb')), [['dmb', 0xef0]]);
  assert.deepEqual(dispatcherBarriers(DISASSEMBLY.replace('f3bf 8f4f \tdsb\tsy', 'f3af 8000 \tnop.w')), []);
});

test('a disassembly without the dispatcher is an error, not a pass', () => {
  assert.throws(() => dispatcherBarriers('Teensy.ino.elf:     file format elf32-littlearm\n'), /No irq_gpio6789/);
  assert.throws(() => dispatcherBarriers(DISASSEMBLY.split('     e54')[0]), /No irq_gpio6789/);
});

test('an extension host may leave the dispatcher out, but not keep a barrier in it', () => {
  assert.deepEqual(dispatcherBarriers('vm.ino.elf:     file format elf32-littlearm\n', { optional: true }), []);
  assert.deepEqual(dispatcherBarriers(DISASSEMBLY, { optional: true }), [['dsb', 0xef0]]);
});
