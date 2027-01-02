// SPDX-License-Identifier: MIT
//
// Node port of Source/Teensy/tools/Build-DualBoot.ps1. Builds the dual-boot TeensyROM
// image (MinimalBoot at 0x60000000 + the main image at 0x60060000, combined into one hex)
// for one of two release targets. For --target tr-plus it also builds the stock extension
// host and packages it as a .TRH beside the hex, never inside it: a host is something a
// user installs onto a board, not part of the firmware a board ships with.
//
//   --target tr        plain TeensyROM (Fab 0.2/0.3). No extension loader: it needs the
//                       full DMA only Fab 0.4 has.
//   --target tr-plus   TeensyROM+ (Fab 0.4), with the extension loader. Always includes MPE
//                       once MPE is on main; until then this builds today's TR+ image under
//                       today's name.
//
// Unlike Build-DualBoot.ps1, this never touches the installed Teensy core: the boot/linker
// file swap happens in a private copy made fresh for this run, so nothing about your
// toolchain changes because you ran a build. See the "installed core unchanged" check below.
//
// The original script's two Read-Host prompts become flags, so a non-interactive run fails
// fast instead of hanging:
//   --yes    confirm disabling an active Fab04_Features #define when building --target tr
//   --force  overwrite an existing output file
//   --keep-work  keep the private build root (a full copy of the Teensy core, plus logs and
//            symbol files, ~400 MB) after a successful build. By default it is removed; a
//            failed build always keeps it, since its logs are what explain the failure, and so
//            does --skip-combine, whose per-image results exist only there.
//   --no-extensions  build a TR+ without the extension loader: the two images it carried
//            before the loader existed, from the stock linker scripts. It lands under
//            TeensyROM+_<ver>_noext_full.hex, not the shipping name. Refused on --target
//            tr, which never carries the loader.
//   --host-sketch <dir>  build a different program for the extension slot, and only that.
//            The directory holds exactly one .ino plus whatever else it needs, files only
//            -- no subdirectories, though hidden entries such as .git/ are passed over; those files are overlaid onto the MinimalBoot sketch,
//            which is how the stock host is built too. This is the supported seam for a
//            third-party extension host -- see docs/Architecture/Extension-Hosts.md.
//            It writes TeensyROM+_<ver>_<dir>.TRH and no firmware hex: the minimal and
//            main images are not built, because a host is installed onto a board running
//            the stock firmware rather than shipped inside a firmware of its own.
//            Packaging is the step after the combine, so with --skip-combine it builds
//            the host image into the kept build root and writes no .TRH.
//   --host-code-kib 64|96  with --host-sketch only: how much ITCM the host's code may
//            fill. The default, 64, is what the stock host is linked at. 96 lets a
//            third-party host's code grow up to the module window at 0x18000.
//   --host-profile modules|standalone  with --host-sketch only. The default, modules, is
//            the memory map a host that loads modules needs. standalone is for a host that
//            loads none: it owns RAM2 and the module DTCM window, gets the stock heap in
//            RAM2, and is built with VM_HOST_STANDALONE.
//   --host-usb <type>  with --host-profile standalone only: the teensy41 usb= menu choice
//            the host enumerates as, such as serialmidi. Without it the host has no USB
//            device port.
//   --host-bus-snoop  with --host-sketch only: isrPHI2 calls the host's fBusSnoopLate every
//            cycle, for a host that watches writes no select line covers
//            (Common/WriteSnoop.h). Opt-in because it lengthens the ISR.
//   --host-usbhost  with --host-profile standalone only: compiles the vendored USBHost_t36
//            (MinimalBoot/StandaloneHost/src) into the host, for one that drives devices on
//            the USB host port. Opt-in because the library takes ITCM even when unused.
//   --tag <name>  a special build. The name goes on the version string in every image
//            ("TeensyROM+ v0.9-pr65" on the C64 banner and in the serial version reply) and
//            into the output names (TeensyROM+_0.9-pr65_full.hex). Letters, digits, '.'
//            and '-', up to what keeps the version inside the C64's 40-column banner row
//            (24 characters for v0.9 on a TR+; a refusal says the limit). A tag long enough
//            to crowd out a page's word (" Settings" and the like) makes that page show the
//            version alone, which the build notes. lib/build-tag.mjs holds the rules.
//   A tree with uncommitted edits to the image sources needs no flag: its version string
//   ends in '*', its output names in -dirty, and its build date is the build's own time
//   rather than the commit's (see "Build date" below). A release build, from a clean tree
//   with no --tag, is unchanged by any of this.
//
// --ccache routes compiles through ccache (which must be on PATH; not supported on Windows).
// Two things that only matter with it on: the build root is a fixed run-ccache-<target>
// directory, cleared each run, because the compiler's working directory and -I paths are
// part of ccache's key (-g is on) and a fresh mkdtemp name would miss every time; and
// pinning SOURCE_DATE_EPOCH to the commit (below) is what lets the __DATE__/__TIME__ files
// hit at all, until the next commit (a dirty tree is stamped with its own time, so those
// files miss until it is committed).
//
// The final combine step uses lib/legacy-hex-combine.mjs, a literal port of
// HexCombineUtil/HexCombine.exe's algorithm (its source was recovered 2026-09-13). That
// port, and this build overall, has been verified end to end: flashed to a real Teensy in a
// C128 and confirmed booting to the TeensyROM menu, for both --target tr and --target
// tr-plus. This is ahead of the original plan, which kept HexCombine.exe itself (and a
// Windows runner) for Phase 1 and left the port for Phase 4 pending a byte-for-byte
// comparison; the .exe's actual source made that comparison possible now instead. The ACME
// / C64 side is still ported in a later phase.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { resolveArduinoCli, defaultArduinoDataDir, defaultArduinoUserDir } from './lib/toolchain.mjs';
import { checkFlashHeadroom, formatFlashHeadroom } from './lib/flash-headroom.mjs';
import { legacyCombineHex } from './lib/legacy-hex-combine.mjs';
import { scanArgs } from './lib/cli-args.mjs';
import { DIRTY_PATHSPEC, ROW_WIDTH, dirtyFromStatus, chooseEpoch, validateTag, bannerSuffix, fileSuffix,
         suffixDefine, versionBase, pagesWithoutWord } from './lib/build-tag.mjs';
import { definesMacro } from './lib/source-text.mjs';
import { patchUsbIrqMasking } from './lib/usb-irq-mask.mjs';
import { USB_KEYBOARD_PATCHES, USB_KEYBOARD_TYPE } from './lib/usb-keyboard.mjs';
import { patchUsbRegisterWindow, USB_REGISTER_WINDOW_FILES } from './lib/usb-register-window.mjs';
import { patchUsbRxCache, USB_RX_CACHE_FILES } from './lib/usb-rx-cache.mjs';
import { patchGpioIrqExit, dispatcherBarriers, GPIO_DISPATCHER } from './lib/gpio-irq-exit.mjs';
import { heavyLibcLinked } from './lib/heavy-libc.mjs';
import { masksInFlash, FLASH_START, FLASH_END } from './lib/flash-masks.mjs';
import { combineHex, FLASH_BASE, MAIN_BASE, VM_BASE } from './lib/hex.mjs';
import { buildHostPackage, parseHostPackage, hostDescriptor, hostNameForDisplay, describeCodeFloor,
         HOST_SLOT_BYTES } from './lib/extension.mjs';
import { hostImageFromHex } from './build-host-package.mjs';
import {
  minimalLinkerScript, mainLinkerScript, extensionLinkerScript, extensionBootdata, flashResidentLibraryAround, VM_EXTENSIONS_DEFINE,
  patchStartupForUsbDisabled, patchYieldForUsbDisabled, flashBudget, HOST_CODE_KIB, DEFAULT_HOST_CODE_KIB,
  HOST_PROFILES, DEFAULT_HOST_PROFILE, HOST_USB_TYPES,
} from './lib/extension-image.mjs';

const TEENSY_CORE_VERSION = '1.61.0';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
// Extensions are on by default for --target tr-plus, so an argument this script does not
// recognise cannot be ignored: a misspelled opt-out (--no-extension, --noextensions,
// --no_extensions, -no-extensions) would otherwise ship the loader in an image the caller
// asked to build without it. Anything not in these two sets is a refusal.
//
// The scan itself now lives in tools/lib/cli-args.mjs, because the rule was needed in the
// other two build scripts and neither had it -- `npm run build:hello -- --id OTHER` built
// HELLO and exited 0 for the same first-wins reason this scan was written to stop. That
// file carries the reasoning; this one just says which arguments it takes.
const { option, flag } = scanArgs(process.argv.slice(2), {
  options: ['--target', '--out', '--arduino-data', '--arduino-user', '--host-sketch', '--host-code-kib',
    '--host-profile', '--host-usb', '--tag'],
  flags: [
    '--yes', '--force', '--keep-work', '--skip-teensy-build', '--skip-minimal-build',
    '--skip-combine', '--skip-extension-build', '--no-extensions', '--with-extensions', '--ccache',
    '--host-usbhost', '--host-bus-snoop',
  ],
});

const target = option('--target', null);
if (!['tr', 'tr-plus'].includes(target)) {
  throw new Error('Use --target tr or --target tr-plus');
}
const fab04Features = target === 'tr-plus';
const tag = option('--tag', null);
const yes = flag('--yes');
const force = flag('--force');
const keepWork = flag('--keep-work');
const skipTeensyBuild = flag('--skip-teensy-build');
const skipMinimalBuild = flag('--skip-minimal-build');
const skipCombine = flag('--skip-combine');
// Extensions ride with the Fab 0.4 feature set rather than a flag of their own. The
// install path blanks the screen through the full DMA Fab04_FullDMACapable gates, so a
// fab 0.2/0.3 extensions build would leave the VIC painting a frozen menu for the whole
// erase. --no-extensions builds exactly the two images the TR+ carried before, from the
// stock linker scripts, and nothing below runs.
// Both branches open with "no longer exists" on purpose: the flag is refused on every
// target now, so a --target tr message that only said "needs --target tr-plus" would be
// routing the caller to a second refusal.
if (flag('--with-extensions')) {
  throw new Error(fab04Features
    ? '--with-extensions no longer exists: --target tr-plus builds the extension loader by ' +
      'default. Drop the flag, or pass --no-extensions to build a TR+ without the loader.'
    : '--with-extensions no longer exists, and a plain TR could not carry the loader anyway: ' +
      'it requires the Fab 0.4 full DMA a plain TR does not have. Drop the flag; ' +
      '--target tr-plus builds the loader by default.');
}
// Refused rather than ignored on a plain TR, for the same reason --host-sketch is below:
// a flag that silently does nothing tells the caller it opted out of something that was
// never there, and the next such flag they reach for may not be harmless.
if (!fab04Features && flag('--no-extensions')) {
  throw new Error('--no-extensions needs --target tr-plus: a plain TR never carries the ' +
    'extension loader, so there is nothing to opt out of');
}
const withExtensions = fab04Features && !flag('--no-extensions');
const skipExtensionBuild = flag('--skip-extension-build');

// Which program goes in the extension slot. The default is this repo's own host;
// a third-party host is the same build with its sketch directory swapped in, which
// is the whole of the mechanism (docs/Architecture/Extension-Hosts.md). Refused
// where the extension image is not built at all, rather than ignored: a flag that
// silently does nothing here ships the stock host under the caller's own name.
const hostSketchOption = option('--host-sketch', null);
const hostCodeOption = option('--host-code-kib', null);
if (hostCodeOption !== null && hostSketchOption === null) {
  throw new Error('--host-code-kib requires an explicit --host-sketch');
}
if (hostCodeOption !== null && !HOST_CODE_KIB.map(String).includes(hostCodeOption)) {
  throw new Error('--host-code-kib must be 64 or 96');
}
const hostCodeKiB = hostCodeOption === null ? DEFAULT_HOST_CODE_KIB : Number(hostCodeOption);
const hostProfile = option('--host-profile', DEFAULT_HOST_PROFILE);
if (hostProfile !== DEFAULT_HOST_PROFILE && hostSketchOption === null) {
  throw new Error('--host-profile requires an explicit --host-sketch: the stock host loads modules');
}
if (!HOST_PROFILES.includes(hostProfile)) {
  throw new Error(`--host-profile must be one of ${HOST_PROFILES.join(', ')}`);
}
const hostUsb = option('--host-usb', null);
if (hostUsb !== null && hostProfile !== 'standalone') {
  throw new Error('--host-usb requires --host-profile standalone');
}
if (hostUsb !== null && !HOST_USB_TYPES.includes(hostUsb)) {
  throw new Error(`--host-usb must be one of ${HOST_USB_TYPES.join(', ')}`);
}
const hostUsbHost = flag('--host-usbhost');
if (hostUsbHost && hostProfile !== 'standalone') {
  throw new Error('--host-usbhost requires --host-profile standalone');
}
const hostBusSnoop = flag('--host-bus-snoop');
if (hostBusSnoop && hostSketchOption === null) {
  throw new Error('--host-bus-snoop requires an explicit --host-sketch');
}
const standaloneHost = hostProfile === 'standalone';
if (hostSketchOption !== null && !withExtensions) {
  throw new Error(fab04Features
    ? '--host-sketch has nothing to build with --no-extensions'
    : '--host-sketch needs --target tr-plus: a plain TR reserves no extension slot');
}
if (hostSketchOption !== null && skipExtensionBuild) {
  throw new Error('--host-sketch and --skip-extension-build contradict each other');
}
const stockHostSketch = path.join(root, 'Source/Teensy/VMBoot');
const hostSketch = path.resolve(hostSketchOption ?? stockHostSketch);
const stockHost = path.relative(stockHostSketch, hostSketch) === '';
if (standaloneHost && stockHost) {
  throw new Error('--host-profile standalone cannot build the stock host: it loads modules into the memory that profile gives away');
}
// A third-party host is built on its own. The firmware around it would be the stock one,
// byte for byte, so building it again here only produces a second copy of the release hex
// under a name that suggests the two belong together.
const hostOnly = hostSketchOption !== null;
// Minimal and main both, so a board passing through minimal stays one USB device
const firmwareUsbType = USB_KEYBOARD_TYPE;
// The overlay is read here rather than where it is used, because the extension image is
// built last: a host sketch that is a file, or holds no .ino or two, was otherwise refused
// only after the minimal and main images had compiled, and a path that was not a directory
// arrived as a raw ENOTDIR stack rather than as a refusal. Everything wrong with
// --host-sketch now costs a process spawn, which is what the "not found" case already cost.
let hostOverlay = [], hostEntryIno = null;
if (withExtensions && !skipExtensionBuild) {
  if (!fs.existsSync(hostSketch)) {
    throw new Error(`Host sketch directory not found: ${hostSketch}`);
  }
  // Checked by name, because readdirSync on a file answers with an ENOTDIR stack trace --
  // a crash report where this file's every other bad argument gets a sentence.
  if (!fs.statSync(hostSketch).isDirectory()) {
    throw new Error(`Host sketch is not a directory: ${hostSketch}`);
  }
  // Classified by stat rather than by dirent, so a symlink to a file still reads as the
  // file it points at -- copyFileSync follows it too. A symlink to a directory, and one
  // pointing at nothing, both land in notFiles and are refused with everything else.
  // Hidden entries are left out before any of that: arduino-cli compiles none of them, so
  // passing over one drops no source, and a host kept in its own repository has a .git/
  // at its root that would otherwise refuse every build of it.
  const entries = fs.readdirSync(hostSketch).filter((name) => !name.startsWith('.')).map((name) => {
    let stats = null;
    try { stats = fs.statSync(path.join(hostSketch, name)); } catch { /* dangling symlink */ }
    return { name, file: stats !== null && stats.isFile() };
  });
  // Refused rather than skipped. The overlay copies files, so a host keeping sources in a
  // subdirectory -- src/, which is an ordinary Arduino sketch layout -- would otherwise
  // build without them: either a link error blaming something else, or, for a
  // subdirectory shadowing one of MinimalBoot's own, a clean build of the wrong program
  // shipped under the caller's name. Silent is the one thing it must not be.
  const notFiles = entries.filter((e) => !e.file).map((e) => e.name);
  if (notFiles.length) {
    throw new Error(`${hostSketch} may hold only files: the overlay does not descend into ` +
      `${notFiles.join(', ')}. Move those sources up beside the .ino.`);
  }
  hostOverlay = entries.map((e) => e.name);
  const inos = hostOverlay.filter((f) => f.endsWith('.ino'));
  if (inos.length !== 1) {
    throw new Error(`${hostSketch} must hold exactly one .ino (the sketch entry point), found ${inos.length}`);
  }
  hostEntryIno = inos[0];
}

const useCcache = flag('--ccache');
if (useCcache && process.platform === 'win32') {
  throw new Error('--ccache is not supported on Windows');
}
const outDir = path.resolve(option('--out', path.join(root, 'build', 'firmware')));

const sdk = path.resolve(option('--arduino-data', defaultArduinoDataDir()));
const arduinoUser = path.resolve(option('--arduino-user', defaultArduinoUserDir()));

const read = (p) => fs.readFileSync(p, 'utf8');
const write = (p, contents) => {
  fs.mkdirSync(path.dirname(p), { recursive: true });
  fs.writeFileSync(p, contents);
};
const sha256 = (buf) => crypto.createHash('sha256').update(buf).digest('hex');

function run(exe, argv, env) {
  const result = spawnSync(exe, argv, { cwd: root, env, encoding: 'utf8', windowsHide: true, maxBuffer: 48 * 1024 * 1024 });
  if (result.error || result.status) {
    throw new Error(`${exe} ${argv.join(' ')} failed\n${result.error ?? ''}\n${(result.stdout ?? '') + (result.stderr ?? '')}`.slice(-16000));
  }
  return (result.stdout ?? '') + (result.stderr ?? '');
}

// --- Build date: GCC takes __DATE__/__TIME__ from SOURCE_DATE_EPOCH (formatted in UTC).
// A clean tree is stamped with the HEAD commit's time: rebuilding a commit reproduces its
// hex, and the date says which commit it came from. A tree with uncommitted edits to the
// image sources (DIRTY_PATHSPEC in lib/build-tag.mjs says which paths count) is stamped
// with its own time, and its version string ends in '*': the commit's date would name an
// image this is not. A SOURCE_DATE_EPOCH already in the environment wins, per the
// reproducible-builds convention; outside a git checkout the tree counts as clean and the
// date is now, and a checkout git cannot read (any other git status failure) is marked
// dirty, since it cannot be shown clean. ---
const gitStatus = spawnSync('git', ['status', '--porcelain', '--untracked-files=no', ...DIRTY_PATHSPEC],
  { cwd: root, encoding: 'utf8', windowsHide: true });
const { dirty, files: dirtyFiles, problem: statusProblem } = dirtyFromStatus(gitStatus);
if (statusProblem) console.warn(`WARNING: git status failed (${statusProblem}); the tree cannot be shown clean, so this build is marked dirty`);
else if (dirty) console.log(`Uncommitted changes to the image sources; this build is marked dirty:\n  ${dirtyFiles.join('\n  ')}`);
const gitLog = spawnSync('git', ['log', '-1', '--format=%ct'], { cwd: root, encoding: 'utf8', windowsHide: true });
const { epoch: SOURCE_DATE_EPOCH, source: epochSource } = chooseEpoch({
  envEpoch: process.env.SOURCE_DATE_EPOCH,
  commitTime: gitLog.status === 0 ? gitLog.stdout.trim() : '',
  dirty,
  now: Math.floor(Date.now() / 1000),
});
if (epochSource === 'no git commit') console.warn('WARNING: no git commit found; using the current time as the build date');
const epochWhy = {
  environment: 'SOURCE_DATE_EPOCH from the environment',
  commit: "the HEAD commit's time",
  'dirty tree': 'now, since the tree has uncommitted edits',
  'no git commit': 'now, since there is no git commit',
}[epochSource];
console.log(`Build date (SOURCE_DATE_EPOCH): ${new Date(SOURCE_DATE_EPOCH * 1000).toISOString()} -- ${epochWhy}`);

// --- TRVersion, matching Get-TRVersion in Build-DualBoot.ps1 ---
const commonDefsPath = path.join(root, 'Source/Teensy/MinimalBoot/Common/Common_Defs.h');
const trVersionMatch = read(commonDefsPath).match(/^\s*#define\s+TRVersion\s+"([^"]+)"/m);
if (!trVersionMatch) throw new Error(`TRVersion not found in ${commonDefsPath}`);
const trVersion = trVersionMatch[1];
console.log(`TRVersion: ${trVersion}`);

// --- Special builds: --tag and the dirty marker ride on the version string (TRVersionSuffix
// in Common_Defs.h), never on TRVersion itself, which names the release hex and the
// browser's User-Agent. The C64 banner row is 40 columns, which caps the tag; a page's word
// (" Settings", " Help", " Test") is left off its banner once the version alone fills the row. ---
const trTag = tag === null ? null : validateTag(tag, { target, trVersion, dirty });
const versionSuffix = bannerSuffix({ tag: trTag, dirty });
const versionString = versionBase(target, trVersion) + versionSuffix;
if (versionSuffix) console.log(`Version string: ${versionString}`);
for (const page of pagesWithoutWord(versionString.length)) {
  console.log(`Note: the ${page} banner shows this version without its page word (the row is ${ROW_WIDTH} columns)`);
}

// --- Fab04 guard, matching Test-Fab04FeaturesDefined / Disable-Fab04FeaturesDefine ---
// Fab04FeatureCtl.h has a commented-out "#define Fab04_Features" that overrides the target
// flag if uncommented. If it's active but --target tr was requested, the build would
// silently produce a TR+ image while claiming to be plain TR.
const fab04CtlPath = path.join(root, 'Source/Teensy/MinimalBoot/Common/Fab04FeatureCtl.h');
// What counts as active is whatever the preprocessor would act on, which is wider than the
// usual spelling in two ways: `#  define Fab04_Features` (whitespace after the hash) and
// `/*c*/ #define Fab04_Features` (a comment is whitespace by the time directives run) are
// both live. A pattern anchored on a bare `#` at line start reaches the first and walks past
// the second, leaving this guard blind to an active define and shipping a Fab 0.4 image under
// the plain-TR name -- the one outcome it exists to prevent. Both were reproduced here: the
// build ran as --target tr and exited 0 with the macro still defined.
const fab04Active = definesMacro(read(fab04CtlPath), 'Fab04_Features');
if (!fab04Features && fab04Active) {
  if (!yes) {
    throw new Error(
      `Fab04_Features is #define'd in ${fab04CtlPath}, but --target tr was requested.\n` +
      'This mismatch would build a TR+ image while labeled as plain TR.\n' +
      'Comment out the #define yourself, re-run with --target tr-plus, or pass --yes to have this comment it out and continue.',
    );
  }
  // /gm, not /m: a second active #define would otherwise survive this "repair" and the build
  // would ship Fab 0.4 features under the plain-TR name. The replacement keeps the line's
  // own spelling rather than normalising it, and is deliberately narrower than definesMacro
  // (it cannot reach a directive sitting behind a comment) so that re-testing with
  // definesMacro stops the build on any shape this pattern misses instead of passing for
  // repaired. That test runs against the proposed text, before the write: an incomplete
  // repair must not reach the tracked file, or the run that refused to continue still
  // leaves an edit behind for someone to commit.
  const updated = read(fab04CtlPath).replace(/^([ \t]*)(#[ \t]*define[ \t]+Fab04_Features\b.*)$/gm, '$1// $2');
  if (definesMacro(updated, 'Fab04_Features')) {
    throw new Error(`Fab04_Features would still be #define'd in ${fab04CtlPath} after commenting it out, ` +
      'so it has been left unchanged; comment it out by hand.');
  }
  fs.writeFileSync(fab04CtlPath, updated);
  console.log(`Fab04_Features #define commented out in ${fab04CtlPath}`);
}

// --- Output paths ---
// A --no-extensions TR+ is a materially different image from the shipping one. Its own
// name keeps it from overwriting, or being published as, the build that carries the loader.
// The host package is named for the sketch directory it was built from -- VMBoot for the
// stock one -- so `npm run build:example-host` cannot leave an LED blinker sitting where the
// stock host goes, and two hosts built into the same directory stay two files. A tagged
// or dirty build carries that in its name too (-<tag>, -dirty), so it neither overwrites
// nor passes for the release image.
const outputStem = `${target === 'tr-plus' ? 'TeensyROM+' : 'TeensyROM'}_${trVersion}${fileSuffix({ tag: trTag, dirty })}`;
const finalOutput = hostOnly ? null : path.join(outDir,
  `${outputStem}${fab04Features && !withExtensions ? '_noext' : ''}_full.hex`);
const hostOutput = withExtensions && !skipExtensionBuild
  ? path.join(outDir, `${outputStem}_${path.basename(hostSketch)}.TRH`) : null;
for (const output of [finalOutput, hostOutput]) {
  if (output && !skipCombine && fs.existsSync(output) && !force) {
    throw new Error(`${output} already exists. Re-run with --force to overwrite.`);
  }
}
// Refused here rather than after the compiles: the combine needs both firmware images, and
// the host is packaged after the combine, so a run that skipped one of them used to compile
// the host for minutes and then throw it away along with the hex it could not make.
if (!skipCombine && !hostOnly && (skipMinimalBuild || skipTeensyBuild)) {
  throw new Error('Combining requires both firmware images; pass --skip-combine if skipping ' +
    'one is intentional' + (withExtensions && !skipExtensionBuild
      ? ', or --host-sketch Source/Teensy/VMBoot to build and package only the stock host' : ''));
}

// --- Locate the pinned Teensy core; never write to it ---
const hardwareCore = path.join(sdk, 'packages/teensy/hardware/avr', TEENSY_CORE_VERSION);
if (!fs.existsSync(hardwareCore)) {
  throw new Error(`Teensy core ${TEENSY_CORE_VERSION} not found at ${hardwareCore}. Install it via Teensyduino/Boards Manager, or pass --arduino-data.`);
}
const installedCoreDir = path.join(hardwareCore, 'cores/teensy4');
const guardedFiles = ['bootdata.c', 'imxrt1062_t41.ld'].map((f) => path.join(installedCoreDir, f));
const hashGuardedFiles = () => guardedFiles.map((f) => sha256(fs.readFileSync(f))).join(',');
const installedCoreHashBefore = hashGuardedFiles();

// The extension host's linker script runs from flash whatever lies inside a
// libraries/<name> directory it names, so a build there would move the sketch too.
const aroundLibrary = withExtensions && !skipExtensionBuild && flashResidentLibraryAround(outDir);
if (aroundLibrary) {
  throw new Error(`--out ${outDir} lies inside a libraries/${aroundLibrary} directory, where the extension host's ` +
                  'linker script would run the sketch from flash; build somewhere else');
}
fs.mkdirSync(outDir, { recursive: true });
let runRoot;
if (useCcache) {
  runRoot = path.join(outDir, `run-ccache-${target}`);
  fs.rmSync(runRoot, { recursive: true, force: true });
  fs.mkdirSync(runRoot);
} else {
  runRoot = fs.mkdtempSync(path.join(outDir, 'run-'));
}
if (process.platform === 'win32' && runRoot.length > 70) {
  throw new Error('Use a shorter --out path (e.g. C:/tr-build) to stay within Windows toolchain path limits');
}
console.log(`Private build root: ${runRoot}`);

// --- Private copy of the Teensy core + Arduino data dir. The linker-file swap happens
// only here, so the installed core is never modified (fixes the stale bootdata.c bug). ---
const privateData = path.join(runRoot, 'Arduino15');
fs.cpSync(hardwareCore, path.join(privateData, 'packages/teensy/hardware/avr', TEENSY_CORE_VERSION), { recursive: true });
fs.symlinkSync(path.join(sdk, 'packages/teensy/tools'), path.join(privateData, 'packages/teensy/tools'), process.platform === 'win32' ? 'junction' : 'dir');
for (const entry of fs.readdirSync(sdk, { withFileTypes: true })) {
  if (entry.isFile()) fs.copyFileSync(path.join(sdk, entry.name), path.join(privateData, entry.name));
}
const privateCore = path.join(privateData, 'packages/teensy/hardware/avr', TEENSY_CORE_VERSION, 'cores/teensy4');
{
  const usbC = path.join(privateCore, 'usb.c');
  write(usbC, patchUsbIrqMasking(read(usbC)));
  for (const file of USB_REGISTER_WINDOW_FILES) {
    const source = path.join(privateCore, file);
    write(source, patchUsbRegisterWindow(read(source), file));
  }
  for (const file of USB_RX_CACHE_FILES) {
    const source = path.join(privateCore, file);
    write(source, patchUsbRxCache(read(source), file));
  }
  const interruptC = path.join(privateCore, 'interrupt.c');
  write(interruptC, patchGpioIrqExit(read(interruptC)));
}
const linkers = path.join(root, 'tools/BootLinkerFiles');
if (!hostOnly && !(skipMinimalBuild && skipTeensyBuild)) {
  for (const [file, patch] of Object.entries(USB_KEYBOARD_PATCHES)) {
    const source = path.join(privateCore, file);
    write(source, patch(read(source)));
  }
  console.log(`USB type ${USB_KEYBOARD_TYPE} added to the private core`);
}

const cli = resolveArduinoCli(path.join(root, 'tools/.cache'));
const env = {
  ...process.env,
  ARDUINO_DIRECTORIES_DATA: privateData,
  ARDUINO_DIRECTORIES_USER: arduinoUser,
  SOURCE_DATE_EPOCH,
  // The CI toolchain is reinstalled every run, so its mtime says nothing about the compiler.
  ...(useCcache && { CCACHE_COMPILERCHECK: 'content' }),
};

const armBin = path.join(sdk, 'packages/teensy/tools/teensy-compile/11.3.1/arm/bin/arm-none-eabi-');
const exeSuffix = process.platform === 'win32' ? '.exe' : '';

// --- ccache shim: the platform recipes quote "{compiler.path}{build.toolchain}<tool>", so
// there's no room for a "ccache " prefix. Instead, point compiler.path at a directory whose
// arm/bin/ (build.toolchain) wraps gcc/g++ in ccache and symlinks every other tool. ---
const compilerPathProps = [];
if (useCcache) {
  run('ccache', ['--version'], env);
  const realBin = path.dirname(armBin);
  const shimRoot = path.join(runRoot, 'ccache-shim');
  const shimBin = path.join(shimRoot, 'arm/bin');
  fs.mkdirSync(shimBin, { recursive: true });
  for (const tool of fs.readdirSync(realBin)) {
    const shim = path.join(shimBin, tool);
    if (tool === 'arm-none-eabi-gcc' || tool === 'arm-none-eabi-g++') {
      fs.writeFileSync(shim, `#!/bin/sh\nexec ccache "${path.join(realBin, tool)}" "$@"\n`, { mode: 0o755 });
    } else {
      fs.symlinkSync(path.join(realBin, tool), shim);
    }
  }
  compilerPathProps.push('--build-property', `compiler.path=${shimRoot}/`);
  console.log(`ccache enabled via ${shimBin}`);
}

// FNET's own default is FNET_CFG_TLS=2 (fnet_user_config.h in the installed Teensy core,
// behind an #ifndef), which links mbedTLS into MinimalBoot and the main image. build()
// appends this to every image it compiles, the extension host included.
const TLS_OFF = '-DFNET_CFG_TLS=0';

// `suffix` picks a stock BootLinkerFiles pair; `ld`/`bootdata` override it with
// generated text, which is how the extension image gets its own flash slot.
function writeLinkerFiles(suffix, { ld, bootdata } = {}) {
  fs.writeFileSync(path.join(privateCore, 'bootdata.c'),
    bootdata ?? read(path.join(linkers, `bootdata.c.${suffix}`)));
  fs.writeFileSync(path.join(privateCore, 'imxrt1062_t41.ld'),
    ld ?? read(path.join(linkers, `imxrt1062_t41.ld.${suffix}`)));
}

function build(name, { inoPath, fqbn, suffix, elfStem, ld, bootdata, usbType, extraDefs = '', minFreeLocals = 0, checkHeavyLibc = false,
  failOnFlashMasks = true, dispatcherOptional = false }) {
  console.log(`\n[${name}] Building`);
  writeLinkerFiles(suffix, { ld, bootdata });
  const buildDir = path.join(runRoot, name);
  const props = run(cli, ['compile', '--fqbn', fqbn, '--build-path', buildDir, ...compilerPathProps, '--show-properties', inoPath], env);
  const defsMatch = props.match(/^build\.flags\.defs=(.*)$/m);
  if (!defsMatch) throw new Error('Could not retrieve build.flags.defs from --show-properties');
  const defs = defsMatch[1].trim() + (fab04Features ? ' -DFab04_Features' : '') + extraDefs + ' ' + TLS_OFF +
    (versionSuffix ? ' ' + suffixDefine(versionSuffix) : '');

  const compileArgs = ['compile', '--fqbn', fqbn, '--build-path', buildDir, ...compilerPathProps,
    '--build-property', `build.flags.defs=${defs}`];
  // An extension image without USB needs it fully off, and minimal and main a type of
  // their own (lib/usb-keyboard.mjs); neither is one of the core's `usb=` FQBN menu
  // choices. The FQBN's usb= stays; this wins.
  if (usbType) compileArgs.push('--build-property', `build.usbtype=${usbType}`);
  compileArgs.push(inoPath);

  const log = run(cli, compileArgs, env);
  write(path.join(runRoot, `${name}.log`), log);
  console.log(log.split(/\r?\n/).filter((l) => /Memory Usage|RAM1:|RAM2:|FLASH:/.test(l)).join('\n'));
  if (minFreeLocals) {
    const freeLocals = log.match(/free for local variables:(\d+)/)?.[1];
    if (freeLocals === undefined) throw new Error(`[${name}] No "free for local variables" in the memory report; cannot check the stack floor`);
    if (Number(freeLocals) < minFreeLocals) {
      throw new Error(`[${name}] RAM1 free for local variables is ${freeLocals}, under the ${minFreeLocals} it needs. ` +
        'If RAM1 code just grew into another 32 KB ITCM bank, move code to FLASHMEM; otherwise lower MaxRAM_ImageSize ' +
        '(MinimalBoot/Min_TeensyROM.h explains both).');
    }
  }

  const elf = path.join(buildDir, `${elfStem}.ino.elf`);
  const hex = path.join(buildDir, `${elfStem}.ino.hex`);
  if (!fs.existsSync(hex)) throw new Error(`Hex file not found: ${hex}`);
  const sizeKB = (fs.statSync(hex).size / 1024).toFixed(2);
  console.log(`  Hex: ${hex} (${sizeKB} KB)`);

  // Symbol/section-size capture: the Phase 3 linker-safety checks (ITCM budget,
  // heap/stack overlap) read these files, so it has to happen for every image.
  const symbols = run(armBin + 'nm' + exeSuffix, ['-n', '-C', elf], env);
  write(path.join(runRoot, `${name}.nm`), symbols);
  if (!/^[0-9a-fA-F]+ \S /m.test(symbols)) throw new Error(`nm listed no symbols for ${name}; the linked-symbol checks cannot run`);
  if (/mbedtls/i.test(symbols)) throw new Error(`mbedTLS is linked into ${name}; ${TLS_OFF} should have kept it out`);
  // The extension image skips this: a third-party host may use these in its own RAM.
  if (checkHeavyLibc) {
    const linked = heavyLibcLinked(symbols);
    if (linked.length) {
      throw new Error(`[${name}] links ${linked.map(([symbol, what]) => `${symbol} (${what})`).join(', ')}. ` +
        'These cost RAM1 for tables or code the firmware never needs; parse or compute the value directly instead ' +
        '(see parse_hex_digits() in Flash/FXUtil.cpp and M2SOnNoteOn() in IOH_TeensyROM.c). ' +
        'The list and the reasons are in tools/lib/heavy-libc.mjs.');
    }
  }
  const flash = run(armBin + 'objdump' + exeSuffix, ['-d', '-C', `--start-address=0x${FLASH_START.toString(16)}`,
    `--stop-address=0x${FLASH_END.toString(16)}`, elf], env);
  const masked = masksInFlash(flash);
  if (masked.length) {
    const detail = 'masks interrupts from flash in ' +
      `${masked.map(([fn, address]) => `${fn} (cpsid at 0x${address.toString(16)})`).join(', ')}. ` +
      'A flash cache miss inside the mask holds isrPHI2 off past a bus cycle. Make the function that masks ' +
      'MASKEDRUN (Common_Defs.h), which also keeps it from being inlined into a FLASHMEM caller; ' +
      'Constraints.md has the reasons, and tools/lib/flash-masks.mjs the core functions allowed.';
    if (failOnFlashMasks) throw new Error(`[${name}] ${detail}`);
    console.warn(`[${name}] warning: ${detail}`);
  }
  const barriers = dispatcherBarriers(run(armBin + 'objdump' + exeSuffix, ['-d', `--disassemble=${GPIO_DISPATCHER}`, elf], env),
    { optional: dispatcherOptional });
  if (barriers.length) {
    throw new Error(`[${name}] ${GPIO_DISPATCHER} holds ` +
      `${barriers.map(([barrier, address]) => `a ${barrier} at 0x${address.toString(16)}`).join(', ')}. ` +
      'It makes the PHI2 interrupt wait for memory writes the interrupted code left unfinished, past the next bus cycle. ' +
      'tools/lib/gpio-irq-exit.mjs takes it out of the core and has the reasons.');
  }
  const sizes = run(armBin + 'size' + exeSuffix, ['-A', elf], env);
  write(path.join(runRoot, `${name}.size`), sizes);

  return { name, elf, hex };
}

let minimalImage = null, teensyImage = null, extensionImage = null;

if (withExtensions && !hostOnly) {
  const budget = flashBudget();
  console.log(`\nReserving ${budget.extensionKB}K at 0x${VM_BASE.toString(16)} for the extension image.` +
    ` minimal ${budget.stockMinimalKB}K -> ${budget.minimalKB}K, main ${budget.stockMainKB}K -> ${budget.mainKB}K.`);
}

if (!skipMinimalBuild && !hostOnly) {
  minimalImage = build('minimal', {
    inoPath: path.join(root, 'Source/Teensy/MinimalBoot/MinimalBoot.ino'),
    // Serial + MIDI + keyboard like main, though minimal uses neither: both images then present
    // the same USB device (16C0:048E, same interfaces, same name strings), so a board
    // passing through minimal keeps its COM port and DAWs keep its MIDI port. A serial-only
    // minimal comes up as a different device. MinimalBoot.ino #errors on anything else.
    fqbn: 'teensy:avr:teensy41:usb=serialmidi,speed=600,opt=o2std,keys=en-us',
    suffix: 'orig',
    elfStem: 'MinimalBoot',
    usbType: firmwareUsbType,
    ld: withExtensions ? minimalLinkerScript(linkers) : undefined,
    extraDefs: withExtensions ? VM_EXTENSIONS_DEFINE : '',
    // Minimal sizes its RAM1 image buffer to leave just over this for the stack, the floor
    // Min_TeensyROM.h measured with Ethernet listening (below it, boot can crash). Checked
    // here because an ITCM bank crossing takes 32 KB of it at once, with no other symptom.
    minFreeLocals: 24000,
    checkHeavyLibc: true,
  });
}

if (!skipTeensyBuild && !hostOnly) {
  teensyImage = build('main', {
    inoPath: path.join(root, 'Source/Teensy/Teensy.ino'),
    fqbn: 'teensy:avr:teensy41:usb=serialmidi,speed=600,opt=o2std,keys=en-us',
    suffix: 'upper',
    elfStem: 'Teensy',
    usbType: firmwareUsbType,
    ld: withExtensions ? mainLinkerScript(linkers) : undefined,
    extraDefs: withExtensions ? VM_EXTENSIONS_DEFINE : '',
    checkHeavyLibc: true,
  });
}

if (withExtensions && !skipExtensionBuild) {
  // Arduino compiles a sketch directory as a unit, so the extension image is
  // assembled from the minimal sketch with its own top-level .ino and build
  // profile swapped in. A plain file copy: nothing is generated or rewritten,
  // and every replacement is an ordinary committed file.
  //
  // --host-sketch points that overlay at a different directory, which is how a
  // third-party host is built: same memory map, same slot, different program.
  // See docs/Architecture/Extension-Hosts.md. Every file in the directory is
  // overlaid, not a fixed list, so a host that wants a third file does not have
  // to come back here and edit the build. hostOverlay and hostEntryIno were read
  // and checked up with the other argument handling, before anything compiled.
  // Arduino requires the sketch directory and its entry .ino to share a name, so the
  // directory name is the caller's to choose -- and runRoot is already occupied. build()
  // puts each image's build tree at runRoot/<name> (minimal, main, extension), the private
  // SDK copy is runRoot/Arduino15 and the ccache shim runRoot/ccache-shim. A host whose
  // entry point is main.ino would have been staged straight onto the main image's finished
  // build tree: cpSync merges, so nothing errors, and the extension image then compiles
  // against that mixture. One directory of its own, so the caller's name can be anything.
  const elfStem = path.basename(hostEntryIno, '.ino');
  const sketch = path.join(runRoot, 'host', elfStem);
  fs.cpSync(path.join(root, 'Source/Teensy/MinimalBoot'), sketch, { recursive: true });
  fs.rmSync(path.join(sketch, 'MinimalBoot.ino'));
  for (const file of hostOverlay) {
    fs.copyFileSync(path.join(hostSketch, file), path.join(sketch, file));
  }
  // Staged here rather than kept in MinimalBoot/src: ld orders its long-call veneers by
  // input object, so even empty wrapper objects would reshuffle every other image's bytes.
  if (hostUsbHost) {
    fs.cpSync(path.join(sketch, 'StandaloneHost/src'), path.join(sketch, 'src'), { recursive: true });
  }
  // Only this image can build with USB compiled out, so only its private core copy
  // needs the two unguarded-USB fixes, which are #ifndef USB_DISABLED guards and
  // change nothing for a host with USB. Never applied to the installed core.
  for (const [file, patch] of [['yield.cpp', patchYieldForUsbDisabled], ['startup.c', patchStartupForUsbDisabled]]) {
    const target = path.join(privateCore, file);
    write(target, patch(read(target)));
  }

  extensionImage = build('extension', {
    inoPath: path.join(sketch, hostEntryIno),
    fqbn: `teensy:avr:teensy41:usb=${hostUsb ?? 'serial'},speed=600,opt=o2std,keys=en-us`,
    elfStem,
    ld: extensionLinkerScript(linkers, hostCodeKiB, hostProfile),
    bootdata: extensionBootdata(linkers),
    usbType: hostUsb === null ? 'USB_DISABLED' : undefined,
    extraDefs: ' -DVM_HOST_PROFILE' + (standaloneHost ? ' -DVM_HOST_STANDALONE' : '') +
      (hostBusSnoop ? ' -DVM_HOST_BUS_SNOOP' : ''),
    // A third-party host's own code is its author's to place, but it compiles the shared
    // MinimalBoot sources too, and a mask of theirs inlined into its code still shows this way.
    failOnFlashMasks: stockHost,
    dispatcherOptional: !stockHost,
  });
} else if (withExtensions) {
  console.log('\n[extension] Skipped (--skip-extension-build)');
}

// The private copy is the only thing the linker-file swap touched. Confirm the fix holds.
const installedCoreHashAfter = hashGuardedFiles();
if (installedCoreHashBefore !== installedCoreHashAfter) {
  throw new Error(`Installed Teensy core changed during the build (${guardedFiles.join(', ')}). This should be impossible with the private-copy build.`);
}
console.log('\nInstalled Teensy core unchanged (bootdata.c, imxrt1062_t41.ld hash match before/after).');

if (!skipCombine && !hostOnly) {
  if (!minimalImage || !teensyImage) throw new Error('Combining requires both images; pass --skip-combine yourself if that is intentional');
  console.log('\n[combine] Combining hex images');
  let combined;
  if (withExtensions) {
    // combineHex refuses an overlap or an out-of-bounds byte outright, so a
    // mis-sized image is caught here rather than by corrupting its neighbour.
    // The extension image is not one of them: the main image stops at the slot,
    // and whatever is installed there is the board's, not the firmware's.
    const merged = combineHex([
      { name: 'minimal', text: read(minimalImage.hex), start: FLASH_BASE, end: MAIN_BASE },
      { name: 'main', text: read(teensyImage.hex), start: MAIN_BASE, end: VM_BASE },
    ]);
    for (const region of merged.regions) {
      const used = region.usedEnd - region.start, capacity = region.end - region.start;
      console.log(`  ${region.name.padEnd(9)} ${(used / 1024).toFixed(1)}K of ${(capacity / 1024).toFixed(0)}K` +
        ` (${(100 * used / capacity).toFixed(1)}%)`);
    }
    combined = merged.hex;
  } else {
    combined = legacyCombineHex(read(minimalImage.hex), read(teensyImage.hex));
  }
  write(finalOutput, combined);
  if (!fs.existsSync(finalOutput)) throw new Error(`Combined hex not created: ${finalOutput}`);
  const finalKB = (fs.statSync(finalOutput).size / 1024).toFixed(2);
  console.log(`Combined: ${finalOutput} (${finalKB} KB)`);

  const headroom = checkFlashHeadroom(root, finalOutput, { extensions: withExtensions });
  console.log('\n' + formatFlashHeadroom(headroom));
  if (headroom.status === 'FAIL') {
    throw new Error('Flash headroom check failed (see above).');
  }
}

// The host goes out the way a user receives one, as the package the menu installs. It is
// read back through the device's own checks before it is written, so a host that would be
// refused on the C64 fails the build instead -- the same thing build-host-package.mjs does
// for a host built anywhere else.
if (!skipCombine && extensionImage) {
  console.log('\n[package] Packaging the extension host');
  const pkg = buildHostPackage({ image: hostImageFromHex(read(extensionImage.hex)) });
  const header = parseHostPackage(pkg);
  const id = hostDescriptor(pkg.subarray(header.headerBytes));
  write(hostOutput, pkg);
  console.log(`  Host "${hostNameForDisplay(id.name)}", ABI ${id.abi}, services 0x${id.services.toString(16).padStart(8, '0')}, ` +
    describeCodeFloor(id.codeFloor));
  console.log(`  ${(header.payloadBytes / 1024).toFixed(1)}K of ${(HOST_SLOT_BYTES / 1024).toFixed(0)}K slot` +
    ` (${(100 * header.payloadBytes / HOST_SLOT_BYTES).toFixed(1)}%)`);
  console.log(`Packaged: ${hostOutput} (${pkg.length} bytes)`);
}

console.log(`\n=== BUILD COMPLETE (${target}) ===`);
if (!skipCombine) {
  for (const output of [finalOutput, hostOutput]) if (output) console.log(`Output: ${output}`);
}

if (keepWork || skipCombine) {
  console.log(`Build files kept in ${runRoot}`);
} else {
  fs.rmSync(runRoot, { recursive: true, force: true });
}
