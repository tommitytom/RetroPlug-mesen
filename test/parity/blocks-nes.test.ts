// Block partitioning for nes; the cases are in blocks.ts.
// Moved from RetroPlug's test-native/parity/blocks-nes.test.ts (part 3b).
import { runGroup } from "./group.js";
import { blockCases } from "./blocks.js";

runGroup("blocks-nes", blockCases("nes"), import.meta.url);
