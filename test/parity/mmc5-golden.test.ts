// The MMC5 golden: BlipToaster's MMC5 build, both MMC5 pulses beside the 2A03, under a MIDI pattern built to exercise
// what a lazily clocked MMC5 replays (both pulses, a stretch where the chip is silent and the 2A03 plays alone, notes
// landing at odd milliseconds so they start mid-stretch, overlaps, short and long notes) and a savestate round trip
// taken with both pulses sounding. Its baseline was recorded on Mesen 0.3.2's per-cycle MMC5, so it holds any later
// MMC5 clocking to the cycle-by-cycle chip sample for sample. Reading the chip's state before the round trip is part
// of the case: an observation that catches a lazy chip up must change nothing.
//
// Among the parity files because the renders compared must start from cores in the same state: tools/ci.sh powers
// cores on in a fixed one for this folder (RETROPLUG_DETERMINISTIC).
import { runGroup, type ParityCase } from "./group.js";
import { even, type Rig } from "./rig.js";
import { BOOT_MS, frames, ROMS } from "./scenes.js";

const SR = 48000;
const BLOCK = 512;
const PLAY_MS = 2200;

// BlipToaster's MIDI channels, zero-based: 1 is the 2A03's first pulse, 6 and 7 the MMC5's two pulses.
const PULSE_2A03 = 0;
const MMC5_PULSE1 = 5;
const MMC5_PULSE2 = 6;

type Midi = { at: number; bytes: number[] };
const at = (ms: number): number => frames(SR, ms);
const noteOn = (ms: number, ch: number, key: number, velocity: number): Midi => ({
  at: at(ms),
  bytes: [0x90 | ch, key, velocity],
});
const noteOff = (ms: number, ch: number, key: number): Midi => ({ at: at(ms), bytes: [0x80 | ch, key, 0] });
const note = (ms: number, ch: number, key: number, velocity: number, durationMs: number): Midi[] => [
  noteOn(ms, ch, key, velocity),
  noteOff(ms + durationMs, ch, key),
];

// The two notes still held when a segment ends, so the savestate after the first segment is taken mid-note.
const HELD: [number, number][] = [
  [MMC5_PULSE1, 36],
  [MMC5_PULSE2, 43],
];

/** About two seconds: full volume on the three channels, then overlaps, a 250 ms stretch with the MMC5 silent
 *  (380..630 ms, the 2A03 note alone), notes at odd milliseconds, and the two HELD notes from 1990 ms on, which the
 *  segment ends inside. `release` first lets go of the notes the previous segment left held. */
function pattern(release: boolean): Midi[] {
  const events: Midi[] = [];
  if (release) for (const [ch, key] of HELD) events.push(noteOff(0, ch, key));
  for (const ch of [PULSE_2A03, MMC5_PULSE1, MMC5_PULSE2]) events.push({ at: 0, bytes: [0xb0 | ch, 7, 127] });
  events.push(...note(50, MMC5_PULSE1, 60, 100, 300));
  events.push(...note(200, MMC5_PULSE2, 67, 80, 180));
  events.push(...note(420, PULSE_2A03, 48, 110, 200));
  events.push(...note(631, MMC5_PULSE1, 72, 60, 120));
  events.push(...note(1037, MMC5_PULSE2, 55, 127, 333));
  events.push(...note(1101, MMC5_PULSE1, 79, 100, 90));
  events.push(...note(1500, MMC5_PULSE1, 41, 90, 400));
  events.push(...note(1513, MMC5_PULSE2, 46, 90, 380));
  events.push(noteOn(1990, HELD[0][0], HELD[0][1], 90), noteOn(2003, HELD[1][0], HELD[1][1], 90));
  return events;
}

/** Before the round trip: read the chip (a lazy one catches up here), require both pulses sounding, then boot a copy
 *  from the savestate the core published and remove the original, so the next segment plays the restored chip. */
function roundTrip(rig: Rig): void {
  const id = rig.id(0);
  const chip = rig.session.backend.getExpansionAudioState(id);
  if (chip.chip !== "mmc5") throw new Error(`expected the MMC5's chip, got "${chip.chip}"`);
  if (!(chip.channels[0].volume > 0 && chip.channels[1].volume > 0))
    throw new Error(`both MMC5 pulses should sound at the savestate (volumes ${chip.channels.map((c) => c.volume).join(", ")})`);
  const copy = rig.project.systems.duplicateSystem(id);
  if (copy == null) throw new Error("duplicateSystem refused: the core published no savestate");
  if (!rig.project.systems.removeSystem(id)) throw new Error("removeSystem refused the original");
}

const blocks = (ms: number): number[] => even(frames(SR, ms), BLOCK);

const cases: ParityCase[] = [
  {
    name: "mmc5-midi-savestate",
    sampleRate: SR,
    outputs: 2,
    audible: [0, 1],
    setup: (rig) => void rig.add(ROMS.mmc5),
    segments: [
      { blocks: blocks(BOOT_MS) },
      { blocks: blocks(PLAY_MS), midi: pattern(false), after: roundTrip },
      { blocks: blocks(PLAY_MS), midi: pattern(true) },
    ],
  },
];

runGroup("mmc5-golden", cases, import.meta.url);
