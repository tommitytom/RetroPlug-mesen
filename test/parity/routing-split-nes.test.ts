// The split routings on the base NES build, at every host width; split.ts has the why.
// Moved from RetroPlug's test-native/parity/routing-split.test.ts (part 3b): its NES cases.
import { runGroup, type ParityCase } from "./group.js";
import { range, single } from "./split.js";
import { ROMS } from "./scenes.js";

const cases: ParityCase[] = [];
for (const outputs of [2, 4, 8] as const) {
  // A NES splits into its 5 core channels, one lane each. The phrase sounds the two pulses and the
  // triangle, and an added in-range note (split.ts) sounds noise on lane 3; DMC stays silent because
  // nothing plays a sample. On a host narrower than 8 (o2, o4) the split does not fit: the mix is wired
  // and the tap stays armed, and the host hears exactly the unarmed mix, bit for bit (split.ts). o2 and o4,
  // the narrow widths, hold one mix digest; o8 still holds the split's four.
  cases.push(single(`nes-channelSplit-o${outputs}`, "channelSplit", outputs, outputs === 8 ? range(4) : [0, 1], (rig) => rig.add(ROMS.bliptoaster), [0, 1, 2, 3]));
  // Pins: Pulse | TND | Expansion (silent on the 2A03-only build), mono on 3 lanes or a pair each on 6.
  // Narrow hosts (pinSplit o2, stereoPinSplit o2/o4) are the same fallback to the mix as above.
  cases.push(single(`nes-pinSplit-o${outputs}`, "pinSplit", outputs, [0, 1], (rig) => rig.add(ROMS.bliptoaster), [0, 1, 2, 3]));
  cases.push(single(`nes-stereoPinSplit-o${outputs}`, "stereoPinSplit", outputs, outputs === 8 ? range(4) : [0, 1], (rig) => rig.add(ROMS.bliptoaster), [0, 1, 2, 3]));
}

runGroup("routing-split-nes", cases, import.meta.url);
