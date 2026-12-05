// ConstructSpec.romBytes: the NES core's build loads TS-supplied effective ROM bytes INSTEAD of slurping romPath.
// Proven unambiguously by constructing with a nonexistent romPath but valid romBytes: on a build that slurped the bad
// path Mesen would return nullptr, and only the romBytes path boots it. The vehicle is the committed BlipToaster ROM.
// Moved from RetroPlug's test-native/bliptoaster-rom.test.ts and risa-rom.test.ts, whose romBytes cases were the same
// claim on two ROMs (part 3b).
import { test, expect, bootSession, DirectGraph } from "retroplug-cli";

const BLIPTOASTER_ROM = "test/roms/bliptoaster.nes";

test("romBytes boots a NES (Mesen) system over a nonexistent romPath", () => {
  const s = bootSession();
  const be = s.backend;
  const audio = s.audio;
  const graph = new DirectGraph(be, s.project.graph);

  const bytes = be.readFile(BLIPTOASTER_ROM)!;
  // romPath points at nothing; only romBytes can boot this. (Pre-fix Mesen slurps the path -> nullptr.)
  expect(graph.add({
    romPath: "/definitely/not/here/nope.nes", platform: "nes", core: "mesen", embeddedRom: "",
    savPath: null, statePath: null, romBytes: bytes,
  }, 11)).toBeTruthy();
  audio.renderAudio(600);
  const frame = be.getFrame(11);
  expect(frame != null && frame.published).toBeTruthy(); // booted from romBytes, not romPath
  console.log(`[rom-bytes] Mesen booted from spec.romBytes (nonexistent romPath)`);
  graph.remove(11);
});
