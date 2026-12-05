// Live mesen settings changed while audio runs (the APU latency, a VRC6 build's expansion volume); the cases are in
// edits.ts.
// Moved from RetroPlug's test-native/parity/edits-live.test.ts (part 3b): its NES cases.
import { runGroup } from "./group.js";
import { liveEditsNes } from "./edits.js";

runGroup("edits-live-nes", liveEditsNes, import.meta.url);
