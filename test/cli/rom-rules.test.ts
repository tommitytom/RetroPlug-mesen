// The ROM rules pack.json publishes (RetroPlug's docs/downloadable-packs-part5-design.md section 1) agree with this
// pack's own detectors: a file with one of the platforms' extensions matches exactly the rule of the platform the
// detectors place it on, and none when they place it nowhere. The index offers Mesen by the rules; Mesen opens a
// ROM by the detectors.
import { test, expect, bootSession, parseRomRules, romRulesProblems, matchRules, memoryReader } from "retroplug-cli";
import { nesRom } from "./fixtures.js";

// The Game Boy Advance logo ts/consoles.ts's detector tests at 0x04.
const GBA_LOGO = [
  0x24, 0xff, 0xae, 0x51, 0x69, 0x9a, 0xa2, 0x21, 0x3d, 0x84, 0x82, 0x0a, 0x84, 0xe4, 0x09, 0xad,
  0x11, 0x24, 0x8b, 0x98, 0xc0, 0x81, 0x7f, 0x21, 0xa3, 0x52, 0xbe, 0x19, 0x93, 0x09, 0xce, 0x20,
];

const read = (path: string): Uint8Array => {
  const bytes = bootSession().backend.readFile(path);
  if (bytes == null) throw new Error(`cannot read ${path}`);
  return bytes;
};

const pack = JSON.parse(new TextDecoder().decode(read("pack.json")));
const rules = parseRomRules(pack.romRules, pack.provides.platforms);

// The descriptors' platforms, with the detectors in the order the registry runs them (by rank, the cheap tier first).
async function descriptors() {
  const consoles = (await import("pack:mesen/consoles")).default.consoles;
  return [...consoles].sort((a, b) => a.detect.rank - b.detect.rank);
}

// RetroPlug's classifyRom for a whole buffer: the first detector that answers, else the extension-only platform.
async function classify(bytes: Uint8Array, ext: string): Promise<string | null> {
  const ds = await descriptors();
  for (const d of ds) {
    const found = d.detect.run(bytes.subarray(0, d.detect.prefixBytes), ext);
    if (found != null) return found;
  }
  for (const d of ds) {
    for (const p of d.platforms) if (p.extensionOnly && p.extensions.includes(ext)) return p.id;
  }
  return null;
}

async function matched(bytes: Uint8Array, name: string): Promise<string[]> {
  const hits = await matchRules(rules, name, memoryReader(bytes));
  return hits.map((i: number) => rules[i].platform);
}

async function agree(bytes: Uint8Array, name: string, platform: string | null) {
  const ext = name.slice(name.lastIndexOf("."));
  expect(await classify(bytes, ext)).toBe(platform);
  expect(await matched(bytes, name)).toEqual(platform == null ? [] : [platform]);
}

test("pack.json's romRules are well formed, one per platform, and carry the platforms' own extensions", async () => {
  expect(romRulesProblems(pack.romRules, pack.provides.platforms)).toEqual([]);
  expect(rules.length).toBe(pack.romRules.length);
  const platforms = (await descriptors()).flatMap((d) => d.platforms);
  expect([...pack.provides.platforms].sort()).toEqual(platforms.map((p) => p.id).sort());
  for (const id of pack.provides.platforms) {
    const own = rules.filter((r) => r.platform === id);
    expect(own.length).toBe(1);
    expect(own[0].extensions).toEqual(platforms.find((p) => p.id === id).extensions);
  }
});

const ROMS: [string, string][] = [
  ["test/roms/bliptoaster.nes", "nes"],
  ["test/roms/bliptoaster-mmc5.nes", "nes"],
  ["test/roms/bliptoaster-n163.nes", "nes"],
  ["test/roms/bliptoaster-s5b.nes", "nes"],
  ["test/roms/bliptoaster-vrc6.nes", "nes"],
  ["test/roms/bliptoaster-vrc7.nes", "nes"],
  ["test/roms/smsggdj_v0_45.sms", "sms"],
  ["test/roms/smsggdj_v0_45.gg", "gg"],
];
for (const [path, platform] of ROMS) {
  test(`the rules and the detectors agree on ${path}`, async () => {
    await agree(read(path), path.slice(path.lastIndexOf("/") + 1), platform);
  });
}

function gbaRom(): Uint8Array {
  const b = new Uint8Array(0xc0);
  b.set(GBA_LOGO, 4);
  return b;
}

test("the rules and the detectors agree on a synthetic GBA ROM, and on one whose logo is one byte off", async () => {
  await agree(gbaRom(), "x.gba", "gba");
  const bad = gbaRom();
  bad[4 + GBA_LOGO.length - 1] ^= 0xff;
  await agree(bad, "x.gba", null);
});

test("the rules and the detectors agree on a .nes with and without the iNES magic", async () => {
  await agree(new Uint8Array(0x4000), "x.nes", null);
  await agree(nesRom(), "x.nes", "nes");
});

test("the rules and the detectors agree on a headerless .sms and .gg (the extension-only fallback)", async () => {
  await agree(new Uint8Array(0x8000), "x.sms", "sms");
  await agree(new Uint8Array(0x8000), "x.gg", "gg");
});

test("a file with none of the platforms' extensions matches no rule, whatever its bytes", async () => {
  expect(await matched(nesRom(), "x.txt")).toEqual([]);
});
