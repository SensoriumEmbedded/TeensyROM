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
  'TR+': [RELEASE_USB_TYPE, '-DFab04_REU', '-DFab04_KernalReplace', '-DFab04_Freezers', '-DFab04_BiDirReset', '-DFab04_SpecialButton'],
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
    ...['eepBMTitleSize', 'eepBMURLSize', 'eepNumBookmarks', 'eepAdBMTitle', 'eepAdBMURL'].map((name) => define(name, swiftlink)),
    ...['eepLayoutVer', 'eepSettingsVer', 'eepMagicNum'].map((name) => define(name)),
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

function handlerNames() {
  const dir = path.join(COMMON, 'IO_Handlers');
  const source = fs.readdirSync(dir).filter((file) => file.endsWith('.c')).map((file) => readSource(path.join(dir, file))).join('\n');
  return new Map([...source.matchAll(/^stcIOHandlers IOHndlr_(\w+)\s*=\s*\{\s*"([^"]*)"/gm)].map(([, handler, name]) => [handler, name]));
}

// [enumIOHandlers name, menu name] of each handler the Settings menu can select, whatever the board
function selectableHandlers() {
  const names = handlerNames();
  const list = readText(path.join(COMMON, 'IOHandlers.h')).split('stcIOHandlers* IOHandler[]')[1].split('*not* manually selectable')[0];
  return [...list.matchAll(/&IOHndlr_(\w+),\s*\/\/(IOH_\w+)/g)].map(([, handler, id]) => [id, names.get(handler)]);
}

const harnesses = {};
function harness(board) {
  if (harnesses[board]) return harnesses[board];
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'settings-'));
  fs.writeFileSync(path.join(dir, 'settings_firmware_defs.h'), firmwareDefs());
  fs.writeFileSync(path.join(dir, 'settings_at_commands.h'), numericCommands());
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
  return WIDTH[setting.type] ?? setting.max;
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
          if (setting.mask && !(setting.mask & (1 << bit))) continue;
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
    const scalars = catalog(board).filter(({ type }) => ['bool', 'enum', 'int', 'word'].includes(type));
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

test('special_io lists every handler the menu can select, under the name the menu shows', () => {
  const table = readSource(path.join(FIRMWARE_ROOT, 'Settings/SettingsCatalog.h')).match(/SpecialIOChoices\[\] PROGMEM =\s*\{([\s\S]*?)^\};/m)[1];
  const rows = [...table.matchAll(/\{(IOH_\w+),\s*"\w+",\s*"([^"]*)"\}/g)].map(([, id, label]) => [id, label]);
  assert.deepEqual(rows, selectableHandlers());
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

const settingsVersion = Number(firmwareDefs().match(/eepSettingsVer\s+(\w+)/)[1]);
const LAYOUT = 0xfeed;
const magic = (settings, layout = LAYOUT) => (layout * 0x10000 + settings).toString(16);
const CURRENT_MAGIC = magic(settingsVersion);
const MAGIC_BYTES = [0, 1, 2, 3].map((address) => `eeprom ${address}`);
const storedMagic = (bytes) => bytes.reduceRight((value, byte) => value * 256 + Number(byte), 0).toString(16);
const SPECIAL_IO = 6;

// special_io by its stored number, as each eepSettingsVer had it. A new handler may follow the last
// one; any other change of a number needs a new eepSettingsVer, with a row here and in SettingsVersions.
const SPECIAL_IO_NUMBERS = {
  0x6415: {
    TR: ['none', 'swiftlink', 'midi_datel', 'midi_sequential', 'midi_passport', 'midi_namesoft', 'debug', 'georam', 'usb_mouse'],
    'TR+': ['none', 'swiftlink', 'midi_datel', 'midi_sequential', 'midi_passport', 'midi_namesoft', 'reu', 'kernal_replace', 'debug',
      'reu_usb', 'georam', 'usb_mouse'],
  },
  0x6416: {
    TR: ['none', 'swiftlink', 'swiftlink_noweb', 'midi_datel', 'midi_sequential', 'midi_passport', 'midi_namesoft', 'debug', 'georam',
      'usb_mouse', 'usb_keyboard'],
    'TR+': ['none', 'swiftlink', 'swiftlink_noweb', 'midi_datel', 'midi_sequential', 'midi_passport', 'midi_namesoft', 'reu',
      'kernal_replace', 'debug', 'reu_usb', 'georam', 'usb_mouse', 'usb_keyboard'],
  },
};

for (const board of Object.keys(BOARDS)) {
  const specialIONumbers = () => new Map(catalog(board).find(({ key }) => key === 'special_io').choices.map(({ key, value }) => [key, value]));

  test(`${board}: a Special IO number changes only with eepSettingsVer`, { skip }, () => {
    const pinned = SPECIAL_IO_NUMBERS[settingsVersion]?.[board];
    assert.ok(pinned, `no SPECIAL_IO_NUMBERS row for 0x${settingsVersion.toString(16)}`);
    const numbers = specialIONumbers();
    assert.deepEqual(pinned.map((key) => numbers.get(key)), pinned.map((_, number) => number));
  });

  for (const [version, names] of Object.entries(SPECIAL_IO_NUMBERS)) {
    test(`${board}: settings version 0x${Number(version).toString(16)} keeps the Special IO that was chosen`, { skip }, () => {
      const numbers = specialIONumbers();
      for (const [stored, key] of names[board].entries()) {
        assert.deepEqual(
          run(board, `poke ${SPECIAL_IO} ${stored}`, `magic ${magic(Number(version))}`, 'upgrade', `eeprom ${SPECIAL_IO}`),
          ['kept', String(numbers.get(key))],
          key,
        );
      }
    });
  }
}

test('an update from 0x6415 keeps every other byte', { skip }, () => {
  const others = Array.from({ length: 4284 }, (_, address) => address).filter((address) => address >= 4 && address !== SPECIAL_IO);
  const readAll = others.map((address) => `eeprom ${address}`);
  const pokes = others.filter((address) => address < 163 || address >= 1663).map((address) => `poke ${address} ${(address * 7) & 0xff}`);
  const bookmarks = [0, 1, 2, 3, 4].map((num) => `text ${163 + 300 * num + 75} http://example.com:80/${num}`);
  const setUp = [...pokes, ...bookmarks, 'magic feed6415'];
  const [result, ...after] = run('TR+', ...setUp, 'upgrade', ...readAll, ...MAGIC_BYTES);
  assert.equal(result, 'kept');
  assert.deepEqual(after.slice(0, -4), run('TR+', ...setUp, ...readAll));
  assert.equal(storedMagic(after.slice(-4)), CURRENT_MAGIC);
});

test('an update from 0x6415 moves FrogFind bookmarks to the address that answers, and leaves other sites alone', { skip }, () => {
  const moved = {
    'http://www.frogfind.com/read.php?a=http://legiblenews.com/': 'http://frogfind.com/read?a=http://legiblenews.com/',
    'http://frogfind.de/read.php?lg=en-us&a=http://legiblenews.com/': 'http://frogfind.com/read?a=http://legiblenews.com/',
    'http://frogfind.de:80/read.php?lg=en-us&a=http%3a//site.org/read.php%3fid%3d1': 'http://frogfind.com:80/read?a=http%3a//site.org/read.php%3fid%3d1',
    'http://FrogFind.de:80/?lg=en-us&q=c64': 'http://frogfind.com:80/?q=c64',
    'http://www.frogfind.com:80/?q=c64': 'http://frogfind.com:80/?q=c64',
    'http://frogfind.de/read.php?lg=en-us&a=http://www.cbc.ca/lite/news': 'http://frogfind.com/read?a=http://www.cbc.ca/lite/news',
    'http://frogfind.de/read.php?lg=en-us&a=http%3a//www.cbc.ca/lite/news': 'http://frogfind.com/read?a=http%3a//www.cbc.ca/lite/news',
    'http://frogfind.com:80/read?a=http://site.org/read.php?lg=en-us&id=1': 'http://frogfind.com:80/read?a=http://site.org/read.php?lg=en-us&id=1',
    'http://www.frogfind.de': 'http://frogfind.com',
    'http://frogfind.de.site.org/read.php?a=1': 'http://frogfind.de.site.org/read.php?a=1',
    'http://site.org:80/read.php?a=http://frogfind.de/read.php?lg=en-us&a=1': 'http://site.org:80/read.php?a=http://frogfind.de/read.php?lg=en-us&a=1',
  };
  const lastBookmarkURL = 163 + 300 * 4 + 75;
  for (const [before, after] of Object.entries(moved)) {
    assert.deepEqual(run('TR+', `text ${lastBookmarkURL} ${before}`, 'magic feed6415', 'upgrade', `readtext ${lastBookmarkURL}`), ['kept', after]);
  }
});

test('an update from 0x6415 leaves a FrogFind bookmark that would outgrow its space, and the title after it', { skip }, () => {
  const [firstURL, secondTitle] = [163 + 75, 163 + 300];
  const longest = 'http://frogfind.de:80/?q='.padEnd(224, 'x');
  assert.deepEqual(
    run('TR+', `text ${firstURL} ${longest}`, `text ${secondTitle} Next`, 'magic feed6415', 'upgrade', `readtext ${firstURL}`, `readtext ${secondTitle}`),
    ['kept', longest, 'Next'],
  );
});

test('settings of an unknown, newer or blank version, or another layout, are not kept and nothing is written', { skip }, () => {
  for (const stored of ['ffffffff', magic(0x6414), magic(settingsVersion + 1), magic(0x6415, LAYOUT + 1), magic(settingsVersion, LAYOUT - 1)]) {
    const [result, ...bytes] = run('TR+', `poke ${SPECIAL_IO} 5`, `magic ${stored}`, 'upgrade', `eeprom ${SPECIAL_IO}`, ...MAGIC_BYTES);
    assert.deepEqual([result, bytes[0], storedMagic(bytes.slice(1))], ['reset', '5', stored]);
  }
});

test('losing power during an update never applies a step twice', { skip }, () => {
  const [OLD, NEW] = ['2', '3'];   // midi_datel in 0x6415 and in 0x6416
  const outcomes = new Set();
  let writes = 0;
  for (let finished = false; !finished; writes++) {
    const [, ...magicBytes] = run('TR+', `poke ${SPECIAL_IO} ${OLD}`, 'magic feed6415', `cutpower ${writes}`, 'upgrade', ...MAGIC_BYTES);
    finished = storedMagic(magicBytes) === CURRENT_MAGIC;
    const [, result, stored] = run('TR+', `poke ${SPECIAL_IO} ${OLD}`, 'magic feed6415', `cutpower ${writes}`, 'upgrade', 'power', 'upgrade',
      `eeprom ${SPECIAL_IO}`);
    if (result === 'kept') assert.equal(stored, NEW, `power lost after ${writes} writes`);
    outcomes.add(result);
  }
  assert.deepEqual([...outcomes].sort(), ['kept', 'reset']);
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
  if (setting.type === 'enum') return `\`${setting.choices.find((choice) => choice.value === value).key}\``;
  if (['int', 'word'].includes(setting.type)) return String(value);
  return setting.text ? `\`${setting.text.trimEnd()}\`` : '';
}

function choicesText(plus, tr) {
  if (plus.type !== 'enum') return TYPE_TEXT[plus.type](plus);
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
