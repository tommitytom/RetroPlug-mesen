// Block partitioning for sms; the cases are in blocks.ts.
// Moved from RetroPlug's test-native/parity/blocks-sms.test.ts (part 3b).
import { runGroup } from "./group.js";
import { blockCases } from "./blocks.js";

runGroup("blocks-sms", blockCases("sms"), import.meta.url);
