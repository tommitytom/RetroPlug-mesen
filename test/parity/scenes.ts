// The systems and stimuli the parity groups share: how each in-repo ROM is brought up through the stores and made to
// sound. The stimulus helpers (`phrase`, `smsStart`) take the case's sample rate, and `smsStart` a block splitter, so
// the same scene can be rendered in any host block size.
// Moved from RetroPlug's test-native/parity/scenes.ts (part 3b), with the scenes the Mesen groups use.
import type { Rig, Segment } from "./rig.js";
import { buildSmsMetronomeSav, pokeMetronomeIntoWram, SMS_SYNC_IN24, SMS_SYNC_OFF, WRAM_BASE } from "./smsSyncSong.js";

export const ROMS = {
  bliptoaster: "test/roms/bliptoaster.nes",
  mmc5: "test/roms/bliptoaster-mmc5.nes",
  n163: "test/roms/bliptoaster-n163.nes",
  s5b: "test/roms/bliptoaster-s5b.nes",
  vrc6: "test/roms/bliptoaster-vrc6.nes",
  vrc7: "test/roms/bliptoaster-vrc7.nes",
  sms: "test/roms/smsggdj_v0_45.sms",
  gg: "test/roms/smsggdj_v0_45.gg",
} as const;

export type Blocks = (frames: number) => number[];

export const frames = (sampleRate: number, ms: number): number => Math.round((sampleRate * ms) / 1000);

const note = (ch: number, key: number, vel = 100) => [0x90 | ch, key, vel];
const off = (ch: number, key: number) => [0x80 | ch, key, 0];

/** A phrase of notes on `channels`, placed at irregular frames so they land inside blocks of every size,
 *  with one note-off and the next note-on sharing a frame (a tie: their list order is recorded). */
export function phrase(sampleRate: number, channels: number[], startMs = 0): { at: number; bytes: number[] }[] {
  const at = (ms: number) => frames(sampleRate, startMs + ms);
  const out: { at: number; bytes: number[] }[] = [];
  channels.forEach((ch, i) => {
    const key = 48 + ((7 * i) % 36); // 48..83, so key + 12 stays a valid MIDI key
    out.push({ at: at(3 + 37 * i), bytes: note(ch, key) });
    out.push({ at: at(211 + 37 * i), bytes: off(ch, key) });
    out.push({ at: at(211 + 37 * i), bytes: note(ch, key + 12, 90) });
    out.push({ at: at(397 + 41 * i) + 1, bytes: off(ch, key + 12) });
    out.push({ at: at(433 + 29 * i), bytes: note(ch, key + 5, 70) });
  });
  return out.sort((a, b) => a.at - b.at);
}

/** How long a system needs after power-on before MIDI reaches it: a BlipToaster build's ~1 s init plus margin (MIDI
 *  sent sooner is dropped, and what renders is only the boot). Every MIDI-driven scene renders this first. */
export const BOOT_MS = 1500;
export const NES_CHANNELS = [0, 1, 2, 3];

export const SMS_BOOT_MS = 3000;
const PAUSE = 7;

/** smsggdj as a new system, its battery seeding the options block (the SYNC mode). The cart does not
 *  autoload a song (smsSyncSong.ts has why), so `smsStart` pokes it in. With `sync` off the song free-runs;
 *  with it on (IN24) it waits for the host transport, which sms-sync turns into its clock. */
export function smsggdj(rig: Rig, machine: "sms" | "gg", sync: boolean): number {
  const rom = rig.rom(machine === "sms" ? ROMS.sms : ROMS.gg);
  rig.writeFile(rom.replace(/\.[^./]+$/, ".sav"), buildSmsMetronomeSav(sync ? SMS_SYNC_IN24 : SMS_SYNC_OFF));
  const id = rig.project.systems.addSystem(rom);
  if (id == null) throw new Error(`smsggdj (${machine}) did not build`);
  if (sync) rig.project.systems.setRoleConfig(id, "sms-sync", { machine });
  return id;
}

/** The segments that take a just-added smsggdj from power-on to playing: boot (3 s), poke the metronome
 *  song into work RAM, PAUSE. They are the boot segments; the case renders its own after them. */
export function smsStart(sampleRate: number, blocks: Blocks, slot = 0): Segment[] {
  return [
    {
      blocks: blocks(frames(sampleRate, SMS_BOOT_MS)),
      after: (rig) => {
        const id = rig.id(slot);
        const caps = { writeCpu: (_: number, addr: number, v: number) => rig.project.systems.writeRam(id, addr - WRAM_BASE, Uint8Array.of(v)) };
        if (pokeMetronomeIntoWram(caps, id) === 0) throw new Error("the metronome song did not differ from a blank one");
        rig.press(slot, PAUSE, true);
      },
    },
    { blocks: blocks(frames(sampleRate, 100)), after: (rig) => rig.press(slot, PAUSE, false) },
    { blocks: blocks(frames(sampleRate, 100)) },
  ];
}
