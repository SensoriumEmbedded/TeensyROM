import assert from 'node:assert/strict';

// Teensyduino 1.61.0's GPIO dispatcher, which calls isrPHI2, ends with a DSB. It waits for every
// memory write already under way, the interrupted code's included, and a write to RAM2 stuck
// behind a flash read has held the interrupt open for over 4 uS: the C64 cycles in between went
// unanswered. The DSB is there so that the write clearing the port's status lands before the
// return. isrPHI2 and the dispatcher read GPIO registers after that write, which can't happen
// until it has landed, so the PHI2 interrupt doesn't need it. A NOP.W is the same size, so no
// other code moves. Applied to the build's private copy of the core only.

const EXIT_DSB = '\tirq_anyport(&GPIO9_DR, isr_table_gpio4);\n\tasm volatile ("dsb":::"memory");\n}\n';
const EXIT_NOP = EXIT_DSB.replace('"dsb"', '"nop.w"');

// The reason above holds only while the status is cleared before the handlers are called.
const CLEAR_FIRST = '\t\tgpio[ISR_INDEX] = status;\n\t\twhile (status) {\n';

export function patchGpioIrqExit(source) {
  for (const text of [EXIT_DSB, CLEAR_FIRST]) {
    assert.equal(source.split(text).length, 2,
      'Expected Teensy core text not found, or found more than once: ' + text);
  }
  return source.replace(EXIT_DSB, EXIT_NOP);
}

export const GPIO_DISPATCHER = 'irq_gpio6789';

// Barriers in `objdump -d --disassemble=irq_gpio6789` output, as [mnemonic, address]. An extension
// host that attaches no pin interrupt doesn't link the dispatcher, which `optional` allows.
export function dispatcherBarriers(disassembly, { optional = false } = {}) {
  const lines = disassembly.split(/\r?\n/);
  const start = lines.findIndex((line) => line.endsWith(` <${GPIO_DISPATCHER}>:`));
  const code = start < 0 ? [] : lines.slice(start + 1).filter((line) => /^\s*[0-9a-f]+:\t/.test(line));
  assert.ok(code.length || optional, `No ${GPIO_DISPATCHER} in the disassembly; cannot check how the PHI2 interrupt ends`);
  return code.flatMap((line) => {
    const barrier = line.match(/^\s*([0-9a-f]+):\t[0-9a-f ]+\t(dsb|dmb)\b/);
    return barrier ? [[barrier[2], parseInt(barrier[1], 16)]] : [];
  });
}
