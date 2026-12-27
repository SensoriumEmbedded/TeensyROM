// SPDX-License-Identifier: MIT
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

import { commandExists } from '../lib/toolchain.mjs';
import { header } from './trconfigure.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const COMMITTED = path.join(root, 'Source/Teensy/GEOS/TRConfigure.h');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const missing = !commandExists('acme');

test('the committed CONFIGURE code matches its source', { skip: missing && !inCi && 'acme is not on PATH' }, () => {
  assert.equal(missing, false, 'CI installs ACME, so this test must not skip there');
  assert.equal(header(), fs.readFileSync(COMMITTED, 'utf8').replaceAll('\r\n', '\n'), 'rerun node tools/geos/trconfigure.mjs');
});
