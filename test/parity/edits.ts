// Edits made while audio runs: each lands between two segments, as a store call, which is where it lands in the plugin
// too (drained at the start of the next block). The NES halves of RetroPlug's live and structural groups: a mesen role
// knob changed live, and a pin split left for Stereo, which restores the role's channel export mode (only a console
// with pins has one).
// Moved from RetroPlug's test-native/parity/edits.ts (part 3b); its Game Boy cases stay there.
import type { ParityCase } from "./group.js";
import { even, type Rig } from "./rig.js";
import { frames, BOOT_MS, phrase, ROMS } from "./scenes.js";

const SR = 48000;
const blocks = (n: number) => even(n, 512);
const play = (ms = 600) => ({ blocks: blocks(frames(SR, ms)), midi: phrase(SR, [0, 1, 2, 3]) });
const boot = () => ({ blocks: blocks(frames(SR, BOOT_MS)) });

const stereo = (name: string, setup: (rig: Rig) => unknown, segments: ParityCase["segments"]): ParityCase => ({
  name,
  sampleRate: SR,
  outputs: 2,
  audible: [0, 1],
  setup: (rig) => void setup(rig),
  segments,
});

export const liveEditsNes: ParityCase[] = [
  stereo("nes-apu-latency-live", (rig) => rig.add(ROMS.bliptoaster), [
    boot(),
    { ...play(), after: (rig) => void rig.project.systems.setRoleConfig(rig.id(0), "mesen", { apuLatencyMs: 3 }) },
    play(),
  ]),
  stereo("vrc6-expansion-volume-live", (rig) => rig.add(ROMS.vrc6), [
    boot(),
    {
      blocks: blocks(frames(SR, 1100)),
      midi: phrase(SR, [0, 1, 2, 3, 4, 5, 6, 7]),
      after: (rig) => void rig.project.systems.setRoleConfig(rig.id(0), "mesen", { expansionVolume: 40 }),
    },
    { blocks: blocks(frames(SR, 1100)), midi: phrase(SR, [0, 1, 2, 3, 4, 5, 6, 7]) },
  ]),
];

export const structuralEditsNes: ParityCase[] = [
  // Leaving a pin split puts back the channel-export mode the split armed.
  {
    name: "pinSplit-then-stereo",
    sampleRate: SR,
    outputs: 4,
    audible: [0, 1],
    setup: (rig) => {
      rig.add(ROMS.bliptoaster);
      rig.project.setAudioRouting("pinSplit");
    },
    segments: [boot(), { ...play(), after: (rig) => void rig.project.setAudioRouting("stereo") }, play()],
  },
];
