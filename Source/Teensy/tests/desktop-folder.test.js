// SPDX-License-Identifier: MIT
// The TR menu's Desktop Environments folder, and the launch paths saved before it existed.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { blankComments } from '../../../tools/lib/source-text.mjs';
import { commandExists } from '../../../tools/lib/toolchain.mjs';

const FIRMWARE_ROOT = path.resolve(import.meta.dirname, '..');
const HARNESS_SOURCE = path.join(FIRMWARE_ROOT, 'tests/desktop_folder_harness.c');
const PATHS_SAVED_BY_0_9_1 = [
  ['/Utilities', 'GEOS 64'],
  ['/Utilities', 'GEOS 128                   +C128'],
];

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('cc') && !inCi && 'cc is not on PATH';

const menuSource = blankComments(fs.readFileSync(path.join(FIRMWARE_ROOT, 'MainMenuItems.h'), 'utf8'));

function menuNames(table) {
  const body = menuSource.match(new RegExp(String.raw`StructMenuItem ${table}\[\]\s*=\s*\{([\s\S]*?)\n\};`))[1];
  return [...body.matchAll(/\(char\*\)"((?:[^"\\]|\\.)*)"/g)].map(([, text]) => text);
}

let harnessPath;
function harness() {
  if (harnessPath) return harnessPath;
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'desktop-folder-'));
  harnessPath = path.join(dir, 'desktop_folder_harness');
  const built = spawnSync('cc', ['-std=c99', '-Wall', '-Wextra', '-Werror', '-o', harnessPath, HARNESS_SOURCE], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return harnessPath;
}

function folderSearched(folder, item) {
  const ran = spawnSync(harness(), [folder, item], { encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.trimEnd();
}

test('a GEOS path saved by 0.9.1 is looked up where the item is now', { skip }, () => {
  for (const [folder, item] of PATHS_SAVED_BY_0_9_1) {
    assert.equal(folderSearched(folder, item), '/Desktop Environments');
    assert.ok(menuNames('TeensyROMMenu').includes('/Desktop Environments'));
    assert.ok(menuNames('dirDesktops').includes(item), `${item} is not in the Desktop Environments folder`);
  }
});

test('other launch paths are looked up where they say', { skip }, () => {
  assert.equal(folderSearched('/Utilities', 'Hex Mon'), '/Utilities');
  assert.equal(folderSearched('/Games', 'GEOS 64'), '/Games');
  assert.equal(folderSearched('/Desktop Environments', 'GEOS 64'), '/Desktop Environments');
});

test('a remote launch moves a saved GEOS path before it looks the folder up, and only in the TR menu', () => {
  const source = blankComments(fs.readFileSync(path.join(FIRMWARE_ROOT, 'RemoteControl.ino'), 'utf8'));
  assert.match(source,
    /if\s*\(MenuSourceID == rmtTeensy\)\s*\{\s*if\s*\(MovedToDesktopFolder\(LaunchDir, ptrFilename\)\)\s*strcpy\(LaunchDir, DesktopFolder\);[^}]*FindTRMenuItem\(TRMenu, TRNumItems, LaunchDir\)/);
});

// MainMenu.asm launches from these two by number.
test('the folders the C64 menu opens by number keep their numbers', () => {
  const folders = menuNames('TeensyROMMenu');
  assert.equal(folders[7], '/Utilities');
  assert.equal(folders[9], '/TeensyROM Specific');
});
