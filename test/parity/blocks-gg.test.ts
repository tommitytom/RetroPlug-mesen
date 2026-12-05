// Block partitioning for gg; the cases are in blocks.ts.
// Moved from RetroPlug's test-native/parity/blocks-gg.test.ts (part 3b).
import { runGroup } from "./group.js";
import { blockCases } from "./blocks.js";

runGroup("blocks-gg", blockCases("gg"), import.meta.url);
