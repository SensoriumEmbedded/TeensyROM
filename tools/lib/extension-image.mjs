// SPDX-License-Identifier: MIT
//
// The third flash image. An extension module needs 96 or 128 KiB of ITCM and
// 192 KiB of DTCM at fixed addresses, which the ordinary minimal image cannot
// give it while still holding a megabyte of cartridge. So the loader builds a
// separate image with that memory map and boots into it, and the other two
// images shrink to make room.
//
// Nothing here generates code or rewrites a source file: it edits the stock
// Teensy linker script and bootdata, and every edit must match exactly once.
import fs from 'node:fs';
import path from 'node:path';
import assert from 'node:assert/strict';
import { FLASH_BASE, MAIN_BASE, VM_BASE, VM_LIMIT } from './hex.mjs';

// A Windows checkout with core.autocrlf gives these CRLF line endings, which no
// anchor below would match.
const read = (p) => fs.readFileSync(p, 'utf8').replace(/\r\n/g, '\n');

// An anchor that has drifted would otherwise drop its replacement silently --
// worst of all for the ASSERTs below, where a miss removes the entire safety
// net without a word. Require exactly one match.
function replaceOnce(source, before, after) {
  assert.equal(source.split(before).length, 2,
    'Expected linker text not found, or found more than once: ' + before);
  return source.replace(before, after);
}

// Reserving the slot costs the other two images flash, so say so out loud.
// Compiled into minimal and main so they can hand off to the extension image.
// Not the host itself -- that is FeatVMHost, third image only.
export const VM_EXTENSIONS_DEFINE = ' -DVM_EXTENSIONS_ENABLED';

// The stock lengths are the anchors the replacements below match on, so they
// live here rather than being written out twice.
const STOCK_MINIMAL_KB = 7936, STOCK_MAIN_KB = 7552;
const kilobytes = (bytes) => bytes / 1024;

export function flashBudget() {
  return {
    minimalKB: kilobytes(MAIN_BASE - FLASH_BASE),
    mainKB: kilobytes(VM_BASE - MAIN_BASE),
    extensionKB: kilobytes(VM_LIMIT - VM_BASE),
    stockMinimalKB: STOCK_MINIMAL_KB,
    stockMainKB: STOCK_MAIN_KB,
  };
}

export function minimalLinkerScript(linkers) {
  return replaceOnce(read(path.join(linkers, 'imxrt1062_t41.ld.orig')),
    `LENGTH = ${STOCK_MINIMAL_KB}K`, `LENGTH = ${flashBudget().minimalKB}K`);
}

export function mainLinkerScript(linkers) {
  return replaceOnce(read(path.join(linkers, 'imxrt1062_t41.ld.upper')),
    `LENGTH = ${STOCK_MAIN_KB}K`, `LENGTH = ${flashBudget().mainKB}K`);
}

// How much of ITCM the host's own code may fill. 64 KiB leaves 0x10000-0x18000
// free below the module window; 96 KiB fills it, for a third-party host that
// needs the room and does not offer modules the space.
export const HOST_CODE_KIB = [64, 96];
export const DEFAULT_HOST_CODE_KIB = 64;

// What the image reserves for modules. A standalone host loads none, so it owns
// what the module map otherwise holds back: all of RAM2, where the guest arena
// sits, and the DTCM window at 0x20014000. It gets the stock heap in RAM2, may
// place globals there (DMAMEM), and chooses its own USB type.
export const HOST_PROFILES = ['modules', 'standalone'];
export const DEFAULT_HOST_PROFILE = 'modules';

// The teensy41 usb= menu of the pinned core, less "disable", which that core's
// boards.txt comments out. A standalone host given none is built USB_DISABLED.
export const HOST_USB_TYPES = ['serial', 'serial2', 'serial3', 'keyboard', 'touch', 'hidtouch', 'hid',
  'serialhid', 'midi', 'midi4', 'midi16', 'serialmidi', 'serialmidi4', 'serialmidi16', 'audio',
  'serialmidiaudio', 'serialmidi16audio', 'mtp', 'serialmtp', 'rawhid', 'flightsim', 'flightsimjoystick'];

// Libraries whose code runs from flash rather than ITCM, which is what fits the
// stock host in 64 KiB, each with the object files of its own that stay. Matched
// by their arduino-cli build path. Only .text moves: a function the library itself
// marks FASTRUN stays in ITCM. SdFat's SDIO driver stays whole, because
// SdioCard::readData masks interrupts around its SDHC_PROCTL writes, and a flash
// cache miss inside that would hold off isrPHI2.
const FLASH_RESIDENT_LIBRARIES = { SdFat: ['SdioTeensy.cpp.o'], SD: [], SPI: [] };
// ld matches object paths literally, and arduino-cli writes them with '\' on Windows.
// The escaped '\' comes first: libiberty's fnmatch, which ld links where the host C
// library has none (MinGW), reads an escape while skipping the rest of a class that
// matched, so in '[/\\]' a '/' match would swallow the ']'.
const PATH_SEPARATOR = '[\\\\/]';

// The flash-resident library a directory lies inside, if any. Everything built
// there matches that library's pattern above, the sketch's own IO handlers among
// it, so a build directory inside one would run them from flash.
export function flashResidentLibraryAround(dir) {
  const parts = path.resolve(dir).split(/[\\/]/);
  return Object.keys(FLASH_RESIDENT_LIBRARIES).find((name) =>
    parts.some((part, i) => part === 'libraries' && parts[i + 1] === name));
}

// The extension image: relocated to its own slot, its ITCM footprint pinned and
// its heap capped, with five ASSERTs that turn a host/module layout regression
// into a link error instead of a hang on hardware. A standalone host keeps the
// stock heap and only the two ASSERTs that do not concern modules.
export function extensionLinkerScript(linkers, hostCodeKiB = DEFAULT_HOST_CODE_KIB, profile = DEFAULT_HOST_PROFILE) {
  assert(HOST_CODE_KIB.includes(hostCodeKiB), 'Host code budget must be 64 or 96 KiB');
  assert(HOST_PROFILES.includes(profile), `Host profile must be one of ${HOST_PROFILES.join(', ')}`);
  const modules = profile === 'modules';
  let ld = read(path.join(linkers, 'imxrt1062_t41.ld.orig'));
  ld = replaceOnce(ld, `ORIGIN = 0x${FLASH_BASE.toString(16)}, LENGTH = ${STOCK_MINIMAL_KB}K`,
    `ORIGIN = 0x${VM_BASE.toString(16)}, LENGTH = ${flashBudget().extensionKB}K`);
  // .text.progmem precedes .text.itcm, so ld places these here before
  // .text.itcm's own *(.text*) can claim them.
  ld = replaceOnce(ld, '\t\t*(.progmem*)\n', '\t\t*(.progmem*)\n' +
    Object.entries(FLASH_RESIDENT_LIBRARIES).map(([name, staying]) =>
      `\t\t*${PATH_SEPARATOR}libraries${PATH_SEPARATOR}${name}${PATH_SEPARATOR}*(` +
      (staying.length ? `EXCLUDE_FILE(${staying.map((file) => `*${PATH_SEPARATOR}${file}`).join(' ')}) ` : '') +
      '.text*)\n').join(''));
  // Pin the host to six 32 KiB ITCM blocks, so the module window at 0x18000
  // cannot be pushed around by a change in host code size.
  ld = replaceOnce(ld, '_itcm_block_count = (SIZEOF(.text.itcm) + SIZEOF(.ARM.exidx) + 0x7FFF) >> 15;',
    '_itcm_block_count = 6;');
  // The host keeps a 16 KiB heap immediately after its own bss. Everything from
  // 0x20014000 up belongs to the module.
  if (modules) {
    ld = replaceOnce(ld, '_heap_start = ADDR(.bss.dma) + SIZEOF(.bss.dma);', '_heap_start = ALIGN(_ebss, 32) + 32;');
    ld = replaceOnce(ld, '_heap_end = ORIGIN(RAM) + LENGTH(RAM);', '_heap_end = _heap_start + 16384;');
  }
  // The host descriptor the main image reads, in the 0xFF fill ahead of the
  // image vector table. VmBootImage::idOffset must match. Either section
  // outgrowing its slot moves the location counter backwards, which ld refuses
  // before any ASSERT below is evaluated.
  ld = replaceOnce(ld, `		. = ORIGIN(FLASH) + 0x1000;`,
    `		. = ORIGIN(FLASH) + 0x800;
		KEEP(*(.vmhostid))
		. = ORIGIN(FLASH) + 0x1000;`);
  // The code bound is on __exidx_end, the end of .ARM.exidx, which is the last
  // output section in ITCM. _etext stops short of it: it leaves out the orphan
  // .fini that ld places between .text.itcm and .ARM.exidx, 4 bytes in practice.
  const codeBudget = `ASSERT(__exidx_end <= 0x${(hostCodeKiB * 1024).toString(16)}, "Host code exceeds its ${hostCodeKiB} KiB ITCM budget${
        hostCodeKiB === DEFAULT_HOST_CODE_KIB ? '; a --host-sketch host that needs more can build with --host-code-kib 96' : ''}")`;
  const noPsram = 'ASSERT(SIZEOF(.bss.extram) == 0, "Host requires PSRAM, which the module map does not reserve")';
  ld = replaceOnce(ld, '_teensy_model_identifier = 0x25;', modules
    ? `_teensy_model_identifier = 0x25;
      _vm_data_start = 0x20014000; _vm_data_end = 0x20044000;
      ${codeBudget}
      ASSERT(_heap_end <= _vm_data_start, "Host heap overlaps the module DTCM window")
      ASSERT(_estack - _vm_data_end >= 49152, "Shared stack below 48 KiB")
      ASSERT(SIZEOF(.bss.dma) == 0, "Host globals overlap the guest RAM2 arena")
      ${noPsram}`
    : `_teensy_model_identifier = 0x25;
      ${codeBudget}
      ${noPsram}`);
  return ld;
}

export function extensionBootdata(linkers) {
  return replaceOnce(read(path.join(linkers, 'bootdata.c.orig')),
    `0x${FLASH_BASE.toString(16)},`, `0x${VM_BASE.toString(16)},`);
}

// Teensy 4.x has no supported "No USB" build: boards.txt has the menu entry
// commented out, so core 1.61 carries only partial USB_DISABLED support and
// two references to a USB it did not compile are left unguarded. Only the
// extension image builds that way, so both patches are applied to the build's
// private copy of the core and never to the installed one.
//
// The fault handler's reboot-responsiveness loop pumps USB so a crashed sketch
// can still be re-flashed. With no USB there is nothing to pump; the loop still
// counts out its eight seconds and reboots.
export function patchStartupForUsbDisabled(startupSource) {
  return replaceOnce(startupSource, '\n\t\tusb_isr();\n',
    '\n#ifndef USB_DISABLED\n\t\tusb_isr();\n#endif\n');
}

export function patchYieldForUsbDisabled(yieldSource) {
  return replaceOnce(yieldSource, 'if (Serial.available()) serialEvent();',
    '#ifndef USB_DISABLED\n\tif (Serial.available()) serialEvent();\n#endif');
}
