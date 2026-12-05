// F7 (cli/audio-assert.ts): the ergonomic assertions - assertInTune / assertPitchInTune throw only when out
// of tune; spectralFingerprint is stable for identical audio and moves for different timbre; and the F1->F7
// path (decoded Hz -> assertInTune) proves VRC6 A4 is in tune, the test that was missing when N163 shipped.
// Moved from RetroPlug's test-native/dsp-audio-assert.test.ts (part 3b).
import { test, expect, skip, bootSession, Timeline, renderTimeline, assertInTune } from "retroplug-cli";
import type { ExpansionAudioState } from "retroplug-cli";

const VRC6 = "test/roms/bliptoaster-vrc6.nes";

function threw(fn: () => void): boolean { try { fn(); return false; } catch { return true; } }
test("F1 -> F7: VRC6 A4 decoded Hz is in tune (the test missing when N163 shipped sharp)", () => {
  const s = bootSession();
  if (!s.backend.fileExists(VRC6)) skip("no VRC6 rom");
  const id = s.project.systems.addSystem(VRC6)!;
  let st: ExpansionAudioState | null = null;
  const tl = new Timeline()
    .note(200, 69, { channel: 6, velocity: 127, durationMs: 400 })
    .at(450, (sess) => (st = sess.backend.getExpansionAudioState(id)));
  renderTimeline(s, tl, { durationMs: 800, warmupMs: 1100 });
  s.project.systems.removeSystem(id);
  // Use the decoded Hz (F1) as the oracle - white-box, exact.
  expect(!threw(() => assertInTune(st!.channels[0].frequency, 440, { tolCents: 10 }))).toBeTruthy();
});
