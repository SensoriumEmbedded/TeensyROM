// SPDX-License-Identifier: MIT
// ServiceSerial accepts only the framed 'd' protocol (docs/ControlComms.md) from the USB
// host port. A console device plugged in there prints text whenever it likes: before the
// de/db tokens, an 'e' in that text reset the EEPROM settings and a 'b' ran the bus
// sampler, which deafens the TR to the live C64 bus while it runs. The TR's own USB port
// and TCP keep the remaining (debug) single-letter commands: they only ever hear a sender
// that opened them on purpose.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';

import { blankComments } from '../../../tools/lib/source-text.mjs';

const FIRMWARE_ROOT = path.resolve(import.meta.dirname, '..');
const GATE = /if \(ThisCmdChannel == &USBHostSerial && \w+ != 0x64\) return;/;

const source = () =>
  blankComments(fs.readFileSync(path.join(FIRMWARE_ROOT, 'SerUSBIO.ino'), 'utf8'));

test("SerUSBIO.ino: the USB host port reaches only the 'd' protocol", () => {
  const start = source().indexOf('void ServiceSerial(');
  assert.notEqual(start, -1, 'ServiceSerial not found');
  const body = source().slice(start);
  const firstSwitch = body.search(/\bswitch\b/);
  assert.notEqual(firstSwitch, -1, 'ServiceSerial has no command switch');
  const head = body.slice(0, firstSwitch);
  assert.match(
    head,
    GATE,
    "ServiceSerial must discard every USB host port byte but 0x64 ('d') before its command switch",
  );
  const claim = head.indexOf('CmdChannel = ThisCmdChannel;');
  assert.notEqual(claim, -1, 'ServiceSerial must claim CmdChannel before its command switch');
  assert.ok(
    head.search(GATE) < claim,
    'the gate must run before CmdChannel is claimed, so dropped host bytes do not steal the reply channel',
  );
});

// The gate passes 0x64 through, and a console device's text can follow it with any
// byte ("loaded" holds 'd' then 'e'), so these two destructive tokens must refuse the
// host port themselves.
for (const [token, action] of [
  ['SetEEPDefaultsToken', 'SetEEPDefaults();'],
  ['BusAnalysisToken', 'BusAnalysis();'],
]) {
  test(`SerUSBIO.ino: ${token} refuses the USB host port before running`, () => {
    const body = source().slice(source().indexOf('void ProcessCommand('));
    const caseStart = body.indexOf(`case ${token}:`);
    assert.notEqual(caseStart, -1, `ProcessCommand has no case for ${token}`);
    const rest = body.slice(caseStart + `case ${token}:`.length);
    const caseBody = rest.slice(0, rest.search(/\bcase\b|\bdefault\b|\n   \}/));
    const refusal = caseBody.search(
      /if \(CmdChannel == &USBHostSerial\)\s*\{\s*SendU16\(FailToken\);\s*return;\s*\}/,
    );
    assert.notEqual(
      refusal,
      -1,
      `${token} must answer FailToken and run nothing when the command arrives on the USB host port`,
    );
    const act = caseBody.indexOf(action);
    assert.notEqual(act, -1, `${token}'s case does not call ${action}`);
    assert.ok(refusal < act, `${token} must refuse the USB host port before calling ${action}`);
  });
}
