// SPDX-License-Identifier: MIT
// What the GDOS64 menu item asks of the settings and the SD card before it starts.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { blankComments } from '../../../tools/lib/source-text.mjs';
import { commandExists } from '../../../tools/lib/toolchain.mjs';

const FIRMWARE_ROOT = path.resolve(import.meta.dirname, '..');
const STARTER_TOOL = path.resolve(FIRMWARE_ROOT, '../../tools/gdos64/make-starter.mjs');
const MIB = 1024 * 1024;
// a full row of 40 and the return after it leave a blank one
const WIDEST_ROW = 39;

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('cc') && !inCi && 'cc is not on PATH';
const skipLaunch = !commandExists('c++') && !inCi && 'c++ is not on PATH';

const read = (...parts) => blankComments(fs.readFileSync(path.join(FIRMWARE_ROOT, ...parts), 'utf8'));
const settings = read('GEOS', 'GdosSettings.h');
const launcher = read('GeosLauncher.ino');
const defined = (name) => settings.match(new RegExp(String.raw`#define ${name}\s+"([^"]*)"`))[1];

let harnessPath;
function check(reuChosen, reuBytes, reuFile) {
  if (!harnessPath) {
    harnessPath = path.join(fs.mkdtempSync(path.join(os.tmpdir(), 'gdos-settings-')), 'harness');
    const built = spawnSync('cc', ['-std=c99', '-Wall', '-Wextra', '-Werror', '-o', harnessPath,
      path.join(FIRMWARE_ROOT, 'tests/gdos_settings_harness.c')], { encoding: 'utf8' });
    assert.equal(built.status, 0, built.stderr);
  }
  const ran = spawnSync(harnessPath, [String(Number(reuChosen)), String(reuBytes), reuFile], { encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  const [problem, risk] = ran.stdout.trimEnd().split(', ');
  return { problem, atRisk: risk === 'at risk' };
}
const problem = (...setup) => check(...setup).problem;
const atRisk = (...setup) => check(...setup).atRisk;

test('GDOS64 starts from a 16 MB REU kept in its own folder, whatever case the folder is in', { skip }, () => {
  for (const file of ['SD://GDOS64/gdos64.reu', 'SD:/GDOS64/gdos64.reu', 'SD:/gdos64/GDOS64.REU', 'SD:/GDOS64/backup/mine.reu']) {
    assert.equal(problem(true, 16 * MIB, file), 'ready', file);
  }
});

test('GDOS64 does not start with settings it cannot run from', { skip }, () => {
  assert.equal(problem(false, 16 * MIB, 'SD:/GDOS64/gdos64.reu'), 'no REU');
  const autoSize = 0;
  for (const bytes of [autoSize, MIB / 2, 8 * MIB]) {
    assert.equal(problem(true, bytes, 'SD:/GDOS64/gdos64.reu'), 'REU too small', `${bytes} bytes`);
  }
});

test('GDOS64 does not start on an REU file of something else, which it would write over', { skip }, () => {
  for (const file of ['', 'SD:/reu.reu', 'SD:/GEOS64/gdos64.reu', 'SD:/GDOS64', 'SD:/GDOS64x/a.reu', 'USB:/GDOS64/gdos64.reu']) {
    assert.equal(problem(true, 16 * MIB, file), 'other REU file', file);
  }
});

test('GEOS and Wheels do not start on the REU file GDOS64 is in, which they would write over', { skip }, () => {
  const gdos = 'SD://GDOS64/gdos64.reu';
  for (const size of [MIB, 16 * MIB]) assert.equal(atRisk(true, size, gdos), true, `${size} bytes`);
  const autoSize = 0;
  for (const size of [autoSize, MIB / 2]) assert.equal(atRisk(true, size, gdos), false, `${size} bytes`);
  assert.equal(atRisk(false, 16 * MIB, gdos), false);
  assert.equal(atRisk(true, 16 * MIB, 'SD:/reu.reu'), false);
  const launch = launcher.slice(launcher.indexOf('bool LaunchGeos('));
  const asked = launch.search(/if \(GdosReuFileInTheWay\(Launcher\)\) return false;/);
  assert.ok(asked !== -1 && asked < launch.indexOf('GeosSetUpImage('), 'not asked before the boot disk is copied');
});

let launchHarness;
function launchGdos({ card = true, prg = 3000, reu = 16 * MIB, readable = prg } = {}) {
  if (!launchHarness) {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'gdos-launch-'));
    const from = launcher.indexOf('FLASHMEM static bool GdosSettingsReady(');
    const to = launcher.indexOf('static_assert(GDOS_LARGEST_RAM_REU');
    assert.ok(from !== -1 && to > from, 'the GDOS64 launch is not where the harness takes it from');
    const code = path.join(dir, 'gdos.inc');
    fs.writeFileSync(code, launcher.slice(from, to));
    const exe = path.join(dir, 'harness.exe');
    const built = spawnSync('c++', ['-std=gnu++17', '-Wall', '-Werror', `-DGDOS_CODE="${code.replaceAll('\\', '/')}"`, '-o', exe,
      path.join(FIRMWARE_ROOT, 'tests/gdos_launch_harness.cpp')], { encoding: 'utf8' });
    assert.equal(built.status, 0, built.stderr);
    launchHarness = exe;
  }
  const ran = spawnSync(launchHarness, [Number(card), prg, reu, readable].map(String), { encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.trimEnd();
}

test('GDOS64 starts when its files are whole, a larger REU file included', { skip: skipLaunch }, () => {
  assert.equal(launchGdos(), 'started 3000 bytes');
  assert.equal(launchGdos({ reu: 16 * MIB + 1 }), 'started 3000 bytes');
});

test('GDOS64 says which of the card and its files is missing or cut short, and does not start', { skip: skipLaunch }, () => {
  for (const [setup, message] of [
    [{ card: false }, /^GDOS64 starts from the SD card/],
    [{ prg: 0 }, /^Copy gdos64\.prg and gdos64\.reu/],
    [{ reu: 0 }, /^The REU file is missing or is not 16MB:\s+SD:\/GDOS64\/gdos64\.reu/],
    [{ reu: 16 * MIB - 1 }, /^The REU file is missing or is not 16MB/],
    [{ prg: 2 }, /^gdos64\.prg could not be loaded/],
    [{ prg: 0x8001 }, /^gdos64\.prg could not be loaded/],
    [{ readable: 2999 }, /^gdos64\.prg could not be loaded/],
  ]) {
    const said = launchGdos(setup);
    assert.match(said, message, JSON.stringify(setup));
    assert.match(said, /not started$/, JSON.stringify(setup));
  }
});

test('the files GDOS64 is started from are the ones the starter tool makes', () => {
  const tool = fs.readFileSync(STARTER_TOOL, 'utf8');
  for (const name of [defined('GDOS_START_FILE'), 'gdos64.reu']) assert.ok(tool.includes(`'${name}':`), name);
});

test('GDOS64\'s messages fit the C64\'s screen', () => {
  const body = launcher.slice(launcher.indexOf('bool GdosSettingsReady('), launcher.indexOf('bool LaunchGeos('));
  const messages = [...body.matchAll(/SendMsgPrintfln\(PSTR\("([^"]*)"/g)].map(([, text]) => text);
  assert.equal(messages.length, body.split('SendMsgPrintfln(').length - 1);
  for (const line of messages.flatMap((message) => message.split('\\r\\n'))) {
    assert.ok(line.length <= WIDEST_ROW, `${line.length} columns: ${line}`);
  }
});

test('only an image with the SD card REU lists GDOS64', () => {
  const folder = read('MainMenuItems.h').match(/dirDesktops\[\]\s*=\s*\{([\s\S]*?)\n\};/)[1];
  assert.match(folder, /#ifdef Fab04_REU\s+rtGEOS\s*,\s*IOH_REU_TRPage\s*,\s*\(char\*\)"GDOS64"[^\n]*Gdos64Launcher[^\n]*\n#endif/);
});
