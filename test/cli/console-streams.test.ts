// How many streams a lone system of this pack reports in each export mode, through the render a session drives
// (renderAudioPerChannel: one interleaved pair per stream): a NES one for the mix, three for the pins, four for the
// pins and the reference mix and five for its channels, whether the mesen role's channelExportMode or the routing arms
// the mode; a GBA, a Master System and a Game Gear the mix alone, whatever the mode. The ports each mode names are the descriptor's
// own, held by console-tables.test.ts; this holds that the core and the shell render that many. Moved from RetroPlug's
// test/consoles/registry.test.ts (its stream table's Mesen rows) when Mesen left RetroPlug.
import { test, expect, bootSession } from "retroplug-cli";
import { gbaRomIdle } from "./fixtures.js";
import { stage, stageRom } from "./rig.js";

const MODES = ["mix", "stereoModPins", "pinsPlusRef", "individualMono"];

const s = bootSession();
const systems = s.project.systems;
const NES = stageRom(s, "test/roms/bliptoaster.nes", "n.nes");
const SMS = stageRom(s, "test/roms/smsggdj_v0_45.sms", "s.sms");
const GG = stageRom(s, "test/roms/smsggdj_v0_45.gg", "g.gg");
const GBA = stage(s, "a.gba", gbaRomIdle());

/** The streams a lone system booted from `rom` reports after `arm` (handed its id), over a 100 ms render. */
function streamsOf(rom: string, arm: (id: number) => void): number {
  s.project.newProject(); // no other system, and the routing at its default
  const id = systems.addSystem(rom);
  if (id == null) throw new Error(`${rom} did not load`);
  arm(id);
  // A construct-time edit rebuilt the system under a new id: the live one is the project's only system.
  const live = systems.systems()[0].id;
  try {
    return s.audio.renderAudioPerChannel(live, 100).length;
  } finally {
    systems.removeSystem(live);
  }
}

/** The streams `rom` reports in each export mode, set through the mesen role. */
function byMode(rom: string): number[] {
  return MODES.map((mode) =>
    streamsOf(rom, (id) => {
      if (!systems.setRoleConfig(id, "mesen", { channelExportMode: mode })) throw new Error(`${rom}: ${mode} refused`);
    }),
  );
}

test("a NES reports 1, 3, 4 and 5 streams in the mix, pins, pins-plus-reference and channels modes", () => {
  expect(byMode(NES)).toEqual([1, 3, 4, 5]);
});

test("a NES under the pin and channel routings reports its pins and its channels", () => {
  expect(streamsOf(NES, () => expect(s.project.setAudioRouting("pinSplit")).toBe(true))).toBe(3);
  expect(streamsOf(NES, () => expect(s.project.setAudioRouting("channelSplit")).toBe(true))).toBe(5);
});

test("a GBA, a Master System and a Game Gear report the mix alone in every mode", () => {
  expect(byMode(GBA)).toEqual([1, 1, 1, 1]);
  expect(byMode(SMS)).toEqual([1, 1, 1, 1]);
  expect(byMode(GG)).toEqual([1, 1, 1, 1]);
});
