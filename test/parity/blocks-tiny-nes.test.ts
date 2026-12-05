// 1-frame blocks and FL-style ragged splits for nes; the cases are in blocks-tiny.ts.
// Moved from RetroPlug's test-native/parity/blocks-tiny-nes.test.ts (part 3b).
import { runGroup } from "./group.js";
import { tinyCases } from "./blocks-tiny.js";

runGroup("blocks-tiny-nes", tinyCases("nes"), import.meta.url);
