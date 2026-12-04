// SPDX-License-Identifier: MIT
// Arduino compiles the vendored USBHost_t36 only through wrapper files, one per library
// .cpp: the main sketch's, and the set the build stages into a standalone host's src/. A
// library file with no wrapper in either set leaves its symbols undefined in that link.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';

const teensy = path.resolve(import.meta.dirname, '../../Source/Teensy');
const library = path.join(teensy, 'MinimalBoot/Common/USBHost_t36');
const cpps = (dir) => fs.readdirSync(dir).filter((name) => name.endsWith('.cpp')).sort();

test('each USBHost_t36 wrapper set compiles every library file, and only those', () => {
  const files = cpps(library);
  assert.ok(files.length >= 20, `only ${files.length} library files found`);
  for (const [dir, prefix] of [['src/USBHost_t36', '../../MinimalBoot/Common/USBHost_t36/'],
                               ['MinimalBoot/StandaloneHost/src/USBHost_t36', '../../Common/USBHost_t36/']]) {
    assert.deepEqual(cpps(path.join(teensy, dir)), files, dir);
    for (const name of files) {
      const text = fs.readFileSync(path.join(teensy, dir, name), 'utf8');
      assert.ok(text.includes(`#include "${prefix}${name}"`), `${dir}/${name} includes ${prefix}${name}`);
    }
  }
});
