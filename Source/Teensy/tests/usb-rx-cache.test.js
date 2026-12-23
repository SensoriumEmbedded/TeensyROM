// SPDX-License-Identifier: MIT
// The core's USB receive code against a CPU cache that kept a buffer's old bytes while a packet landed.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';
import { patchUsbRxCache, USB_RX_CACHE_FILES } from '../../../tools/lib/usb-rx-cache.mjs';
import { STOCK_USB_RX } from '../../../tools/lib/usb-rx-cache.fixture.mjs';

const HARNESS_SOURCE = path.join(import.meta.dirname, 'usb_rx_cache_harness.c');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('cc') && !inCi && 'cc is not on PATH';

function run(code, file) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'usb-rx-cache-'));
  try {
    const source = path.join(dir, 'rx.c');
    const exe = path.join(dir, 'harness.exe');
    fs.writeFileSync(source, code);
    const built = spawnSync('cc', ['-std=gnu11', '-O1', `-DRX_CODE="${source.replaceAll('\\', '/')}"`,
      `-DBUFFER_SIZE=${file === 'usb_seremu.c' ? 32 : 512}`, `-DJOINS=${file.startsWith('usb_serial') ? 1 : 0}`,
      HARNESS_SOURCE, '-o', exe], { encoding: 'utf8' });
    assert.equal(built.status, 0, built.stderr ?? String(built.error));
    const ran = spawnSync(exe, [], { encoding: 'utf8' });
    assert.equal(ran.status, 0, ran.stderr);
    return Object.fromEntries([...ran.stdout.matchAll(/(\w+) (-?\d+)/g)].map(([, name, n]) => [name, Number(n)]));
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
}

for (const file of USB_RX_CACHE_FILES) {
  test(`${file}: a packet is read as it landed, whatever the cache held for its buffer`, { skip }, () => {
    const wrong = run(patchUsbRxCache(STOCK_USB_RX[file], file), file);
    assert.equal(wrong.whole, 0);
    assert.equal(wrong.short ?? 0, 0);
  });

  test(`${file}: the stock core hands the CPU the buffer's old bytes`, { skip }, () => {
    // Without the patch the harness has to fail, or the test above shows nothing.
    assert.ok(run(STOCK_USB_RX[file], file).whole !== 0);
  });
}
