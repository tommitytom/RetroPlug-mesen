// Does a NES region change actually reach the core? RMS cannot answer that (a square's level does not
// depend on its frequency), and the "[NTSC]"/"[PAL]" banner is only printed at LoadRom, so both of the
// obvious signals are blind. The APU timer PERIOD is not: BlipToaster carries separate NTSC and PAL tuning
// tables and picks one from the detected region, so the same MIDI note is written as a DIFFERENT period
// per region while coming out at the same pitch in Hz.
//
// This exists because a hardware comparison had to run PAL (the bench NES is PAL) and it was not obvious
// whether the region knob was landing.
//
// ntscJapan is the Famicom's region, and the Famicom runs NTSC timing: the pack hands the core Ntsc for it, because
// upstream's NES has no NtscJapan timing at all (its APU frame counter kept a zero step table and spun forever in
// NesApu::Run, so a build at ntscJapan hung in LoadRom). A regression here hangs the file, which the harness cannot
// interrupt (the spin is native code under a synchronous call), rather than failing it.
// Moved from RetroPlug's test-native/nes-region-apply.test.ts (part 3b).
import { test, expect, skip, bootSession, Timeline, renderTimeline } from "retroplug-cli";
import type { ApuState } from "retroplug-cli";
import { stage, stageRom } from "./rig.js";

const NES = "test/roms/bliptoaster.nes";

/** Boot the ROM, optionally switch region, then read pulse1 while a C4 is sounding, and the noise and DMC timer
 *  periods, which come from per-region tables in the core rather than from the ROM. */
function periodFor(region: "ntsc" | "pal" | "ntscJapan" | null): {
  period: number;
  frequency: number;
  noisePeriod: number;
  dmcPeriod: number;
} {
  const s = bootSession();
  const id = s.project.systems.addSystem(NES);
  if (id == null) throw new Error("addSystem failed");
  if (region) {
    if (!s.project.systems.setRoleConfig(id, "mesen", { region })) throw new Error("setRoleConfig failed");
  }
  let apu: ApuState | null = null;
  const tl = new Timeline()
    .note(200, 60, { channel: 1, durationMs: 600 })
    .at(500, (sess) => (apu = sess.backend.getApuState(id)));
  renderTimeline(s, tl, { durationMs: 900, warmupMs: 1500 });
  s.project.systems.removeSystem(id);
  expect(apu != null).toBeTruthy();
  return {
    period: apu!.pulse1.period,
    frequency: apu!.pulse1.frequency,
    noisePeriod: apu!.noise.period,
    dmcPeriod: apu!.dmc.period,
  };
}

/** The frames system `id` runs over `ms` of render. */
function framesOver(s: ReturnType<typeof bootSession>, id: number, ms: number): number {
  const before = s.backend.getPpuState(id).frameCount;
  s.audio.renderAudio(ms);
  return s.backend.getPpuState(id).frameCount - before;
}

test("a live region change reaches the core: the APU timer period moves with it", () => {
  const s = bootSession();
  if (!s.backend.fileExists(NES)) skip("no NES rom");

  const ntsc = periodFor("ntsc");
  const pal = periodFor("pal");
  console.log(`[region] ntsc period ${ntsc.period} (${ntsc.frequency.toFixed(2)} Hz)`);
  console.log(`[region] pal  period ${pal.period} (${pal.frequency.toFixed(2)} Hz)`);

  // Both must be sounding at all.
  expect(ntsc.period > 0 && pal.period > 0).toBeTruthy();
  // The ROM's per-region tuning tables differ, so the written period must differ...
  expect(ntsc.period !== pal.period).toBeTruthy();
  // ...while both still land on C4, because that is the point of having two tables.
  expect(ntsc.frequency > 240 && ntsc.frequency < 290).toBeTruthy();
  expect(pal.frequency > 240 && pal.frequency < 290).toBeTruthy();
});

test("a live ntscJapan runs on NTSC timing: every timer period reads as ntsc's", () => {
  const s = bootSession();
  if (!s.backend.fileExists(NES)) skip("no NES rom");

  const ntsc = periodFor("ntsc");
  const japan = periodFor("ntscJapan");
  console.log(`[region] ntsc      ${JSON.stringify(ntsc)}`);
  console.log(`[region] ntscJapan ${JSON.stringify(japan)}`);
  expect(ntsc.period > 0).toBeTruthy();
  // The ROM picks its tuning table from the frame length it measures, and the core picks the noise and DMC tables
  // from its region: all four agree with ntsc's only when the core runs NTSC timing throughout.
  expect(japan).toEqual(ntsc);
});

test("a project at ntscJapan loads and runs, and so does a rebuild after a live switch to it", () => {
  const s = bootSession();
  if (!s.backend.fileExists(NES)) skip("no NES rom");

  // A load builds the core at the stored region from power-on.
  const rom = stageRom(s, NES, "region-ntsc-japan.nes");
  const roles = [{ kind: "mesen", config: { region: "ntscJapan" } }];
  const file = { schemaVersion: "4", settings: {}, systems: [{ platform: "nes", core: "mesen", romPath: rom, roles }] };
  const path = stage(s, "region-ntsc-japan.rplg", new TextEncoder().encode(JSON.stringify(file)));
  expect(s.project.load(path).kind).toBe("loaded");
  const loaded = s.project.systems.view();
  expect(loaded.length).toBe(1);
  expect(loaded[0].roles.find((r) => r.kind === "mesen")!.config.region).toBe("ntscJapan");
  const loadedFrames = framesOver(s, loaded[0].id, 100);
  console.log(`[region] loaded at ntscJapan: ${loadedFrames} frames in 100 ms`);
  expect(loadedFrames > 0).toBeTruthy();
  s.project.systems.removeSystem(loaded[0].id);

  // A live switch keeps the running core, and a construct-time change after it rebuilds the core at ntscJapan.
  const id = s.project.systems.addSystem(NES);
  if (id == null) throw new Error("addSystem failed");
  expect(s.project.systems.setRoleConfig(id, "mesen", { region: "ntscJapan" })).toBeTruthy();
  s.audio.renderAudio(100);
  expect(s.project.systems.setRoleConfig(id, "mesen", { channelExportMode: "individualMono" })).toBeTruthy();
  const rebuilt = s.project.systems.view();
  expect(rebuilt.length).toBe(1);
  const rebuiltFrames = framesOver(s, rebuilt[0].id, 100);
  console.log(`[region] rebuilt at ntscJapan: ${rebuiltFrames} frames in 100 ms`);
  expect(rebuiltFrames > 0).toBeTruthy();
  s.project.systems.removeSystem(rebuilt[0].id);
});
