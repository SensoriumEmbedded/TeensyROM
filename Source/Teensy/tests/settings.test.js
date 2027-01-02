// SPDX-License-Identifier: MIT
// The settings catalog: where each setting is stored, what it may hold, and the published list of keys.
// UPDATE_SETTINGS_CATALOG=1 rewrites the list in docs/Architecture/Settings-Catalog.md.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';

import { commandExists } from '../../../tools/lib/toolchain.mjs';
import { readSource, readText } from '../../../tools/lib/source-text.mjs';

const FIRMWARE_ROOT = path.resolve(import.meta.dirname, '..');
const COMMON = path.join(FIRMWARE_ROOT, 'MinimalBoot/Common');
const HARNESS_SOURCE = path.join(import.meta.dirname, 'settings_harness.cpp');
const DOC = path.resolve(FIRMWARE_ROOT, '../../docs/Architecture/Settings-Catalog.md');

const NOT_CI = ['', '0', 'false'];
const inCi = !NOT_CI.includes(process.env.CI ?? '');
const skip = !commandExists('c++') && !inCi && 'c++ is not on PATH';

const RELEASE_USB_TYPE = '-DUSB_MIDI_SERIAL_KEYBOARD';   // tools/lib/usb-keyboard.mjs
const BOARDS = {
  TR: [RELEASE_USB_TYPE],
  'TR from the Arduino IDE': [],
  'TR+': [RELEASE_USB_TYPE, '-DFab04_REU', '-DFab04_KernalReplace', '-DFab04_Freezers', '-DFab04_BiDirReset', '-DFab04_SpecialButton'],
};
const ABSENT_SERVICES = {
  TR: ['reu', 'kernal_replace'],
  'TR from the Arduino IDE': ['reu', 'kernal_replace', 'usb_keyboard'],
  'TR+': [],
};
const FLAG = { launch: 1, reboot: 2, inverted: 4, signed: 8, absent: 16 };
const WIDTH = { word: 2, ipv4: 4, mac: 6 };
const SHARED_BYTES = { eepAdPwrUpDefaults: 4, eepAdPwrUpDefaults2: 2432, eepAdPwrUpDefaults3: 4234 };

function firmwareDefs() {
  const common = readSource(path.join(COMMON, 'Common_Defs.h'));
  const define = (name, source = common) => {
    const line = source.match(new RegExp(String.raw`^[ \t]*#define[ \t]+${name}\b.*$`, 'm'));
    assert.ok(line, `no #define ${name}`);
    return line[0];
  };
  const enumeration = (name) => {
    const body = common.match(new RegExp(String.raw`enum ${name}\s*\{[^}]*\};`));
    assert.ok(body, `no enum ${name}`);
    return body[0];
  };
  const swiftlink = readSource(path.join(COMMON, 'IO_Handlers/IOH_Swiftlink.c'));
  return [
    define('MaxPathLength'),
    define('TxMsgMaxSize', swiftlink),
    enumeration('InternalEEPROMmap'),
    enumeration('PokeColors'),
  ].join('\n');
}

function numericCommands() {
  const source = readSource(path.join(COMMON, 'IO_Handlers/Swift_ATcommands.c'));
  return ['AT_DHCPTIME', 'AT_DHCPRESP', 'AT_MAC'].map((name) => {
    const body = source.match(new RegExp(String.raw`^FLASHMEM ATRespCode ${name}\(char\* CmdArg\)\n\{[\s\S]*?^\}`, 'm'));
    assert.ok(body, `no ${name}`);
    return body[0];
  }).join('\n');
}

// The part of the Multi IO handler that reads and saves the set
function multiIOSettings() {
  const source = readText(path.join(COMMON, 'IO_Handlers/IOH_MultiIO.c'));
  const section = source.match(/^\/\/ ---- The saved set and the settings page [\s\S]*?(?=^\/\/ ---- )/m);
  assert.ok(section, 'no section on the saved set');
  return section[0];
}

const harnesses = {};
function harness(board) {
  if (harnesses[board]) return harnesses[board];
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'settings-'));
  fs.writeFileSync(path.join(dir, 'settings_firmware_defs.h'), firmwareDefs());
  fs.writeFileSync(path.join(dir, 'settings_at_commands.h'), numericCommands());
  fs.writeFileSync(path.join(dir, 'settings_multi_io.h'), multiIOSettings());
  const exe = path.join(dir, 'harness');
  const built = spawnSync('c++', [
    '-std=gnu++17', '-Wall', '-Wextra', '-Werror', '-Wno-c99-designator', ...BOARDS[board], '-I', dir, '-o', exe, HARNESS_SOURCE,
  ], { encoding: 'utf8' });
  assert.equal(built.status, 0, built.stderr);
  return (harnesses[board] = exe);
}

function lines(board, mode, input = '') {
  const ran = spawnSync(harness(board), [mode], { input, encoding: 'utf8' });
  assert.equal(ran.status, 0, ran.stderr);
  return ran.stdout.split(/\r?\n/).filter(Boolean);
}

const catalog = (board) => lines(board, 'catalog').map((line) => JSON.parse(line));
const run = (board, ...commands) => lines(board, 'run', commands.join('\n'));

function size(setting) {
  if (setting.mask) return 1;
  if (setting.type === 'service') return 4;
  return WIDTH[setting.type] ?? setting.max;
}

// A service's bits are in the two bytes of the set, then the two of its cfg
function ownedBits(setting, byte) {
  if (setting.type !== 'service') return setting.mask || 0xff;
  return ((setting.services | (setting.serviceCfg << 16)) >>> (8 * byte)) & 0xff;
}

const ascii = (address, text) => [...text, '\0'].map((char, i) => [address + i, char.charCodeAt(0)]);

// The bytes firmware v0.9 writes, so a downgrade or an upgrade reads the same settings. The
// mouse divider at 4234 and the REU size at 4244 are newer.
const DEFAULT_BYTES = {
  common: [
    [4, 0x90], [5, 0], [6, 0], [7, 1],
    [30, 15000 & 0xff], [31, 15000 >> 8], [32, 4000 & 0xff], [33, 4000 >> 8],
    ...ascii(2176, "TR:/Test+Diags/DesTestMAX:  Desmond's RAM Test"),
    [2433, 0], [2434, 4], [2435, 4], [2436, 10], [2437, 7], [2438, 14], [2439, 13],
    ...ascii(2440, 'TR:/MIDI + ASID/Cynthcart 2.0.1       +Datel MIDI'),
    ...ascii(2440 + 2 * 256, 'TR:/Utilities/CCGMS 2021 Term       +SwiftLink '),
    ...ascii(2440 + 3 * 256, 'TR:/MIDI + ASID/TeensyROM ASID Player    +TR ASID'),
    ...ascii(2440 + 4 * 256, 'TR:/Games/Jupiter Lander'),
    [4232, 0xff], [4233, 0x0f], [4234, 4], [4244, 0],
  ],
  TR: [
    [2432, 0x20],
    ...ascii(2440 + 256, 'TR:/MIDI + ASID/Station64 2.6      +Passport MIDI'),
    ...ascii(3720, 'TR+ Only'),
    ...ascii(3976, 'TR+ Only'),
  ],
  'TR+': [
    [2432, 0],
    ...ascii(2440 + 256, 'TR:/Test+Diags/REU-Checker v1.0            +REU'),
    ...ascii(3720, ''),
    ...ascii(3976, 'SD:/reu.reu'),
  ],
};
DEFAULT_BYTES['TR from the Arduino IDE'] = DEFAULT_BYTES.TR;

for (const board of Object.keys(BOARDS)) {
  test(`${board}: the defaults are the bytes v0.9 writes, and nothing else is written`, { skip }, () => {
    const expected = [...DEFAULT_BYTES.common, ...DEFAULT_BYTES[board]].sort(([a], [b]) => a - b);
    assert.deepEqual(lines(board, 'defaults').map((line) => line.split(' ').map(Number)), expected);
  });

  test(`${board}: no two settings share a bit of EEPROM`, { skip }, () => {
    const owner = new Map();
    for (const setting of catalog(board)) {
      for (let i = 0; i < size(setting); i++) {
        for (let bit = 0; bit < 8; bit++) {
          if (!(ownedBits(setting, i) & (1 << bit))) continue;
          const place = `${setting.address + i}.${bit}`;
          assert.equal(owner.get(place), undefined, `${setting.key} and ${owner.get(place)} share ${place}`);
          owner.set(place, setting.key);
        }
      }
    }
  });

  test(`${board}: every key and choice is unique and well formed, and every default is allowed`, { skip }, () => {
    const settings = catalog(board);
    assert.equal(new Set(settings.map(({ key }) => key)).size, settings.length);
    for (const { key, label, choices, type, min, max, default: value } of settings) {
      assert.match(key, /^[a-z][a-z0-9_]*$/);
      assert.ok(label.length > 0, key);
      assert.equal(new Set(choices.map((choice) => choice.key)).size, choices.length, key);
      assert.equal(new Set(choices.map((choice) => choice.value)).size, choices.length, key);
      for (const choice of choices) assert.match(choice.key, /^[a-z][a-z0-9_]*$/);
      if (type === 'enum') assert.ok(choices.some((choice) => choice.value === value), key);
      if (['bool', 'int', 'word'].includes(type)) assert.ok(value >= min && value <= max, key);
    }
  });

  test(`${board}: each value a setting allows reads back and changes no other setting`, { skip }, () => {
    const scalars = catalog(board).filter(({ type, flags }) =>
      ['bool', 'enum', 'int', 'word'].includes(type) || (type === 'service' && !(flags & FLAG.absent)));
    const getAll = scalars.map(({ key }) => `get ${key}`);
    const defaults = scalars.map((setting) => setting.default);
    assert.deepEqual(run(board, ...getAll).map(Number), defaults);
    for (const [index, setting] of scalars.entries()) {
      const values = setting.choices.length ? setting.choices.map(({ value }) => value) : [setting.min, setting.max];
      for (const value of values) {
        const [result, ...after] = run(board, `set ${setting.key} ${value}`, 'load', ...getAll);
        assert.equal(result, 'ok', `${setting.key}=${value}`);
        assert.deepEqual(after.map(Number), defaults.with(index, value), `${setting.key}=${value}`);
      }
    }
  });

  test(`${board}: a value outside a setting's range is refused and nothing is stored`, { skip }, () => {
    const refused = (key, value, address) => {
      const [before, result, after] = run(board, `eeprom ${address}`, `set ${key} ${value}`, `eeprom ${address}`);
      assert.deepEqual([result, after], ['refused', before], `${key}=${value}`);
    };
    refused('color_text', 16, 2438);
    refused('alt_button', 5, SHARED_BYTES.eepAdPwrUpDefaults2);
    refused('timezone', 29, 5);
    refused('timezone', -25, 5);
    refused('dhcp_timeout', 0, 30);
    refused('special_io', 255, 6);
  });
}

// eepAdMultiIOMask1, Mask2, Cfg1 and Cfg2
const SET_BYTES = [4241, 4242, 4243, 4244].map((address) => `eeprom ${address}`);
const EEPROM_OFF = ['0', '0', '0', '0'];

for (const board of Object.keys(BOARDS)) {
  const services = () => catalog(board).filter(({ type }) => type === 'service');
  const special = () => catalog(board).find(({ key }) => key === 'special_io');
  const turnOn = () => `set special_io ${special().choices.find(({ key }) => key === 'on').value}`;

  test(`${board}: every row of the settings page's Multi IO set has a key, with the row's settings in order`, { skip }, () => {
    const ROWS = [0, 1, 2, 3, 4, 6, 7, 8, 9];   // 5 is reserved for TDrive
    assert.deepEqual(services().map(({ row }) => row).sort((a, b) => a - b), ROWS);
    for (const { key, choices, page } of services()) {
      assert.deepEqual(choices.map(({ value }) => value), [...choices.keys()], key);
      assert.deepEqual(choices.map(({ label }) => label), page, key);
    }
  });

  test(`${board}: a key stores the bytes the settings page stores`, { skip }, () => {
    for (const { key, row, choices, flags } of services()) {
      if (flags & FLAG.absent) continue;
      for (const { value } of choices.slice(1)) {
        const byKey = run(board, turnOn(), `set ${key} ${value}`, ...SET_BYTES);
        const byPage = run(board, turnOn(), ...Array(value).fill(`step ${row}`), ...SET_BYTES);
        assert.deepEqual(byKey, ['ok', 'ok', ...byPage.slice(1)], `${key}=${value}`);
        assert.notDeepEqual(byPage.slice(1), EEPROM_OFF, `${key}=${value}`);
      }
    }
  });

  test(`${board}: a service the board lacks is refused`, { skip }, () => {
    const absent = services().filter(({ flags }) => flags & FLAG.absent).map(({ key }) => key);
    assert.deepEqual(absent, ABSENT_SERVICES[board]);
    for (const key of absent) assert.deepEqual(run(board, `set ${key} 1`, ...SET_BYTES), ['refused', ...EEPROM_OFF], key);
  });

  test(`${board}: special_io takes only Off and On, not a single service's handler`, { skip }, () => {
    const allowed = special().choices.map(({ value }) => value);
    for (let handler = 0; handler < 128; handler++) {
      assert.deepEqual(run(board, `set special_io ${handler}`), [allowed.includes(handler) ? 'ok' : 'refused'], String(handler));
    }
  });
}

test('a service that cannot run beside the set is refused and the set stays', { skip }, () => {
  assert.deepEqual(
    run('TR+', 'set untested_io 1', 'set midi 3', 'set reu 1', 'get midi', 'get reu', 'set midi 0', 'set reu 1', 'get reu'),
    ['ok', 'ok', 'refused', '3', '0', 'ok', 'ok', '1'],
  );
});

test('a set no one has tested is refused until untested sets are allowed', { skip }, () => {
  assert.deepEqual(
    run('TR', 'set midi 1', 'set usb_mouse 1', 'get usb_mouse', 'set untested_io 1', 'set usb_mouse 1', 'get midi', 'get usb_mouse'),
    ['ok', 'refused', '0', 'ok', 'ok', '1', '1'],
  );
});

test('hiding untested sets clears an untested set and keeps a tested one', { skip }, () => {
  assert.deepEqual(
    run('TR', 'set untested_io 1', 'set midi 1', 'set untested_io 0', 'get midi',
      'set untested_io 1', 'set usb_mouse 1', 'set untested_io 0', 'get midi', 'get usb_mouse'),
    ['ok', 'ok', 'ok', '1', 'ok', 'ok', 'ok', '0', '0'],
  );
});

test('untested_io and the REU size share a byte and a register without disturbing each other', { skip }, () => {
  const { mirror } = catalog('TR+').find(({ key }) => key === 'reu_size');
  assert.deepEqual(
    run('TR+', 'set reu_size 14', 'set untested_io 1', 'get reu_size', `reg ${mirror}`, 'set reu_size 8', 'get untested_io', `reg ${mirror}`),
    ['ok', 'ok', '14', String(0x8e), 'ok', '1', String(0x88)],
  );
});

test('a key set in the menu shows on the page; set while a program runs, it leaves that program\'s set alone', { skip }, () => {
  const ALONE = 0;   // IOH_None
  const [, , page, inMenu, , whileRunning, mouse] = run('TR', 'set untested_io 1', 'set midi 2', 'page', 'running',
    `handler ${ALONE}`, 'set usb_mouse 1', 'running', 'get usb_mouse');
  assert.match(page, /^Off\|Sequential {3}\|/);
  assert.deepEqual([inMenu, whileRunning, mouse], ['1', '1', '1']);
});

test('an inverted setting is on while its stored bit is clear', { skip }, () => {
  const { eepAdPwrUpDefaults, eepAdPwrUpDefaults3 } = SHARED_BYTES;
  assert.deepEqual(
    run('TR+', 'set background_sid 0', `eeprom ${eepAdPwrUpDefaults}`, 'set reset_detect 0', `eeprom ${eepAdPwrUpDefaults3}`),
    ['ok', String(0x91), 'ok', String(0x84)],
  );
});

test('a byte the C64 writes to a register is stored whole, bits no setting claims included', { skip }, () => {
  const { mirror, address } = catalog('TR+').find(({ key }) => key === 'reset_detect');
  assert.deepEqual(run('TR+', `c64 ${mirror} ${0xa5}`, `eeprom ${address}`, 'get reset_detect', 'get freezer_reu'), [String(0xa5), '0', '1']);
});

test('the IO1 handler saves every register the catalog mirrors', () => {
  const table = readSource(path.join(FIRMWARE_ROOT, 'Settings/SettingsCatalog.h'));
  const handler = readSource(path.join(COMMON, 'IO_Handlers/IOH_TeensyROM.c'));
  const [saved] = handler.match(/case rwRegNextIOHndlr:(?:(?!break;)[\s\S])*MirrorRegToSave = Address;/) ?? [];
  assert.ok(saved, 'no case group sets MirrorRegToSave');
  const mirrored = new Set(table.match(/\brwReg\w+/g));
  assert.deepEqual([...mirrored].filter((reg) => !new RegExp(String.raw`case ${reg}\b`).test(saved)), []);
});

test('a board that stored 0 for the mouse divider reads it as the default, until it is set', { skip }, () => {
  const { mirror, address } = catalog('TR+').find(({ key }) => key === 'usb_mouse_divider');
  const OTHER_BITS = 0x60;   // the freezer REU turned off, and the unused bit 5
  assert.deepEqual(
    run('TR+', `poke ${address} ${OTHER_BITS}`, 'load', 'get usb_mouse_divider', `reg ${mirror}`,
      'set usb_mouse_divider 0', 'set usb_mouse_divider 32', 'set usb_mouse_divider 31', `eeprom ${address}`, 'get freezer_reu', 'get reset_detect'),
    ['4', String(OTHER_BITS), 'refused', 'refused', 'ok', String(OTHER_BITS | 31), '0', '1'],
  );
});

test('setting a value changes only its own bits of the register, which reads follow', { skip }, () => {
  const { mirror, address } = catalog('TR+').find(({ key }) => key === 'alt_button');
  assert.deepEqual(
    run('TR+', `poke ${address} ${0xc2}`, 'load', `poke ${address} 0`, 'get autolaunch', 'set alt_button 3', `reg ${mirror}`, `eeprom ${address}`),
    ['1', 'ok', String(0xda), String(0x18)],
  );
});

test('the AT timeout commands refuse what the 16-bit setting cannot hold', { skip }, () => {
  for (const [command, key] of [['dhcptime', 'dhcp_timeout'], ['dhcpresp', 'dhcp_response_timeout']]) {
    assert.deepEqual(
      run('TR+', `${command} 65535`, `get ${key}`, `${command} 70000`, `${command} -1`, `${command} 0`, `get ${key}`),
      ['ok', '65535', 'refused', 'refused', 'refused', '65535'],
      command,
    );
  }
});

test('AT+MAC refuses a part over FF or a missing part, and stores nothing then', { skip }, () => {
  const { address } = catalog('TR+').find(({ key }) => key === 'mac');
  const stored = Array.from({ length: 6 }, (_, i) => `eeprom ${address + i}`);
  const bytes = [0xbe, 0x0c, 0x64, 0xc0, 0xff, 0xee].map(String);
  assert.deepEqual(
    run('TR+', 'mac BE:0C:64:C0:FF:EE', ...stored, 'mac 1BE:0C:64:C0:FF:EE', 'mac BE:0C:64:C0:FF:1EE', 'mac BE:0C:64:C0:FF', ...stored),
    ['ok', ...bytes, 'refused', 'refused', 'refused', ...bytes],
  );
});

test('AT+MAC refuses a part that is not hex, an empty part or a seventh part, and stores nothing then', { skip }, () => {
  const { address } = catalog('TR+').find(({ key }) => key === 'mac');
  const stored = Array.from({ length: 6 }, (_, i) => `eeprom ${address + i}`);
  const bytes = [0xbe, 0x0c, 0x64, 0xc0, 0xff, 0xee].map(String);
  for (const bad of ['BE:OC:64:C0:FF:01', 'BE:0C:64:C0:FF:0G', 'BE::64:C0:FF:01', 'BE:0C:64:C0:FF:', 'BE:0C:64:C0:FF:01:02']) {
    assert.deepEqual(run('TR+', 'mac BE:0C:64:C0:FF:EE', `mac ${bad}`, ...stored), ['ok', 'refused', ...bytes], bad);
  }
});

test('restoring the network defaults leaves every other setting alone', { skip }, () => {
  const written = lines('TR+', 'network-defaults').map((line) => Number(line.split(' ')[0]));
  assert.deepEqual(written, [7, 30, 31, 32, 33]);
});

test('the registers hold the bytes as they are stored', { skip }, () => {
  for (const { key, mirror, address } of catalog('TR+').filter((setting) => setting.mirror)) {
    assert.deepEqual(run('TR+', `poke ${address} ${0x5a}`, 'load', `reg ${mirror}`), [String(0x5a)], key);
  }
});

const TYPE_TEXT = {
  bool: () => 'off, on',
  path: () => 'file path',
  drive_path: () => 'folder path',
  drive_file: () => 'SID file path',
  ipv4: () => 'IPv4 address',
  mac: () => 'MAC address',
  int: ({ min, max }) => `${min} to ${max}`,
  word: ({ min, max }) => `${min} to ${max} ms`,
};

function valueText(setting, value) {
  if (setting.type === 'bool') return value ? 'on' : 'off';
  if (['enum', 'service'].includes(setting.type)) return `\`${setting.choices.find((choice) => choice.value === value).key}\``;
  if (['int', 'word'].includes(setting.type)) return String(value);
  return setting.text ? `\`${setting.text.trimEnd()}\`` : '';
}

function choicesText(plus, tr) {
  if (!['enum', 'service'].includes(plus.type)) return TYPE_TEXT[plus.type](plus);
  if (plus.group === 'Colors') return 'color';
  const onTR = new Set(tr.choices.map(({ key }) => key));
  return plus.choices.map(({ key }) => `\`${key}\`${onTR.has(key) || tr.flags & FLAG.absent ? '' : ' (TR+)'}`).join(', ');
}

function row(plus, tr) {
  const absent = tr.flags & FLAG.absent;
  const onPlus = valueText(plus, plus.text ? plus.text : plus.default);
  const onTR = valueText(tr, tr.text ? tr.text : tr.default);
  const notes = [
    absent && 'TR+ only',
    plus.flags & FLAG.launch && 'per launch',
    plus.flags & FLAG.reboot && 'applied by a restart',
  ].filter(Boolean).join(', ');
  const defaults = absent || onPlus === onTR ? onPlus : `${onPlus} (TR: ${onTR})`;
  return `| \`${plus.key}\` | ${plus.label} | ${choicesText(plus, tr)} | ${defaults} | ${notes} |`;
}

function keyList() {
  const plus = catalog('TR+');
  const tr = catalog('TR');
  assert.deepEqual(plus.map(({ key, address }) => [key, address]), tr.map(({ key, address }) => [key, address]));
  const colors = plus.find(({ group }) => group === 'Colors').choices.map(({ key }) => `\`${key}\``).join(', ');
  return [...new Set(plus.map(({ group }) => group))].map((group) => [
    `### ${group}`,
    '',
    ...(group === 'Colors' ? [`A color is one of ${colors}.`, ''] : []),
    '| Key | Menu name | Values | Default | Notes |',
    '|---|---|---|---|---|',
    ...plus.flatMap((setting, i) => (setting.group === group ? [row(setting, tr[i])] : [])),
  ].join('\n')).join('\n\n');
}

test('Settings-Catalog.md lists the keys, values and defaults the firmware has', { skip }, () => {
  const START = '<!-- key list: start -->\n';
  const END = '\n<!-- key list: end -->';
  const doc = readText(DOC);
  const start = doc.indexOf(START) + START.length;
  const end = doc.indexOf(END);
  assert.ok(start >= START.length && end >= start, 'the key list markers are missing');
  if (process.env.UPDATE_SETTINGS_CATALOG) fs.writeFileSync(DOC, doc.slice(0, start) + keyList() + doc.slice(end));
  else assert.equal(doc.slice(start, end), keyList());
});
