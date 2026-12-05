// F3 (cli/pitch.ts): detectPitch on real emulator-rendered 2A03 pulse, cross-checked against the white-box
// getApuState().pulse1.frequency (the emulator's own decoded Hz). This is the black-box tuning path; where a decoded-Hz
// readout exists it is the better oracle. The synthetic-tone cases stay in RetroPlug.
// Moved from RetroPlug's test-native/dsp-pitch.test.ts (part 3b).
import {
  test, expect, skip, bootSession, Timeline, renderTimeline, detectPitch, centsError, window,
} from "retroplug-cli";
import type { ApuState } from "retroplug-cli";

const NES = "test/roms/bliptoaster.nes";
const SR = 44100;

test("detectPitch on emulator 2A03 pulse matches getApuState decoded Hz within 5 cents", () => {
  const s = bootSession();
  if (!s.backend.fileExists(NES)) skip("no NES rom");

  // ch1 -> APU Pulse1 (ch2 is broken in this ROM). Sweep a few octaves.
  for (const note of [45, 57, 69, 81]) {
    const id = s.project.systems.addSystem(NES);
    if (id == null) throw new Error("addSystem failed");
    let apu: ApuState | null = null;
    const tl = new Timeline()
      .note(200, note, { channel: 1, velocity: 100, durationMs: 500 })
      .at(450, (sess) => (apu = sess.backend.getApuState(id)));
    const pcm = renderTimeline(s, tl, { durationMs: 900, warmupMs: 1100 });
    s.project.systems.removeSystem(id);

    const truth = apu!.pulse1.frequency; // the emulator's own decoded pitch = ground truth
    const p = detectPitch(window(pcm, 450, 16384, SR), { sampleRate: SR, fmin: 30 });
    console.log(`# note ${note}: apu=${truth.toFixed(2)}Hz detect=${p.hz.toFixed(2)}Hz (${centsError(p.hz, truth).toFixed(1)}c) conf=${p.confidence.toFixed(2)}`);
    expect(p.hz > 0 && Math.abs(centsError(p.hz, truth)) < 5).toBeTruthy();
  }
});
