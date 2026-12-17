import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';

import { blankComments } from '../../../tools/lib/source-text.mjs';

const FIRMWARE_ROOT = path.resolve(import.meta.dirname, '..');

function functionBody(source, name) {
  const at = source.search(new RegExp(String.raw`^[\w*][^\n(]*\b${name}\s*\([^)]*\)\s*$`, 'm'));
  assert.notEqual(at, -1, `${name} is not defined where this test looks for it`);
  const open = source.indexOf('{', at);
  let depth = 0;
  for (let i = open; i < source.length; i++) {
    if (source[i] === '{') depth++;
    else if (source[i] === '}' && --depth === 0) return source.slice(open, i + 1);
  }
  assert.fail(`${name}'s body is unbalanced`);
}

test('a menu change drops the old selection along with the old item count', () => {
  // The status-function dispatch calls UpdateItemTypeReg after the work, so a selection
  // made in a 300-item SD listing would index MenuSource past the end of TeensyROMMenu.
  const source = blankComments(fs.readFileSync(path.join(FIRMWARE_ROOT, 'Teensy.ino'), 'utf8'));
  assert.match(functionBody(source, 'SetMenu'), /\bSelItemFullIdx\s*=\s*0\s*;/);
});

test('GEOS 128, listed on every machine, starts only once the menu has reported a C128', () => {
  // Its boot ROM cannot run on a C64, where the menu still lists it
  const source = blankComments(fs.readFileSync(path.join(FIRMWARE_ROOT, 'GeosLauncher.ino'), 'utf8'));
  assert.match(functionBody(source, 'LaunchGeos'),
    /^\{[^{}]*?\bif\s*\(\s*Launcher->Machine\s*==\s*GeosC128\s*&&\s*!\s*HostIsC128\s*\(\s*\)\s*\)\s*\{[^}]*\breturn\s+false\s*;/);
});

test('GEOS starts under the handler the launch pointed its boot ROM at, not the item\'s own GeoRAM', () => {
  // A GEOS 128 boot ROM pointed at the page beside the REU finds no block device under GeoRAM
  const launcher = blankComments(fs.readFileSync(path.join(FIRMWARE_ROOT, 'GeosLauncher.ino'), 'utf8'));
  assert.match(functionBody(launcher, 'GeosStart'),
    /\bGeosIOHandler\s*\(\s*\)\s*==\s*IOH_GeoRAM\s*\?\s*GEOS_REGS_BESIDE_GEORAM\s*:\s*GEOS_REGS_BESIDE_REU\b/);
  const handlers = blankComments(fs.readFileSync(path.join(FIRMWARE_ROOT, 'IOHandlers.ino'), 'utf8'));
  const select = functionBody(handlers, 'IOHandlerSelectInit');
  const geos = select.search(/\bItemType\s*==\s*rtGEOS\s*\)\s*IOHandlerInit\s*\(\s*GeosIOHandler\s*\(\s*\)\s*\)/);
  assert.notEqual(geos, -1, 'a GEOS item does not take its handler from GeosIOHandler');
  assert.ok(geos < select.indexOf('IOHndlrAssoc'), 'the item\'s own handler is chosen before GeosIOHandler is asked');
});

test('GEOS gets the REU with the TR\'s registers from either REU setting, and GeoRAM from any other', () => {
  const launcher = blankComments(fs.readFileSync(path.join(FIRMWARE_ROOT, 'GeosLauncher.ino'), 'utf8'));
  const body = functionBody(launcher, 'GeosIOHandler').replace(/^\s*#.*$/gm, '');
  // the body without its #ifdef lines is also valid JavaScript
  const choose = new Function('IO1', 'rwRegNextIOHndlr', 'IOH_REU', 'IOH_REU_TRPage', 'IOH_GeoRAM', body);
  const handlerFor = (setting) => choose([setting], 0, 'REU', 'REU_TRPage', 'GeoRAM');
  assert.equal(handlerFor('REU'), 'REU_TRPage');
  assert.equal(handlerFor('REU_TRPage'), 'REU_TRPage');
  for (const other of ['None', 'GeoRAM', 'USBMouse']) assert.equal(handlerFor(other), 'GeoRAM');
});
