// SPDX-License-Identifier: MIT
// Argument handling, plus one fixture run that stops before the first compile. Every case
// here is answered before the script spawns a compiler, so each costs a process spawn
// rather than a build.
//
// That extensions are *on* by default for --target tr-plus is carried here by the
// "extensions are on by default" test, which reads the reservation line the script prints
// before any compile. The build workflow's "carries no host" step (.github/workflows/
// build.yml) asserts the same thing end to end, by counting the host packages beside each
// finished hex -- one for the TR+, none for the TR -- but only after a full compile of both
// targets, so that is the slow net and this is the fast one. Common_Defs.h's #error is
// not a net for this at all: it fires only on an extensions build *without*
// Fab04_FullDMACapable, the opposite direction from a default that silently flipped off.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { definesMacro, readSource } from './lib/source-text.mjs';
import { STOCK_USB_C } from './lib/usb-irq-mask.fixture.mjs';
import { STOCK_AUDIO_RX_EVENT, STOCK_SERIAL_RX_EVENT } from './lib/usb-rx-cache.fixture.mjs';
import { USB_RX_CACHE_FILES } from './lib/usb-rx-cache.mjs';
import { STOCK_INTERRUPT_C } from './lib/gpio-irq-exit.fixture.mjs';

const script = path.join(path.dirname(fileURLToPath(import.meta.url)), 'build-firmware.mjs');
const repoRoot = path.dirname(path.dirname(script));
// The timeout bounds how long a lost refusal takes to fail, not whether it fails.
// spawnSync leaves status null on a kill, so assert.notEqual(status, 0) alone would not
// catch it -- assert.match(stderr, ...) is what does, and nothing before it can make that
// regex match text a removed refusal never printed. Without the timeout, a build that
// stopped refusing would run for minutes (confirmed to at least 90s: arduino-cli download,
// then a real, successful minimal-image compile) before this test failed instead of after
// a process spawn -- a slow failure, not a slow pass.
const build = (...args) =>
  spawnSync(process.execPath, [script, ...args], { encoding: 'utf8', timeout: 20_000 });

test('custom host code budget cannot silently change the stock host', () => {
  assert.match(build('--target', 'tr-plus', '--host-code-kib', '96').stderr,
    /requires an explicit --host-sketch/);
  for (const value of ['32', '128', '64junk']) {
    assert.match(build('--target', 'tr-plus', '--host-sketch', 'Source/Teensy/ExampleHost',
      '--host-code-kib', value).stderr, /must be 64 or 96/);
  }
});

test('the host profile and USB options cannot silently change the stock host', () => {
  const host = ['--target', 'tr-plus', '--host-sketch', 'Source/Teensy/ExampleHost'];
  assert.match(build('--target', 'tr-plus', '--host-profile', 'standalone').stderr,
    /--host-profile requires an explicit --host-sketch/);
  for (const stock of ['Source/Teensy/VMBoot', path.join(repoRoot, 'Source/Teensy/VMBoot/')]) {
    assert.match(build('--target', 'tr-plus', '--host-sketch', stock, '--host-profile', 'standalone').stderr,
      /--host-profile standalone cannot build the stock host/);
  }
  for (const value of ['none', 'Standalone', '']) {
    assert.match(build(...host, '--host-profile', value).stderr, /--host-profile must be one of modules, standalone/);
  }
  assert.match(build(...host, '--host-usb', 'serialmidi').stderr, /--host-usb requires --host-profile standalone/);
  assert.match(build(...host, '--host-profile', 'modules', '--host-usb', 'serialmidi').stderr,
    /--host-usb requires --host-profile standalone/);
  for (const value of ['disable', 'USB_MIDI_SERIAL', 'serial,speed=24']) {
    assert.match(build(...host, '--host-profile', 'standalone', '--host-usb', value).stderr, /--host-usb must be one of serial,/);
  }
  for (const profile of [[], ['--host-profile', 'modules']]) {
    assert.match(build(...host, ...profile, '--host-usbhost').stderr, /--host-usbhost requires --host-profile standalone/);
  }
  assert.match(build(...host, '--host-profile', 'standalone', '--host-usbhost-iso').stderr,
    /--host-usbhost-iso requires --host-usbhost/);
});

test('extensions are refused on a target whose DMA cannot blank the screen', () => {
  const result = build('--target', 'tr', '--with-extensions');
  assert.equal(result.status, 1);
  // The plain-TR reason is still named, but the message may not send the caller to
  // --target tr-plus: the flag is refused there too, so that would be a second refusal.
  assert.match(result.stderr, /--with-extensions no longer exists/);
  assert.match(result.stderr, /Fab 0\.4 full DMA/);
});

test('opting out of extensions is refused where there were never any to opt out of', () => {
  const result = build('--target', 'tr', '--no-extensions');
  assert.equal(result.status, 1);
  assert.match(result.stderr, /--no-extensions needs --target tr-plus/);
});

test('a missing or unknown target is refused', () => {
  assert.match(build().stderr, /Use --target tr or --target tr-plus/);
  assert.match(build('--target', 'tr-minus').stderr, /Use --target tr or --target tr-plus/);
});

test('a misspelled opt-out is refused rather than silently shipping the loader', () => {
  // Extensions are on by default for tr-plus, so an argument this script merely ignores
  // produces the opposite image from the one asked for, and exits 0 saying so.
  for (const typo of ['--no-extension', '--noextensions', '--no_extensions', '-no-extensions']) {
    const result = build('--target', 'tr-plus', typo);
    assert.equal(result.status, 1, `${typo} was accepted`);
    assert.ok(result.stderr.includes(`Unknown argument ${typo}`), `${typo}: ${result.stderr}`);
  }
});

test('--with-extensions is refused on every target, not ignored on the one it matched', () => {
  const plus = build('--target', 'tr-plus', '--with-extensions');
  assert.equal(plus.status, 1);
  assert.match(plus.stderr, /--with-extensions no longer exists/);
  // Contradicting flags refuse rather than letting one of them quietly win.
  assert.match(build('--target', 'tr-plus', '--with-extensions', '--no-extensions').stderr,
    /--with-extensions no longer exists/);
});

test('the equals form of an option is refused by name', () => {
  assert.match(build('--target=tr-plus').stderr, /Unknown argument --target=tr-plus/);
});

// The source of every argument name the script reads, which is also the only thing keeping
// the declared lists honest. Comments are stripped, so the prose that discusses a
// flag cannot stand in for a call site.
const builderSource = readSource(script);
const argumentReads = new Map(
  [...builderSource.matchAll(/\b(option|flag)\('(--[a-z0-9-]+)'/g)].map((m) => [m[2], m[1]]));
// The lists moved into the scanArgs({ options, flags }) call when the scan was shared with
// the other build scripts; the claim they make is unchanged, so this reads the new shape
// rather than being dropped with the old one.
const namesIn = (key) => {
  const literal = builderSource.match(new RegExp(`\\b${key}:\\s*\\[([^\\]]*)\\]`));
  assert.ok(literal, `${key} is no longer a list of literals in the scanArgs call; this test cannot read it`);
  return new Set([...literal[1].matchAll(/'(--[a-z0-9-]+)'/g)].map((m) => m[1]));
};

// The two lists restate, by hand, the name at every option()/flag() call
// site. Drift either way reintroduces the hazard the refusal was added for: a new call site
// missing from the sets makes the script refuse its own argument, and a set entry with no
// call site is a name the script accepts and then ignores -- which is what "silently builds
// the image you did not ask for" looked like before the refusal existed.
test('the known-argument sets name exactly the arguments the script reads', () => {
  assert.ok(argumentReads.size >= 10, `only ${argumentReads.size} argument reads found; the scrape broke`);
  const declared = { option: namesIn("options"), flag: namesIn("flags") };
  for (const [name, kind] of argumentReads) {
    assert.ok(declared[kind].has(name), `${name} is read with ${kind}() but is not in the matching set`);
  }
  for (const kind of ['option', 'flag']) {
    for (const name of declared[kind]) {
      assert.equal(argumentReads.get(name), kind, `${name} is in the ${kind} set but nothing reads it that way`);
    }
  }
});

// The default itself, which no argument check can reach. The reservation line prints before
// the first compile, so a stub SDK is enough to read it: the two files the "installed core
// unchanged" guard hashes, and the tools directory the private copy symlinks. Every build
// step is skipped, so ARDUINO_CLI only has to name a file that exists -- it is never run.
// The core version is read out of the builder rather than written here again: tools/
// check-pins.mjs lists every place that literal lives so a bump cannot leave one behind,
// and a copy in a test file is a place it does not list.
const coreVersion = builderSource.match(/TEENSY_CORE_VERSION = '([\d.]+)'/)?.[1];
assert.ok(coreVersion, 'TEENSY_CORE_VERSION not found in build-firmware.mjs');
const trVersion = readSource(path.join(repoRoot, 'Source/Teensy/MinimalBoot/Common/Common_Defs.h'))
  .match(/#define\s+TRVersion\s+"([^"]+)"/)?.[1];
assert.ok(trVersion, 'TRVersion not found in Common_Defs.h');

function stubSdk() {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'tr-build-firmware-args-'));
  const core = path.join(dir, `sdk/packages/teensy/hardware/avr/${coreVersion}/cores/teensy4`);
  fs.mkdirSync(core, { recursive: true });
  fs.mkdirSync(path.join(dir, 'sdk/packages/teensy/tools'), { recursive: true });
  for (const stub of ['bootdata.c', 'imxrt1062_t41.ld']) fs.writeFileSync(path.join(core, stub), '');
  // endpoint0_transmit() and endpoint0_receive() hold the other four ENDPTPRIME read-modify-writes.
  fs.writeFileSync(path.join(core, 'usb.c'),
    '#include "debug/printf.h"\n' + STOCK_USB_C + '\tUSB1_ENDPTPRIME |= (1<<0);\n'.repeat(4));
  for (const file of USB_RX_CACHE_FILES) {
    const rxEvent = file === 'usb_audio.cpp' ? STOCK_AUDIO_RX_EVENT : STOCK_SERIAL_RX_EVENT;
    fs.writeFileSync(path.join(core, file), '#include "debug/printf.h"\n' + rxEvent);
  }
  fs.writeFileSync(path.join(core, 'interrupt.c'), STOCK_INTERRUPT_C);
  return dir;
}

const RESERVATION = /Reserving \d+K at 0x60760000/;

test('extensions are on by default for tr-plus, and only there', {
  skip: process.platform === 'win32' && 'needs /bin/echo as a stand-in for arduino-cli',
}, () => {
  const dir = stubSdk();
  const upTo = (...args) => spawnSync(process.execPath, [script,
    '--arduino-data', path.join(dir, 'sdk'), '--out', path.join(dir, 'out'),
    '--skip-minimal-build', '--skip-teensy-build', '--skip-extension-build', '--skip-combine',
    ...args], { encoding: 'utf8', timeout: 60_000, env: { ...process.env, ARDUINO_CLI: '/bin/echo' } });
  try {
    const plus = upTo('--target', 'tr-plus');
    assert.equal(plus.status, 0, plus.stderr);
    assert.match(plus.stdout, RESERVATION);

    const plusOptedOut = upTo('--target', 'tr-plus', '--no-extensions');
    assert.equal(plusOptedOut.status, 0, plusOptedOut.stderr);
    assert.doesNotMatch(plusOptedOut.stdout, RESERVATION);

    // Fab04FeatureCtl.h's own comment invites uncommenting #define Fab04_Features for a
    // manual Fab 0.4 build, and in that state `--target tr` is a contradiction the builder
    // refuses by design -- so this leg reads the refusal instead of asserting exit 0, or a
    // supported local edit turns into a failure of a test about something else. Either way
    // the claim this leg carries is the same one: a plain TR reserves no extension slot.
    const fab04Active = definesMacro(fs.readFileSync(
      path.join(repoRoot, 'Source/Teensy/MinimalBoot/Common/Fab04FeatureCtl.h'), 'utf8'), 'Fab04_Features');
    const plain = upTo('--target', 'tr');
    if (fab04Active) assert.match(plain.stderr, /Fab04_Features is #define'd/);
    else assert.equal(plain.status, 0, plain.stderr);
    assert.doesNotMatch(plain.stdout, RESERVATION);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test('the private core the firmware compiles against carries the USB register window and the PHI2 exit', {
  skip: process.platform === 'win32' && 'needs /bin/echo as a stand-in for arduino-cli',
}, () => {
  const dir = stubSdk();
  try {
    const run = spawnSync(process.execPath, [script, '--target', 'tr',
      '--arduino-data', path.join(dir, 'sdk'), '--out', path.join(dir, 'out'),
      '--skip-minimal-build', '--skip-teensy-build', '--skip-combine'],
      { encoding: 'utf8', timeout: 60_000, env: { ...process.env, ARDUINO_CLI: '/bin/echo' } });
    assert.equal(run.status, 0, run.stderr);
    const runRoot = run.stdout.match(/Private build root: (.+)/)?.[1];
    assert.ok(runRoot, run.stdout);
    const privateCore = path.join(runRoot, `Arduino15/packages/teensy/hardware/avr/${coreVersion}/cores/teensy4`);
    // usb_serial2.c and usb_seremu.c compile only into a standalone host given a --host-usb
    // type without the plain serial port, but they set USB1's GPTIMER registers all the same.
    for (const file of ['usb.c', 'usb_serial.c', 'usb_serial2.c', 'usb_seremu.c']) {
      const patched = fs.readFileSync(path.join(privateCore, file), 'utf8');
      assert.match(patched, /#define IMXRT_USB1 \(\*usb1_regs_in_phi2_window\(\)\)/, file);
      assert.doesNotMatch(patched, /USB1_ENDPTPRIME \|=/, file);
    }
    for (const file of USB_RX_CACHE_FILES) {
      assert.match(fs.readFileSync(path.join(privateCore, file), 'utf8'), /\tarm_dcache_delete\(rx_buffer/, file);
    }
    assert.match(fs.readFileSync(path.join(privateCore, 'interrupt.c'), 'utf8'), /asm volatile \("nop\.w":::"memory"\);/);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

// The other half of --no-extensions: the loaderless TR+ is a different image from the
// shipping one, so it gets a different filename. Nothing downstream can tell the two apart
// by content at a glance, which is why sharing a name let one be published as the other.
// The existence check runs before the first compile and names the exact path it would
// write, so it is the cheapest place to read the planned output name.
test('a --no-extensions TR+ writes its own filename, not the shipping one', {
  skip: process.platform === 'win32' && 'needs /bin/echo as a stand-in for arduino-cli',
}, () => {
  const version = fs.readFileSync(
    path.join(repoRoot, 'Source/Teensy/MinimalBoot/Common/Common_Defs.h'), 'utf8')
    .match(/^\s*#define\s+TRVersion\s+"([^"]+)"/m)?.[1];
  assert.ok(version, 'TRVersion not found in Common_Defs.h');
  const dir = stubSdk();
  const out = path.join(dir, 'out');
  fs.mkdirSync(out, { recursive: true });
  // No --skip-combine: that is what makes the script check the output path at all. GIT_DIR
  // pointing nowhere makes the tree count as clean, so the planned names are the shipping
  // ones whatever this checkout holds (a dirty tree would plan -dirty names).
  const attempt = () => spawnSync(process.execPath, [script,
    '--target', 'tr-plus', '--no-extensions',
    '--arduino-data', path.join(dir, 'sdk'), '--out', out,
    '--skip-minimal-build', '--skip-teensy-build'],
    { encoding: 'utf8', timeout: 60_000, env: { ...process.env, ARDUINO_CLI: '/bin/echo', GIT_DIR: path.join(dir, 'not-a-repo') } });
  try {
    // A shipping hex already sitting there is not this build's output, so it neither stops
    // the build nor gets overwritten by it.
    fs.writeFileSync(path.join(out, `TeensyROM+_${version}_full.hex`), '');
    assert.doesNotMatch(attempt().stderr, /already exists/);

    fs.writeFileSync(path.join(out, `TeensyROM+_${version}_noext_full.hex`), '');
    assert.match(attempt().stderr,
      new RegExp(`TeensyROM\\+_${version.replace(/\./g, '\\.')}_noext_full\\.hex already exists`));
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

// --host-sketch: the seam a third-party host is built through. Every case below is a
// refusal rather than a silent fallback, because the fallback is this repo's own host --
// a build that ignored the flag would ship the stock VM host under someone else's name
// and pass every other check in this file.
test('--host-sketch is refused where there is no extension slot to build into', () => {
  assert.match(build('--target', 'tr', '--host-sketch', 'Source/Teensy/ExampleHost').stderr,
    /--host-sketch needs --target tr-plus/);
  assert.match(build('--target', 'tr-plus', '--no-extensions',
    '--host-sketch', 'Source/Teensy/ExampleHost').stderr,
    /--host-sketch has nothing to build with --no-extensions/);
  assert.match(build('--target', 'tr-plus', '--skip-extension-build',
    '--host-sketch', 'Source/Teensy/ExampleHost').stderr,
    /--host-sketch and --skip-extension-build contradict each other/);
});

test('a host sketch directory that is not there is refused before anything is built', () => {
  const result = build('--target', 'tr-plus', '--host-sketch', 'Source/Teensy/NoSuchHost');
  assert.equal(result.status, 1);
  assert.match(result.stderr, /Host sketch directory not found:.*NoSuchHost/);
});

// The extension image is built last, so a host sketch checked where it is used is checked
// only after the minimal and main images have compiled -- minutes, for a typo. These runs
// therefore pass no --skip-*-build: the assertion is the refusal *and* that no compile was
// started, which is what fails if the checks drift back down to the overlay.
const NO_BUILD_STARTED = /\[(minimal|main|extension)\] Building/;

test('every way a host sketch can be wrong is refused before an image is compiled', {
  skip: process.platform === 'win32' && 'needs /bin/echo as a stand-in for arduino-cli',
}, () => {
  const dir = stubSdk();
  const sketch = path.join(dir, 'sketch');
  fs.mkdirSync(sketch, { recursive: true });
  const attempt = (target = sketch) => spawnSync(process.execPath, [script,
    '--target', 'tr-plus', '--arduino-data', path.join(dir, 'sdk'), '--out', path.join(dir, 'out'),
    '--host-sketch', target],
    { encoding: 'utf8', timeout: 60_000, env: { ...process.env, ARDUINO_CLI: '/bin/echo' } });
  const refused = (result, pattern) => {
    assert.equal(result.status, 1, result.stdout + result.stderr);
    assert.match(result.stderr, pattern);
    assert.doesNotMatch(result.stdout, NO_BUILD_STARTED);
  };
  try {
    // Arduino takes the sketch directory name from its entry point, so there must be one.
    refused(attempt(), /must hold exactly one \.ino .*found 0/);
    fs.writeFileSync(path.join(sketch, 'One.ino'), '');
    fs.writeFileSync(path.join(sketch, 'Two.ino'), '');
    refused(attempt(), /must hold exactly one \.ino .*found 2/);
    fs.rmSync(path.join(sketch, 'Two.ino'));

    // A path that exists but is not a directory used to reach readdirSync and come back as
    // an ENOTDIR stack trace, which is a crash report rather than a refusal.
    refused(attempt(path.join(sketch, 'One.ino')), /Host sketch is not a directory/);

    // A subdirectory is refused, not skipped. The overlay copies files and does not
    // descend, so a src/ passed over silently builds a host without the caller's code --
    // and where the subdirectory shadows one of MinimalBoot's own, builds cleanly.
    fs.mkdirSync(path.join(sketch, 'src'));
    fs.writeFileSync(path.join(sketch, 'src/lib.cpp'), '');
    refused(attempt(), /may hold only files: the overlay does not descend into src/);
    fs.rmSync(path.join(sketch, 'src'), { recursive: true });

    // A symlink to a directory is the same hole wearing a different hat; a dangling one
    // cannot be copied at all. Both land in the same refusal rather than in a stat throw.
    const elsewhere = path.join(dir, 'elsewhere');
    fs.mkdirSync(elsewhere);
    fs.symlinkSync(elsewhere, path.join(sketch, 'linked'));
    refused(attempt(), /may hold only files: the overlay does not descend into linked/);
    fs.rmSync(path.join(sketch, 'linked'));
    fs.symlinkSync(path.join(dir, 'gone'), path.join(sketch, 'dangling'));
    refused(attempt(), /may hold only files: the overlay does not descend into dangling/);
    fs.rmSync(path.join(sketch, 'dangling'));

    // A hidden directory is not a source directory -- arduino-cli compiles nothing in one --
    // and a host kept in its own repository has .git/ at its root. Passed over, so the run
    // gets past every refusal above: the private build root is made only after them.
    fs.mkdirSync(path.join(sketch, '.git'));
    const hidden = attempt();
    assert.doesNotMatch(hidden.stderr, /may hold only files/);
    assert.match(hidden.stdout, /Private build root:/);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

// `npm run <script> -- --host-sketch <mine>` appends the caller's argument after the one
// package.json already passes, and reading an option with indexOf() took the first. So the
// override lost silently and build:example-host built Source/Teensy/ExampleHost under the
// caller's name -- the stock-host-under-your-name failure the refusals above exist for,
// arriving through the documented way to run the build.
test('an option given twice is refused rather than resolved to one of them', () => {
  const twice = build('--target', 'tr-plus',
    '--host-sketch', 'Source/Teensy/ExampleHost', '--host-sketch', 'Source/Teensy/MyHost');
  assert.equal(twice.status, 1);
  assert.match(twice.stderr, /--host-sketch given more than once/);
  // Named for the shape that produces it, because that is where a caller meets it.
  assert.match(twice.stderr, /npm run/);
  // Not special to --host-sketch: the same first-wins read served every option here.
  assert.match(build('--target', 'tr-plus', '--target', 'tr').stderr,
    /--target given more than once/);
  assert.match(build('--target', 'tr-plus', '--out', 'a', '--out', 'b').stderr,
    /--out given more than once/);
  // A repeated *flag* carries no value to lose, so it is left idempotent and still reaches
  // the refusal it was always going to reach, rather than being caught by the check above.
  assert.match(build('--target', 'tr', '--with-extensions', '--with-extensions').stderr,
    /--with-extensions no longer exists/);
});

// A --host-sketch build is a host and nothing else. Building the minimal and main images
// around it would produce the stock firmware byte for byte under a name that pairs it with
// someone else's host -- the fork-and-ship shape this build no longer offers. The names are
// read off the refusal, which prints each planned output before anything is copied or
// compiled: the host package in the way is refused by its own name, and a firmware hex
// already sitting there is not this build's to overwrite or to be stopped by.
test('a --host-sketch build plans its host package and no firmware hex', () => {
  const dir = stubSdk();
  const out = path.join(dir, 'out');
  fs.mkdirSync(out, { recursive: true });
  // GIT_DIR pointing nowhere: a clean tree, so the names are the shipping ones (see above).
  const attempt = () => spawnSync(process.execPath, [script, '--target', 'tr-plus',
    '--arduino-data', path.join(dir, 'sdk'), '--out', out,
    '--host-sketch', path.join(repoRoot, 'Source/Teensy/ExampleHost')],
    { encoding: 'utf8', timeout: 20_000, env: { ...process.env, GIT_DIR: path.join(dir, 'not-a-repo') } });
  try {
    fs.writeFileSync(path.join(out, `TeensyROM+_${trVersion}_full.hex`), '');
    fs.writeFileSync(path.join(out, `TeensyROM+_${trVersion}_ExampleHost_full.hex`), '');
    fs.writeFileSync(path.join(out, `TeensyROM+_${trVersion}_ExampleHost.TRH`), '');
    const result = attempt();
    assert.equal(result.status, 1, result.stdout + result.stderr);
    assert.match(result.stderr, /TeensyROM\+_.*_ExampleHost\.TRH already exists/);
    assert.doesNotMatch(result.stderr, /_full\.hex already exists/);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

// The half of that the output names cannot show: that the two firmware images are not
// compiled either. /bin/echo stands in for arduino-cli, so the first image the run starts is
// the last -- its --show-properties answer has no build.flags.defs in it -- and the stub
// core carries the two anchors the USB_DISABLED patches need to get that far.
test('a --host-sketch build compiles the host and neither firmware image', {
  skip: process.platform === 'win32' && 'needs /bin/echo as a stand-in for arduino-cli',
}, () => {
  const dir = stubSdk();
  const core = path.join(dir, `sdk/packages/teensy/hardware/avr/${coreVersion}/cores/teensy4`);
  fs.writeFileSync(path.join(core, 'yield.cpp'), 'if (Serial.available()) serialEvent();\n');
  fs.writeFileSync(path.join(core, 'startup.c'), '{\n\t\tusb_isr();\n}\n');
  try {
    const result = spawnSync(process.execPath, [script, '--target', 'tr-plus',
      '--arduino-data', path.join(dir, 'sdk'), '--out', path.join(dir, 'out'),
      '--host-sketch', path.join(repoRoot, 'Source/Teensy/ExampleHost')],
      { encoding: 'utf8', timeout: 60_000, env: { ...process.env, ARDUINO_CLI: '/bin/echo' } });
    assert.equal(result.status, 1, result.stdout + result.stderr);
    assert.match(result.stdout, /\[extension\] Building/);
    assert.doesNotMatch(result.stdout, /\[(minimal|main)\] Building/);
    assert.match(result.stderr, /build\.flags\.defs/);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

// What the profile changes reaches the compile: the stub answers --show-properties with a
// defs line, so the run gets as far as the extension compile, echoes its arguments into the
// kept build root's log, and stops at the missing hex. The linker script it wrote, and the
// USBHost_t36 wrappers staged into the host sketch, are there too.
test('a standalone host compiles with its own USB type, its define and the stock heap', {
  skip: process.platform === 'win32' && 'needs a shell script as a stand-in for arduino-cli',
}, () => {
  const dir = stubSdk();
  const core = path.join(dir, `sdk/packages/teensy/hardware/avr/${coreVersion}/cores/teensy4`);
  fs.writeFileSync(path.join(core, 'yield.cpp'), 'if (Serial.available()) serialEvent();\n');
  fs.writeFileSync(path.join(core, 'startup.c'), '{\n\t\tusb_isr();\n}\n');
  const cli = path.join(dir, 'arduino-cli');
  fs.writeFileSync(cli, '#!/bin/sh\necho "$@"\necho build.flags.defs=-DSTUB\n', { mode: 0o755 });
  const compile = (out, ...args) => {
    const result = spawnSync(process.execPath, [script, '--target', 'tr-plus',
      '--arduino-data', path.join(dir, 'sdk'), '--out', out,
      '--host-sketch', path.join(repoRoot, 'Source/Teensy/ExampleHost'), ...args],
      { encoding: 'utf8', timeout: 60_000, env: { ...process.env, ARDUINO_CLI: cli } });
    assert.equal(result.status, 1, result.stdout + result.stderr);
    assert.match(result.stderr, /Hex file not found/);
    const runRoot = path.join(out, fs.readdirSync(out).find((name) => name.startsWith('run-')));
    const log = fs.readFileSync(path.join(runRoot, 'extension.log'), 'utf8');
    const ld = fs.readFileSync(path.join(runRoot, `Arduino15/packages/teensy/hardware/avr/${coreVersion}/cores/teensy4/imxrt1062_t41.ld`), 'utf8');
    const wrappers = path.join(runRoot, 'host/ExampleHost/src/USBHost_t36');
    const usbHost = fs.existsSync(wrappers) ? fs.readdirSync(wrappers).sort() : [];
    return { log, ld, usbHost };
  };
  try {
    const stock = compile(path.join(dir, 'stock'));
    assert.match(stock.log, /usb=serial,/);
    assert.match(stock.log, /build\.usbtype=USB_DISABLED/);
    assert.match(stock.log, /-DVM_HOST_PROFILE/);
    assert.doesNotMatch(stock.log, /VM_HOST_STANDALONE/);
    assert.match(stock.ld, /Host globals overlap the guest RAM2 arena/);
    assert.deepEqual(stock.usbHost, []);

    const quiet = compile(path.join(dir, 'quiet'), '--host-profile', 'standalone');
    assert.match(quiet.log, /build\.usbtype=USB_DISABLED/);
    assert.match(quiet.log, /-DVM_HOST_PROFILE -DVM_HOST_STANDALONE/);
    assert.deepEqual(quiet.usbHost, []);

    const midi = compile(path.join(dir, 'midi'), '--host-profile', 'standalone', '--host-usb', 'serialmidi');
    assert.match(midi.log, /usb=serialmidi,/);
    assert.doesNotMatch(midi.log, /build\.usbtype/);
    assert.match(midi.log, /-DVM_HOST_PROFILE -DVM_HOST_STANDALONE/);
    assert.match(midi.ld, /_heap_end = ORIGIN\(RAM\) \+ LENGTH\(RAM\);/);
    assert.doesNotMatch(midi.ld, /guest RAM2 arena|module DTCM window/);
    assert.deepEqual(midi.usbHost, []);

    const usbHost = compile(path.join(dir, 'usbhost'), '--host-profile', 'standalone', '--host-usbhost');
    assert.match(usbHost.log, /build\.usbtype=USB_DISABLED/);
    assert.deepEqual(usbHost.usbHost,
      fs.readdirSync(path.join(repoRoot, 'Source/Teensy/MinimalBoot/StandaloneHost/src/USBHost_t36')).sort());
    assert.doesNotMatch(usbHost.log, /USBHOST_ISO_OUT/);

    const iso = compile(path.join(dir, 'iso'), '--host-profile', 'standalone', '--host-usbhost', '--host-usbhost-iso');
    assert.match(iso.log, /-DUSBHOST_ISO_OUT/);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

// The stock host rides beside the shipping hex rather than inside it, under the name of the
// sketch it was built from. Both outputs are checked before the first compile, so each is
// refused by its own name; a build that skips the host plans no package and is not stopped
// by one, and gets as far as the next refusal instead.
test('a tr-plus build plans the stock host as its own .TRH beside the hex', {
  skip: process.platform === 'win32' && 'needs /bin/echo as a stand-in for arduino-cli',
}, () => {
  const dir = stubSdk();
  const out = path.join(dir, 'out');
  fs.mkdirSync(out, { recursive: true });
  const attempt = (...args) => spawnSync(process.execPath, [script, '--target', 'tr-plus',
    '--arduino-data', path.join(dir, 'sdk'), '--out', out, ...args],
    { encoding: 'utf8', timeout: 60_000, env: { ...process.env, ARDUINO_CLI: '/bin/echo', GIT_DIR: path.join(dir, 'not-a-repo') } });
  const hex = path.join(out, `TeensyROM+_${trVersion}_full.hex`);
  const host = path.join(out, `TeensyROM+_${trVersion}_VMBoot.TRH`);
  try {
    fs.writeFileSync(hex, '');
    let result = attempt();
    assert.equal(result.status, 1, result.stdout + result.stderr);
    assert.match(result.stderr, /TeensyROM\+_.*_full\.hex already exists/);
    fs.rmSync(hex);

    fs.writeFileSync(host, '');
    result = attempt();
    assert.equal(result.status, 1, result.stdout + result.stderr);
    assert.match(result.stderr, /TeensyROM\+_.*_VMBoot\.TRH already exists/);

    result = attempt('--skip-extension-build', '--skip-minimal-build');
    assert.equal(result.status, 1, result.stdout + result.stderr);
    assert.match(result.stderr, /Combining requires both firmware images/);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

// Skipping a firmware image without --skip-combine can never produce the hex, and the host
// is packaged after the combine. Refused before the first compile, rather than after minutes
// of compiling a host that is then thrown away; the refusal names the way to get just that.
test('a combine that cannot happen is refused before anything compiles', {
  skip: process.platform === 'win32' && 'needs /bin/echo as a stand-in for arduino-cli',
}, () => {
  const dir = stubSdk();
  try {
    for (const skip of ['--skip-minimal-build', '--skip-teensy-build']) {
      const result = spawnSync(process.execPath, [script, '--target', 'tr-plus',
        '--arduino-data', path.join(dir, 'sdk'), '--out', path.join(dir, 'out'), skip],
        { encoding: 'utf8', timeout: 60_000, env: { ...process.env, ARDUINO_CLI: '/bin/echo' } });
      assert.equal(result.status, 1, result.stdout + result.stderr);
      assert.match(result.stderr, /Combining requires both firmware images/);
      assert.match(result.stderr, /--host-sketch Source\/Teensy\/VMBoot/);
      assert.doesNotMatch(result.stdout, NO_BUILD_STARTED);
    }
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

// The two images' USB types are picked in two separate FQBNs, and nothing at compile
// time ties them together: MinimalBoot.ino's #error only says minimal is Serial + MIDI.
// If they drift apart, a board changes USB identity every time it passes through minimal.
test('the minimal and main images are built as the same USB type', () => {
  const source = fs.readFileSync(script, 'utf8');
  const usbType = (image) =>
    source.match(new RegExp(`build\\('${image}', \\{[^}]*?fqbn: '[^']*\\busb=(\\w+)`))?.[1];
  assert.equal(usbType('minimal'), 'serialmidi');
  assert.equal(usbType('main'), 'serialmidi');
  // build.usbtype overrides both with the keyboard type, from the one variable
  const override = (image) =>
    source.match(new RegExp(`build\\('${image}', \\{[^}]*?usbType: (\\w+)`))?.[1];
  assert.equal(override('minimal'), 'firmwareUsbType');
  assert.equal(override('main'), 'firmwareUsbType');
});

// The example host is documentation that compiles, so the four contract points it is
// meant to demonstrate are asserted here rather than left to a reader to notice.
test('the example host carries the four things a host owes', () => {
  // Comments blanked, because the file explains the VM_BOOT_EXECUTE_MIN trap in prose and
  // the assertion below is about what the code does, not about what it talks about.
  const ino = readSource(path.join(repoRoot, 'Source/Teensy/ExampleHost/ExampleHost.ino'));
  // 1. The descriptor, read out of flash by the main image without booting the host.
  assert.match(ino, /section\("\.vmhostid"\)/);
  assert.match(ino, /VmHostId vmHostId = \{ VM_HOSTID_MAGIC, VM_ABI/);
  // 2. The marker, which is what authorizes a run. Testing the boot indicator instead is
  // the trap: minimal has already replaced VM_BOOT_EXECUTE_MIN by the time a host sees it,
  // so that test never passes, every launch falls through to the main app, and from the
  // C64 that is indistinguishable from a host that failed.
  assert.match(ino, /strcmp\(marker, VM_HOST_MARKER\)/);
  assert.doesNotMatch(ino, /VM_BOOT_EXECUTE_MIN/);
  // 3. The record the main image collects on the way back up, and 4. the boot indicator
  // corrected before the reset that reads it.
  assert.match(ino, /VmFail::set\(code, detail\)/);
  assert.match(ino, /EEPROM\.write\(VM_EEP_BOOTIND_ADDR, VM_BOOT_FROM_MIN\)/);
});

// A --tag names the build on the version string and in the output names, within what the
// C64 banner row can hold. The refusals and the planned names come before anything is
// copied or compiled, so a stub SDK is enough; GIT_DIR pointing nowhere makes the tree
// count as clean, so the names are the same whatever this checkout holds.
test('a --tag names the build, and is refused when the banner row cannot hold it', {
  skip: process.platform === 'win32' && 'needs /bin/echo as a stand-in for arduino-cli',
}, () => {
  const dir = stubSdk();
  const out = path.join(dir, 'out');
  fs.mkdirSync(out, { recursive: true });
  const attempt = (...args) => spawnSync(process.execPath, [script, '--target', 'tr-plus',
    '--arduino-data', path.join(dir, 'sdk'), '--out', out,
    '--skip-minimal-build', '--skip-teensy-build', ...args],
    { encoding: 'utf8', timeout: 60_000, env: { ...process.env, ARDUINO_CLI: '/bin/echo', GIT_DIR: path.join(dir, 'not-a-repo') } });
  try {
    assert.match(attempt('--tag', 'a b').stderr, /may only use letters, digits/);
    assert.match(attempt('--tag', 'with_underscore').stderr, /may only use letters, digits/);
    assert.match(attempt('--tag', '').stderr, /--tag is empty/);
    const limit = 40 - `TeensyROM+ v${trVersion}`.length - 1;
    assert.match(attempt('--tag', 'a'.repeat(limit + 1)).stderr,
      new RegExp(`is ${limit + 1} characters; ${limit} is the most that fits`));

    // A release hex in the way is not this build's; the tagged one is.
    fs.writeFileSync(path.join(out, `TeensyROM+_${trVersion}_full.hex`), '');
    assert.doesNotMatch(attempt('--tag', 'pr65').stderr, /already exists/);
    fs.writeFileSync(path.join(out, `TeensyROM+_${trVersion}-pr65_full.hex`), '');
    assert.match(attempt('--tag', 'pr65').stderr, /-pr65_full\.hex already exists/);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
