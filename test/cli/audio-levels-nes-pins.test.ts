// The other NES per-channel shape: the two 2A03 "stereo-mod" pins (Pulse | TND) plus the lumped
// Expansion term (channelExportMode stereoModPins). Measurement harness, not a regression guard.
// Run with:  retroplug-cli --pack <pack> test test/cli audio-levels-nes-pins
// Moved from RetroPlug's test-native/audio-levels-nes-pins.test.ts (part 3b).
import { test, expect, skip, bootSession } from "retroplug-cli";
import { report, sustainPerChannel, AUDIBLE } from "./audio-levels-lib.js";

const NES = "test/roms/bliptoaster.nes";
const NOTES = [[0x90, 48, 127], [0x91, 55, 127], [0x92, 43, 127], [0x93, 60, 127], [0x94, 60, 127]];
const PINS = ["Pulse pin", "TND pin", "Expansion"];

test("audio levels: Mesen NES 2A03 pins (n8-midi, stereoModPins)", () => {
  const s = bootSession();
  const be = s.backend;
  if (!be.fileExists(NES)) skip(`no ROM at ${NES}`);
  const project = s.project;
  const audio = s.audio;
  const id = project.systems.adopt({
    romPath: NES,
    roles: [
      { kind: "nes-n8-midi", config: {} },
      { kind: "mesen", config: { channelExportMode: "stereoModPins" } },
    ],
  });
  if (id == null) throw new Error("adopt failed");

  audio.renderAudio(1500);
  audio.stageMidiIn(NOTES[0]);
  audio.renderAudio(200);

  console.log("[nes pins] both pulses");
  sustainPerChannel(audio, id, NOTES.slice(0, 2), 2000, 8).forEach((b, k) => report(PINS[k], b));
  console.log("[nes pins] triangle + noise + DMC");
  sustainPerChannel(audio, id, NOTES.slice(2), 2000, 8).forEach((b, k) => report(PINS[k], b));
  console.log("[nes pins] all 5 voices");
  const peaks = sustainPerChannel(audio, id, NOTES, 3000, 12).map((b, k) => report(PINS[k], b));

  // Only the two 2A03 pins are asserted. The third term is the lumped Expansion output, which is
  // genuinely silent on a cart with no expansion chip - asserting it would fail on the fixture rather
  // than on the routing.
  expect(peaks[0], `${PINS[0]} pin`).toBeGreaterThan(AUDIBLE);
  expect(peaks[1], `${PINS[1]} pin`).toBeGreaterThan(AUDIBLE);
  project.systems.removeSystem(id);
});
