// A structural edit made while audio runs that only a pin-bearing console has (a pin split left for Stereo); the case
// is in edits.ts.
// Moved from RetroPlug's test-native/parity/edits-structure.test.ts (part 3b): its NES case.
import { runGroup } from "./group.js";
import { structuralEditsNes } from "./edits.js";

runGroup("edits-structure-nes", structuralEditsNes, import.meta.url);
