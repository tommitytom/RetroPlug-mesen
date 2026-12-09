// The emulated end of the N8 path: a NES adopted with Mesen's driveRealCart and the nes-n8-midi role takes routed host
// MIDI through the cartridge FIFO whole. A long SysEx (far past a MIDI event's inline data, so it rides the bytes path)
// loses no byte, and the note staged behind it still plays, so the ROM's parser read every byte up to the F7 and
// carried on. The cart side of the link (what rp.n8.nes pushes to a real N8) is RetroPlug's.
import { test, expect, skip, bootSession, Timeline, renderTimeline } from "retroplug-cli";
import type { ApuState, CoreTransportStats } from "retroplug-cli";

const NES = "test/roms/bliptoaster.nes";
const NOTE = 64;

function run(build: (tl: Timeline) => void): { pulse1: ApuState["pulse1"]; stats: CoreTransportStats } {
  const s = bootSession();
  if (!s.backend.fileExists(NES)) skip("no NES rom");
  const id = s.project.systems.adopt({
    romPath: NES,
    roles: [{ kind: "mesen", config: { driveRealCart: true } }, { kind: "nes-n8-midi", config: {} }],
  });
  if (id == null) throw new Error("adopt failed");
  let apu: ApuState | null = null;
  const tl = new Timeline();
  build(tl);
  tl.at(900, (sess) => (apu = sess.backend.getApuState(id)));
  renderTimeline(s, tl, { durationMs: 1000, warmupMs: 1000 });
  const stats = s.backend.getCoreTransportStats(id);
  s.project.systems.removeSystem(id);
  return { pulse1: apu!.pulse1, stats };
}

test("a long SysEx routed to a driveRealCart NES drops no byte and the note behind it plays", () => {
  const ref = run((tl) => tl.midi(200, [0x90, NOTE, 0x7f]));
  expect(ref.pulse1.period).toBeGreaterThan(0);
  expect(ref.stats.droppedBytes).toEqual(0);

  const sysex = [0xf0, 0x7d, 0x42];
  for (let i = 0; i < 600; i++) sysex.push(i & 0x7f);
  sysex.push(0xf7);
  const long = run((tl) => tl.midi(200, [...sysex, 0x90, NOTE, 0x7f]));
  expect(long.stats.droppedBytes).toEqual(0);
  expect(long.pulse1.period).toBe(ref.pulse1.period);
  expect(long.pulse1.envelopeVolume).toBeGreaterThan(0);
});
