// SPDX-License-Identifier: MIT
// Starts GDOS64 once in VICE, which is what installs it: the D81 and the REU image it ran with are changed in place.
import { spawnSync } from 'node:child_process';

const CYCLES_TO_THE_DESKTOP = 150_000_000;
const REU_KIB = '16384';

export function startOnceInVice(vice, d81Path, reuPath) {
  const ran = spawnSync(vice, [
    '-default', '-silent', '-sounddev', 'dummy', '-warp', '-ntsc',
    '-reu', '-reusize', REU_KIB, '-reuimage', reuPath, '-reuimagerw',
    '-drive8type', '1581', '-8', d81Path,
    '-limitcycles', String(CYCLES_TO_THE_DESKTOP),
    '-autostart', `${d81Path}:gd`,
  ], { encoding: 'utf8' });
  if (ran.error) throw new Error(`could not run VICE (${vice}): ${ran.error.message}`);
  // VICE exits with 1 at the cycle limit, as it does for a bad option
  if (!/cycle limit reached/.test(ran.stdout + ran.stderr)) throw new Error(`VICE stopped early:\n${ran.stdout}${ran.stderr}`);
}
