// F6 (cli/reg-decode.ts): decodeExpansionWrites reconstructs the ROM's programmed expansion-audio
// registers from the drainEvents write log, and its freqReg agrees with F1's live decoded state
// (getExpansionAudioState().period) - the white-box write-path <-> live-state cross-check.
// Moved from RetroPlug's test-native/dsp-reg-decode.test.ts (part 3b).
import { test, expect, skip, bootSession, Timeline, renderTimeline, decodeExpansionWrites } from "retroplug-cli";
import type { DebugEvent, ExpansionAudioState } from "retroplug-cli";

const VRC6 = "test/roms/bliptoaster-vrc6.nes";

test("decodeExpansionWrites(vrc6) reconstructs the note-on registers; freqReg matches the live period", () => {
  const s = bootSession();
  if (!s.backend.fileExists(VRC6)) skip("no VRC6 rom");
  const id = s.project.systems.addSystem(VRC6);
  if (id == null) throw new Error("addSystem failed");

  // Warm the debugger early (drainEvents inits it lazily + only logs while live), fire a note, poll densely
  // around the note-on to catch the write frame, then snapshot the live state mid-note.
  const acc: DebugEvent[] = [];
  const snap: { v: ExpansionAudioState | null } = { v: null };
  const tl = new Timeline().at(10, (sess) => sess.backend.drainEvents(id));
  tl.note(200, 69, { channel: 6, velocity: 127, durationMs: 400 });
  for (let t = 150; t <= 340; t += 4) tl.at(t, (sess) => { const e = sess.backend.drainEvents(id); if (e.length) acc.push(...e); });
  tl.at(450, (sess) => { snap.v = sess.backend.getExpansionAudioState(id); });
  renderTimeline(s, tl, { durationMs: 800, warmupMs: 1100 });
  s.project.systems.removeSystem(id);

  const dec = decodeExpansionWrites(acc, "vrc6");
  expect(dec.vrc6 != null && dec.vrc6.length === 3).toBeTruthy();
  const p1 = dec.vrc6![0];
  console.log(`# decoded pulse1: freqReg=${p1.freqReg} enabled=${p1.enabled} duty=${p1.duty} vol=${p1.volume} shift=${p1.freqShift} halt=${p1.haltAudio}`);

  // The note-on programmed a real timer + keyed the channel on.
  expect(p1.kind === "pulse" && p1.enabled && p1.freqReg > 0 && p1.volume > 0).toBeTruthy();
  // Cross-check F6 (write log) against F1 (live state): same frequency register.
  const live = snap.v!;
  expect(live != null && live.chip === "vrc6").toBeTruthy();
  expect(p1.freqReg === live.channels[0].period).toBeTruthy();
  // Voice 2 is the saw.
  expect(dec.vrc6![2].kind === "saw").toBeTruthy();
});
