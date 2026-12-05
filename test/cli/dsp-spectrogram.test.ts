// F4 (cli/spectrogram.ts): the STFT locates a tone in time+frequency, the rendered image maps frequency to
// the right rows (a tone row is brighter than an empty row), and the PNG path round-trips through the host's
// native pngEncode/pngDecode.
// Moved from RetroPlug's test-native/dsp-spectrogram.test.ts (part 3b).
import { test, expect, skip, bootSession, Timeline, renderTimeline, stft, toMono } from "retroplug-cli";

const NES = "test/roms/bliptoaster.nes";
const SR = 44100;

test("stft on an emulator 2A03 A440 shows the fundamental in a mid-note frame", () => {
  const s = bootSession();
  if (!s.backend.fileExists(NES)) skip("no NES rom");
  const id = s.project.systems.addSystem(NES)!;
  const tl = new Timeline().note(200, 69, { channel: 1, velocity: 100, durationMs: 500 });
  const pcm = renderTimeline(s, tl, { durationMs: 900, warmupMs: 1100 });
  s.project.systems.removeSystem(id);

  const sg = stft(toMono(pcm), { fftSize: 4096, hopMs: 20, sampleRate: SR });
  expect(sg.magDb.length > 0).toBeTruthy();
  // A frame ~450 ms in (mid-note): the loudest bin below 1 kHz is the ~440 Hz fundamental.
  const fi = Math.min(sg.magDb.length - 1, Math.round((0.45 - sg.times[0]) / (sg.times[1] - sg.times[0] || 1)));
  const db = sg.magDb[fi];
  let best = -Infinity, bestHz = 0;
  for (let i = 0; i < db.length; i++) { if (sg.freqs[i] > 1000) break; if (db[i] > best) { best = db[i]; bestHz = sg.freqs[i]; } }
  expect(Math.abs(bestHz - 440) < sg.binHz * 2).toBeTruthy();
});
