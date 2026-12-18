// The NES's speed knobs end to end on the SDK's CLI: a role edit reaches the core as its node's settings, live, and
// the core's fast-video counts (getPpuState's fastLite / fastPartial / fastConverted) say what the PPU planned. With no
// edit the host resolves `auto` to exact (a CLI is no perf host), so no frame is planned fast; "fast" then plans fast
// frames, and "exact" stops them again.
import { test, expect, bootSession, type PpuState } from "retroplug-cli";

const NES = "test/roms/bliptoaster.nes";

/** The frames fast video planned lite or partial, a converted one included. */
const fastFrames = (p: PpuState): number => p.fastLite + p.fastPartial + p.fastConverted;

test("video: auto runs exact on the CLI, fast plans fast frames, and exact stops them, all live", () => {
  const s = bootSession();
  const id = s.project.systems.addSystem(NES);
  expect(id != null).toBe(true);
  s.audio.renderAudio(1500);
  const exact = s.backend.getPpuState(id!);
  expect(fastFrames(exact)).toBe(0);
  // Running exact, every frame counts as full: each frame the PPU has started since power-on but the one in progress,
  // and the one before it too past the picture, where frameCount has already moved on.
  expect(exact.fastFull > 0).toBe(true);
  expect(exact.fastFull).toBe(exact.frameCount - (exact.scanline >= 240 ? 2 : 1));
  expect(s.project.systems.setRoleConfig(id!, "mesen", { video: "fast" })).toBe(true);
  s.audio.renderAudio(1000);
  expect(fastFrames(s.backend.getPpuState(id!)) > 0).toBe(true);
  expect(s.project.systems.setRoleConfig(id!, "mesen", { video: "exact" })).toBe(true);
  s.audio.renderAudio(100); // the frame in progress was planned fast
  const settled = fastFrames(s.backend.getPpuState(id!));
  s.audio.renderAudio(1000);
  expect(fastFrames(s.backend.getPpuState(id!))).toBe(settled);
  s.project.systems.removeSystem(id!);
});
