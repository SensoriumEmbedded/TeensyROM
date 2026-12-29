import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';

import { blankComments } from '../../../tools/lib/source-text.mjs';

// What the settings page and the removal notice draw for the installed extension host.
// The host's descriptor is third-party bytes on their way to a C64 screen, and the row is
// printed through the same string-read contract as every other dynamic settings row.

const FIRMWARE_ROOT = path.resolve(import.meta.dirname, '..');
const SOURCE_EXTENSIONS = new Set(['.ino', '.c', '.cpp', '.h']);
const SKIPPED_DIRECTORIES = new Set(['tests', 'TRMenuFiles']);

const read = name => fs.readFileSync(path.join(FIRMWARE_ROOT, name), 'utf8');

function firmwareSources(dir = FIRMWARE_ROOT) {
  return fs.readdirSync(dir, { withFileTypes: true }).flatMap(entry => {
    const full = path.join(dir, entry.name);
    if (entry.isDirectory()) return SKIPPED_DIRECTORIES.has(entry.name) ? [] : firmwareSources(full);
    return SOURCE_EXTENSIONS.has(path.extname(entry.name)) ? [full] : [];
  });
}

// Every firmware source, not a list of the files that happen to call it today:
// a hard-coded list lets the next call site through in silence.
function scanTree(pattern, offending) {
  return firmwareSources().flatMap((file) => {
    const source = blankComments(fs.readFileSync(file, 'utf8'));
    return [...source.matchAll(pattern)]
      .filter(({ 0: text }) => offending(text))
      .map(({ 0: text, index }) =>
        `${path.relative(FIRMWARE_ROOT, file)}:${source.slice(0, index).split('\n').length} ${text}`);
  });
}


test('the installed host name is rendered in one place, by a buffer wide enough for both sources', () => {
  // The descriptor's name field is a fixed 12 bytes that need not be terminated, and the
  // stand-in for a host that has no descriptor is 15. A buffer re-derived per site from
  // the field alone is char[13], which a strcpy of the placeholder overran by three.
  // Every site takes VmBootImage::nameBytes, which is the wider of the two, and reads the
  // field through a precision that stops at its last byte.
  const image = read('MinimalBoot/Common/VMBootImage.h');
  assert.match(image, /out\[n\+\+\] = nameByteSafe\(c\) \? \(char\)c : nameSubstitute;/);
  assert.match(image, /snprintf\(out, bytes, "%s", noDescriptor\);/);
  assert.match(image, /snprintf\(out, bytes, "%s", unnamedHost\);/);
  // Through literalBytes, not sizeof: `const char *noDescriptor` would size this from the
  // pointer and silently hand back the char[13]. Every source goes through largest(), so
  // a fourth one cannot be added without widening the buffer with it.
  assert.match(image, /nameBytes =\s*\n?\s*largest\(largest\(sizeof\(VmHostId::name\) \+ 1, literalBytes\(noDescriptor\)\),\s*\n?\s*literalBytes\(unnamedHost\)\);/);
  assert.match(image, /template<unsigned N> static constexpr unsigned literalBytes\(const char \(&\)\[N\]\)/);

  // No site re-derives the buffer from the field, and none copies the name by hand.
  assert.deepEqual(scanTree(/char \w+\[\s*sizeof [\w.>:-]*\bname\s*\+\s*1\s*\]/g, () => true), []);
  assert.deepEqual(scanTree(/strcpy\(\s*\w*[Nn]ame\w*\s*,\s*"\(no descriptor\)"/g, () => true), []);

  // The sites that read the descriptor in place rather than through displayName take
  // their precision from the field too. A literal width is right only while it equals
  // sizeof(VmHostId::name): widen the field and these messages clip the host's name
  // while nameBytes and displayName track it, so the refusal a third party reads
  // becomes the one place that disagrees with the field. Truncation, not overrun --
  // which is why it would go unnoticed.
  assert.deepEqual(scanTree(/%\.\d+s[^;]*?\bname\b/g, () => true), []);
});

test('a descriptor name reaches the C64 as glyphs, never as control codes', () => {
  // The twelve bytes are third-party: vm_host_scan checks magic, ABI, services, both CRCs
  // and the boot words, and identity() checks only the magic, so nothing constrains their
  // content. A C64 executes $00-$1f and $80-$9f rather than drawing them -- $93 clears the
  // screen, $0d ends the line -- and the removal notice carrying those bytes is the one
  // holding "do not power off" across a 45-second erase. Bounding the read by length, as
  // %.*s did, does not bound the bytes.
  const image = read('MinimalBoot/Common/VMBootImage.h');
  assert.match(image, /return !\(c < 0x20 \|\| \(c >= 0x80 && c <= 0x9f\) \|\| c == nameByteQuote\);/);
  // $22 draws and still is not safe: CHROUT toggles quote mode on it, and the next
  // control code is then drawn rather than executed. The name's row ends without a
  // RETURN to clear the flag, so the next one is PrintBanner's ChrClear on `u`.
  assert.match(image, /nameByteQuote = 0x22;/);
  assert.match(image, /nameByteBlank\(unsigned char c\) \{ return c == 0x20 \|\| c == 0xa0; \}/);

  // Substituted, not dropped: an all-control name still renders twelve visible bytes, so
  // the host can be named in a report instead of leaving a blank mid-erase. The behaviour
  // this shape produces is asserted by execution in vm/tests/registry_test.cpp.
  assert.match(image, /if \(!named\) snprintf\(out, bytes, "%s", unnamedHost\);/);
  // Decided over the whole field, not over what fit: a narrow buffer must shorten a name,
  // never turn one into "(unnamed)".
  assert.match(image, /for \(size_t i = 0; i < sizeof id->name; i\+\+\)/);

  // Nothing goes round the filter: no message formatter takes the descriptor field
  // itself. displayName is the only way the name reaches a screen or the serial line.
  // Matched on the field rather than on a bare `name`, which tryLaunch already has as a
  // parameter holding a filename -- that one is not the descriptor and may be printed.
  assert.deepEqual(scanTree(/SendMsg\w*\([^;]*?\b\w*[Ii]d(?:\.|->)name\b/g, () => true), []);
});

// Returns the body of a top-level C function by brace matching from its opening
// brace, so a test can ask what one function does without the next one's text
// leaking in.
function functionBody(source, name) {
  const signature = new RegExp(`^[^\\n]*\\bvoid\\s+${name}\\s*\\([^)]*\\)\\s*$`, 'm');
  const at = source.search(signature);
  assert.notEqual(at, -1, `no definition of ${name}`);
  const open = source.indexOf('{', at);
  assert.notEqual(open, -1, `${name} has no body`);
  let depth = 0;
  for (let i = open; i < source.length; i++) {
    if (source[i] === '{') depth++;
    else if (source[i] === '}' && --depth === 0) return source.slice(open, i + 1);
  }
  return assert.fail(`${name}'s body is unterminated`);
}

test('every rCtlMake*StrWAIT handler leaves the C64 string read selected and rewound', () => {
  // PrintFileName prints every dynamic row in the settings menu. It ends at
  // PrintSerialStringLoaded and selects nothing, so it prints whatever the firmware
  // last pointed ptrSerialString at, from wherever that read stopped. A handler
  // behind an rCtlMake*StrWAIT therefore owes its caller a read pointed at
  // SerialStringBuf and rewound. MakeExtHostStr did not, and the Installed
  // Extensions row printed the tail of the banner's version string -- blank, because
  // the byte one past its terminator happened to be zero. Both pages that used to
  // open-code the select around that gap now call PrintFileName instead, so for every
  // handler this is load-bearing rather than defense in depth.
  //
  // The handler set is derived from the dispatch rather than listed here: that is
  // what makes a new rCtlMake* control code whose handler forgets the close fail.
  const dispatch = blankComments(read('MinimalBoot/Common/IO_Handlers/IOH_TeensyROM.c'));
  const statusSource = read('MinimalBoot/Common/IO_Handlers/StatusFunctions.c');

  const routes = [...dispatch.matchAll(
    /case\s+(rCtlMake\w*)[^:]*:\s*(?:IO1\[wRegControl\]\s*=\s*Data\s*;\s*)?IO1\[rwRegStatus\]\s*=\s*(rs\w+)\s*;/g,
  )].map(({ 1: control, 2: status }) => ({ control, status }));

  // rCtlMakeInfoStrWAIT, rCtlMakeExtHostStrWAIT, rCtlMakeRTCDateStrWAIT, and the rCtlMakeStrWAIT_First..Last
  // range. A dispatch that stops matching is a rename, not a reason to pass.
  assert.equal(routes.length, 4, `expected 4 rCtlMake* routes, found ${routes.length}`);

  // rs code -> handler, from the trailing comment on each StatusFunction[] entry.
  const handlers = new Map([...statusSource.matchAll(/&(\w+)\s*,\s*\/\/\s*(rs\w+)/g)]
    .map(({ 1: fn, 2: status }) => [status, fn]));

  for (const { control, status } of routes) {
    const handler = handlers.get(status);
    assert.ok(handler, `${status} has no StatusFunction[] entry naming its handler`);
    const body = blankComments(functionBody(statusSource, handler));
    assert.match(body, /\bSelectSerialStringBuf\s*\(\s*\)\s*;/,
      `${control} -> ${status} -> ${handler} never calls SelectSerialStringBuf`);
  }

  // And the helper still does both halves. Asserting the call alone would pass on a
  // helper that had quietly stopped rewinding, which is the half a partial read needs.
  const helper = blankComments(functionBody(statusSource, 'SelectSerialStringBuf'));
  assert.match(helper, /\bptrSerialString\s*=\s*SerialStringBuf\s*;/, 'the helper no longer points the read at SerialStringBuf');
  assert.match(helper, /\bStringOffset\s*=\s*0\s*;/, 'the helper no longer rewinds the read');
});

test('only the C64 status dispatch selects the C64 string read', () => {
  // ptrSerialString and StringOffset are one read shared by every string the C64 pulls
  // through rwRegSerialString -- menu names and paths, not only SerialStringBuf. A
  // select reached from USB lands asynchronously to whatever the C64 is part-way through
  // reading and garbles it. MakeBuildInfo selected for its own sake and is also called
  // by VersionInfoToken and the 'f' command, so a companion-app version query could cut
  // into a menu redraw. A selecting function is therefore a StatusFunction[] entry that
  // nothing calls by name.
  const statusText = read('MinimalBoot/Common/IO_Handlers/StatusFunctions.c');
  const statusSource = blankComments(statusText);
  const handlers = new Set([...statusText.matchAll(/&(\w+)\s*,\s*\/\/\s*rs\w+/g)].map(({ 1: fn }) => fn));

  // The per-function check below reads StatusFunctions.c only, so a select added to a USB
  // handler in another file would pass it; no other file may call the helper at all.
  const statusFile = path.normalize('MinimalBoot/Common/IO_Handlers/StatusFunctions.c');
  const elsewhere = scanTree(/\bSelectSerialStringBuf\s*\(/g, () => true)
    .filter(site => !site.startsWith(`${statusFile}:`));
  assert.deepEqual(elsewhere, [], 'SelectSerialStringBuf is called outside StatusFunctions.c');

  // A select need not go through the helper: writing the pointer or the read offset directly
  // does the same thing. Those writes belong to the helper and to the C64's own register
  // dispatch in IOH_TeensyROM.c, and nowhere else.
  const c64Dispatch = path.normalize('MinimalBoot/Common/IO_Handlers/IOH_TeensyROM.c');
  const directSelects = scanTree(/\b(?:ptrSerialString|StringOffset)\s*=(?!=)/g, () => true)
    .filter(site => !site.startsWith(`${statusFile}:`) && !site.startsWith(`${c64Dispatch}:`));
  assert.deepEqual(directSelects, [], 'the C64 string read is selected outside the C64 dispatch');

  // Moving the read is half of it; writing the buffer under it is the other. The C64 reads
  // directory names out of SerialStringBuf, and VersionInfoToken built the build info there,
  // so a version query from USB spliced build info into file names mid-read -- seen on the
  // bench TR+. Only the C64's own handler builds it there; every other caller brings a buffer.
  const buildsIntoC64Buffer = scanTree(/\bMakeBuildInfo\s*\(\s*SerialStringBuf\b/g, () => true)
    .filter(site => !site.startsWith(`${statusFile}:`));
  assert.deepEqual(buildsIntoC64Buffer, [], 'build info is built into the C64 string buffer outside its handler');
  assert.match(functionBody(statusSource, 'MakeBuildInfo'), /snprintf\(\s*Buf\s*,/,
    'MakeBuildInfo no longer builds into the buffer its caller passes');

  const selecting = [...statusSource.matchAll(/^[^\n]*\bvoid\s+(\w+)\s*\([^)]*\)\s*$/gm)]
    .map(({ 1: fn }) => fn)
    .filter(fn => fn !== 'SelectSerialStringBuf')
    .filter(fn => /\bSelectSerialStringBuf\s*\(\s*\)\s*;/.test(functionBody(statusSource, fn)));
  assert.deepEqual(selecting.sort(), ['MakeBuildInfoStr', 'MakeExtHostStr', 'MakeFilenameStr', 'MakeRTCDateStr']);

  for (const fn of selecting) {
    assert.ok(handlers.has(fn), `${fn} selects the C64 string read but is not a StatusFunction[] entry`);
    // The definition matches too, as `void fn(`; the table entry, `&fn,`, does not.
    const calls = scanTree(new RegExp(`(?:\\bvoid\\s+)?\\b${fn}\\s*\\(`, 'g'), text => !text.startsWith('void'));
    assert.deepEqual(calls, [], `${fn} selects the C64 string read and is called outside the status dispatch`);
  }
});
