// Phase 1b: the NES + GBA + SMS/GG backends construct and boot a live core through the stores. The
// milestone signal is a PUBLISHED FRAMEBUFFER, not audio - getFrame(id).published flips true only once
// the core has rendered >=1 frame (the FrameBufferTriple stays unpublished while seq==0), so
// published==true after a render is a genuine "the emulation + render loop advanced" check that needs
// no input. (NES is silent until MIDI-driven and the host has no NES-MIDI path yet; Nanoloop GBA
// doesn't auto-play; an idle smsggdj plays nothing - so audio can't prove liveness here.) Each ROM is
// guarded with fileExists; the GBA ROM is not in this repo, so its case skips unless a by-hand run names the resources
// folder (`-- --resources <dir>`), and tools/ci.sh allows that one skip.
// Moved from RetroPlug's test-native/app-cores.test.ts (part 3b).
import { test, expect, skip, bootSession } from "retroplug-cli";
import { resourcesDir } from "./resources.js";
import { gbaRomIdle } from "./fixtures.js";
import { stage, stageRom } from "./rig.js";

// bliptoaster.nes + the smsggdj pair are committed in-repo; the GBA ROM lives only in the sibling
// resources tree, which resourcesDir() names.
const NES = "test/roms/bliptoaster.nes";
const SMS = "test/roms/smsggdj_v0_45.sms";
const GG = "test/roms/smsggdj_v0_45.gg";

// Boot `rom` through the stores, advance the core, and assert its framebuffer published (the core is
// live and rendering). Liveness is the published frame itself (getFrame, in-memory) - no screenshot /
// file write, so it can't be confused with a failed PNG write. No protocol node needed - this is a
// construct/boot/render proof, not a role test.
//
// `size` additionally pins the VISIBLE resolution. Worth asserting because Mesen's real per-console
// overscan defaults live in the .NET UI this build doesn't compile, so each system sets its own - and
// MesenVideoDevice min-clamps rather than failing, which would turn a drifted constant into a silently
// cropped picture instead of a test failure.
function bootsAndRenders(
  rom: string,
  expectPlatform: string,
  warmupMs: number,
  size?: { width: number; height: number },
): void {
  const s = bootSession();
  const be = s.backend;
  if (!be.fileExists(rom)) skip(`app-cores: ROM not found at ${rom}`);
  const project = s.project;
  const audio = s.audio;

  // Boot a copy in this file's own folder: loadRom defers to a sibling .rplg and adopts a sibling .sav, so the ROM's
  // own folder (the sibling resources tree, where a project may have been saved beside it) would decide the result.
  // A battery cart's sibling .sav comes with it, so the copy owns the battery the rebuild flushes into.
  const copy = `${be.configDir()}/app-cores/${rom.slice(rom.lastIndexOf("/") + 1)}`;
  expect(be.writeFileAtomic(copy, be.readFile(rom)!)).toBeTruthy();
  const sav = rom.slice(0, rom.lastIndexOf(".")) + ".sav";
  if (be.fileExists(sav)) {
    expect(be.writeFileAtomic(copy.slice(0, copy.lastIndexOf(".")) + ".sav", be.readFile(sav)!)).toBeTruthy();
  }
  const res = project.systems.loadRom(copy);
  expect(res != null && "system" in res).toBeTruthy(); // a real system id, not a deferred project
  const id = (res as { system: number }).system;
  expect(project.systems.view()[0].platform).toBe(expectPlatform); // classified + routed to the right core

  audio.renderAudio(warmupMs); // advance the CPU + PPU/renderer
  const frame = be.getFrame(id);
  const published = frame?.published ?? false; // >=1 published frame == the core rendered
  console.log(`[app-cores] ${expectPlatform} published=${published} ${frame?.width}x${frame?.height}`);
  expect(published).toBeTruthy(); // >=1 frame rendered -> the backend built a live, running core
  if (size) {
    expect(frame?.width).toBe(size.width);
    expect(frame?.height).toBe(size.height);
  }
  project.systems.removeSystem(id);
}

test("the NES backend boots a live Mesen core through the stores (framebuffer liveness)", () => {
  bootsAndRenders(NES, "nes", 500); // NES has no boot screen - renders immediately
});

test("the GBA backend boots a live Mesen core (HLE BIOS) through the stores (framebuffer liveness)", () => {
  const dir = resourcesDir();
  if (dir == null) skip("app-cores: the GBA ROM is in the resources folder, which no --resources names");
  bootsAndRenders(dir + "/roms/nanoloop287d.gba", "gba", 1000); // HLE boot; a beat to settle into the ROM
});

test("the SMS backend boots a live Mesen core through the stores (framebuffer liveness)", () => {
  bootsAndRenders(SMS, "sms", 1000, { width: 256, height: 192 });
});

test("the Game Gear backend picks the GG machine, not SMS (geometry is the proof)", () => {
  // The ONLY end-to-end check that the .gg path doesn't quietly fall through to Master System. Both
  // machines share one system class and one Z80, so a wrong choice runs perfectly and sounds fine - the
  // visible resolution is what gives it away. The machine reaches Mesen as the STAGED FILE'S EXTENSION
  // (SmsConsole::LoadRom reads nothing else), so this covers the whole platform -> gameGear -> stageRom
  // chain in one assertion.
  bootsAndRenders(GG, "gg", 1000, { width: 160, height: 144 });
});

test("a NES boots on Mesen with the mesen role then the n8 MIDI role, an SMS and a GBA with the mesen role alone", () => {
  // The SDK's CLI links the n8 package, whose ROM provider attaches `nes-n8-midi` to every NES after the core's own
  // role; a Sega cart and a GBA get none. Moved from RetroPlug's
  // tools/fixtures/ts-harness-console/tests/console.test.ts (the NES and SMS) and
  // test/system-settings/registry.test.ts (the provider order for a NES and a GBA), which ran them while Mesen was
  // part of RetroPlug.
  const s = bootSession();
  const cases: [string, string, string[]][] = [
    [stageRom(s, NES, "roles-bliptoaster.nes"), "nes", ["mesen", "nes-n8-midi"]],
    [stageRom(s, SMS, "roles-smsggdj.sms"), "sms", ["mesen"]],
    [stage(s, "roles-idle.gba", gbaRomIdle()), "gba", ["mesen"]],
  ];
  for (const [rom, platform, kinds] of cases) {
    const id = s.project.systems.addSystem(rom);
    expect(id != null, rom).toBe(true);
    try {
      s.audio.renderAudio(200); // a core that crashes on its first frames fails here
      const view = s.project.systems.view().find((v) => v.id === id)!;
      expect(view.platform, rom).toBe(platform);
      expect(view.core, rom).toBe("mesen");
      expect(view.roles.map((r) => r.kind), rom).toEqual(kinds);
    } finally {
      s.project.systems.removeSystem(id!);
    }
  }
});
