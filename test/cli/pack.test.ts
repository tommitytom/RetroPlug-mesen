// The pack built on its own and loaded by the SDK's retroplug-cli (tools/ci.sh puts its version folder on the pack
// path): its consoles boot and play through the CLI's public SDK, and its app and consoles halves load as a pack's
// halves do. The SDK's CLI is built without Mesen, so a NES or SMS system that boots at all is the pack's. Run from the
// repo's root, which the ROM paths are relative to.
import { test, expect, bootSession, Timeline, renderTimeline } from "retroplug-cli";
import type { ApuState } from "retroplug-cli";

const NES = "test/roms/bliptoaster.nes";

test("the NES boots BlipToaster from the pack, and a channel 1 note drives pulse 1", () => {
  const s = bootSession();
  const id = s.project.systems.addSystem(NES);
  expect(id != null).toBe(true);
  let apu: ApuState | null = null;
  const tl = new Timeline().midi(200, [0x90, 64, 0x7f]).at(600, (sess) => (apu = sess.backend.getApuState(id!)));
  renderTimeline(s, tl, { durationMs: 700, warmupMs: 1000 });
  s.project.systems.removeSystem(id!);
  expect(apu!.pulse1.period).toBeGreaterThan(0);
  expect(apu!.pulse1.envelopeVolume).toBeGreaterThan(0);
});

// A ROM's sibling .sav is adopted by addSystem, so test/roms/smsggdj_v0_45.sav is load-bearing: without it each case
// would write a fresh battery file into the repo.
const SMS_GG = [["Master System", "test/roms/smsggdj_v0_45.sms"], ["Game Gear", "test/roms/smsggdj_v0_45.gg"]];
for (const [name, rom] of SMS_GG) {
  test(`the ${name} boots smsggdj from the pack and runs a second of audio blocks`, () => {
    const s = bootSession();
    const id = s.project.systems.addSystem(rom);
    expect(id != null).toBe(true);
    // smsggdj is silent on its own, so the PCM checks only hold the block's shape; a non-null id is the proof the
    // pack booted it, since the SDK's CLI is built without Mesen.
    const pcm = s.audio.renderAudio(1000);
    s.project.systems.removeSystem(id!);
    expect(pcm.length).toBe(2 * 44100);
    expect(pcm.every((v) => Number.isFinite(v))).toBe(true);
  });
}

test("the app and consoles halves load: the NES's real-cart opt-out is a mesen role field, on by default", async () => {
  // RetroPlug's ui.test.ts holds the Drive Real Cart row to the same field; the ui half needs the UI's contract
  // modules, which the CLI does not serve, so that half stays there until the tests move (part 3b).
  const { MESEN_ROLE } = await import("pack:mesen/app");
  const consoles = (await import("pack:mesen/consoles")).default;
  const nes = consoles.consoles.find((d) => d.platforms.some((p) => p.id === "nes"));
  expect(nes !== undefined).toBe(true);
  const optOut = nes.platforms.find((p) => p.id === "nes").realCartOptOut;
  expect(typeof optOut).toBe("string");
  expect(MESEN_ROLE.schema.parse({})[optOut]).toBe(true);
});
