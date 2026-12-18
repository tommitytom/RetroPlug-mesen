// The MMC5 golden: BlipToaster's MMC5 build, both MMC5 pulses beside the 2A03, under a MIDI pattern built to exercise
// what a lazily clocked MMC5 replays (both pulses, a stretch where the chip is silent and the 2A03 plays alone, notes
// landing at odd milliseconds so they start mid-stretch, overlaps, short and long notes, and a note in the chip's
// envelope mode whose length counter runs, so its own 240 Hz ticks change what it plays), a savestate round trip taken
// with both pulses sounding, and a console reset mid-note. Its baseline was recorded on Mesen 0.3.2's per-cycle MMC5,
// so it holds any later MMC5 clocking to the cycle-by-cycle chip sample for sample. Reading the chip's state mid-note,
// on the system that then plays on, is part of the case: an observation that catches a lazy chip up must change
// nothing, and the segments after it hash what that system plays next.
//
// Among the parity files because the renders compared must start from cores in the same state: tools/ci.sh powers
// cores on in a fixed one for this folder (RETROPLUG_DETERMINISTIC).
import { runGroup, type ParityCase } from "./group.js";
import { even, type Rig, type Segment } from "./rig.js";
import { BOOT_MS, frames, ROMS } from "./scenes.js";

const SR = 48000;
const BLOCK = 512;
const PLAY_MS = 3300;
// Where the pattern's play is cut for the observation, and for the reset: odd milliseconds inside two notes at once,
// the MMC5's first pulse playing 1101..1191 ms and its second 1037..1370 ms.
const OBSERVE_MS = 1151;
const RESET_MS = 1163;

// BlipToaster's MIDI channels, one-based 1, 6 and 7 (0, 5 and 6 here): the 2A03's first pulse and the MMC5's two
// pulses.
const PULSE_2A03 = 0;
const MMC5_PULSE1 = 5;
const MMC5_PULSE2 = 6;

// BlipToaster's controls for an MMC5 pulse, as the build in test/roms reads them: envelope mode (64 and up the
// hardware envelope, below it constant volume), sustain (64 and up, the default, the note holds; below it the envelope
// decays once and the length counter runs), the envelope's decay rate (the value over 8 is the divider's reload) and
// the length counter's load (the value over 4 indexes the chip's length table; from the next note).
const CC_ENVELOPE = 20;
const CC_SUSTAIN = 21;
const CC_DECAY = 22;
const CC_LENGTH = 23;

type Midi = { at: number; bytes: number[] };
const at = (ms: number): number => frames(SR, ms);
const cc = (ms: number, ch: number, control: number, value: number): Midi => ({
  at: at(ms),
  bytes: [0xb0 | ch, control, value],
});
const noteOn = (ms: number, ch: number, key: number, velocity: number): Midi => ({
  at: at(ms),
  bytes: [0x90 | ch, key, velocity],
});
const noteOff = (ms: number, ch: number, key: number): Midi => ({ at: at(ms), bytes: [0x80 | ch, key, 0] });
const note = (ms: number, ch: number, key: number, velocity: number, durationMs: number): Midi[] => [
  noteOn(ms, ch, key, velocity),
  noteOff(ms + durationMs, ch, key),
];

// The two notes still held when the pattern's play ends, so the savestate the round trip boots is taken mid-note.
const HELD: [number, number][] = [
  [MMC5_PULSE1, 36],
  [MMC5_PULSE2, 43],
];

/** PLAY_MS of MIDI: full volume on the three channels, then overlaps, a 250 ms stretch with the MMC5 silent
 *  (380..630 ms, the 2A03 note alone), an envelope-mode note on the MMC5's first pulse (767 ms), notes at odd
 *  milliseconds, and the two HELD notes from 1990 ms on, held to the end, 1.3 s later. `release` first lets go of the
 *  notes the previous play left held. */
function pattern(release: boolean): Midi[] {
  const events: Midi[] = [];
  if (release) for (const [ch, key] of HELD) events.push(noteOff(0, ch, key));
  for (const ch of [PULSE_2A03, MMC5_PULSE1, MMC5_PULSE2]) events.push({ at: 0, bytes: [0xb0 | ch, 7, 127] });
  events.push(...note(50, MMC5_PULSE1, 60, 100, 300));
  events.push(...note(200, MMC5_PULSE2, 67, 80, 180));
  events.push(...note(420, PULSE_2A03, 48, 110, 200));
  events.push(...note(631, MMC5_PULSE1, 72, 60, 120));
  // The envelope note: the first pulse decays from full volume a level every 6 of the chip's 240 Hz ticks (decay 40),
  // and its length counter silences it 24 ticks in (load 72, index 18), mid-decay, so the ticks are what change its
  // output. The pulse is back on constant volume and sustain before its next note. The note is low (C3) so its
  // timer's high byte differs from that next note's: BlipToaster reloads the length counter, which ran out, only
  // through a write of the high byte, and skips that write for a sustained note whose high byte is unchanged.
  events.push(cc(755, MMC5_PULSE1, CC_ENVELOPE, 127), cc(756, MMC5_PULSE1, CC_SUSTAIN, 0));
  events.push(cc(757, MMC5_PULSE1, CC_DECAY, 40), cc(758, MMC5_PULSE1, CC_LENGTH, 72));
  events.push(...note(767, MMC5_PULSE1, 48, 100, 230));
  events.push(cc(1050, MMC5_PULSE1, CC_ENVELOPE, 0), cc(1051, MMC5_PULSE1, CC_SUSTAIN, 127));
  events.push(...note(1037, MMC5_PULSE2, 55, 127, 333));
  events.push(...note(1101, MMC5_PULSE1, 79, 100, 90));
  events.push(...note(1500, MMC5_PULSE1, 41, 90, 400));
  events.push(...note(1513, MMC5_PULSE2, 46, 90, 380));
  events.push(noteOn(1990, HELD[0][0], HELD[0][1], 90), noteOn(2003, HELD[1][0], HELD[1][1], 90));
  return events;
}

const blocks = (ms: number): number[] => even(frames(SR, ms), BLOCK);

/** One play of `events` over PLAY_MS as two segments cut at `cutMs` (the later one's events counted from the cut),
 *  with `between` run at the cut. */
function cutAt(events: Midi[], cutMs: number, between: (rig: Rig) => void): [Segment, Segment] {
  const cut = at(cutMs);
  return [
    { blocks: even(cut, BLOCK), midi: events.filter((e) => e.at < cut), after: between },
    {
      blocks: even(at(PLAY_MS) - cut, BLOCK),
      midi: events.filter((e) => e.at >= cut).map((e) => ({ at: e.at - cut, bytes: e.bytes })),
    },
  ];
}

/** Throw unless system `id`'s expansion chip is the MMC5 with both pulses sounding. */
function bothPulsesSound(rig: Rig, id: number, where: string): void {
  const chip = rig.session.backend.getExpansionAudioState(id);
  if (chip.chip !== "mmc5") throw new Error(`expected the MMC5's chip ${where}, got "${chip.chip}"`);
  const volumes = chip.channels.map((c) => c.volume);
  if (!(volumes[0] > 0 && volumes[1] > 0))
    throw new Error(`both MMC5 pulses should sound ${where} (volumes ${volumes.join(", ")})`);
}

/** Mid-note, read the chip of the system that plays on (a lazy one catches up here): the rest of the play, the round
 *  trip and the play after it hash what that system does next, so an observation that changed the chip shows there. */
function observe(rig: Rig): void {
  bothPulsesSound(rig, rig.id(0), "at the observation");
}

/** The round trip: boot a copy from the core's last published savestate (republished as the core runs, so up to about
 *  1 s old; the HELD notes sound through the play's last 1.3 s, so it is taken mid-note), require both pulses sounding
 *  on the copy, and remove the original, so the next play is the restored chip's. */
function roundTrip(rig: Rig): void {
  const id = rig.id(0);
  const copy = rig.project.systems.duplicateSystem(id);
  if (copy == null) throw new Error("duplicateSystem refused: the core published no savestate");
  bothPulsesSound(rig, copy, "on the copy the savestate booted");
  if (!rig.project.systems.removeSystem(id)) throw new Error("removeSystem refused the original");
}

/** A console reset mid-note on the restored system, with nothing observing the chip first, so the region change and
 *  the reset are what catch a lazy one up: a region change resets the NES in place at the next block, and the rest of
 *  the play is the rebooted cart's under PAL timing. */
function resetMidNote(rig: Rig): void {
  if (!rig.project.systems.setRoleConfig(rig.id(0), "mesen", { region: "pal" }))
    throw new Error("setRoleConfig refused the region change");
}

const [observed, played] = cutAt(pattern(false), OBSERVE_MS, observe);
const [restored, rebooted] = cutAt(pattern(true), RESET_MS, resetMidNote);

const cases: ParityCase[] = [
  {
    name: "mmc5-midi-savestate",
    sampleRate: SR,
    outputs: 2,
    audible: [0, 1],
    setup: (rig) => void rig.add(ROMS.mmc5),
    segments: [{ blocks: blocks(BOOT_MS) }, observed, { ...played, after: roundTrip }, restored, rebooted],
  },
];

runGroup("mmc5-golden", cases, import.meta.url);
