// The inputs of console-tables.test.ts and console-knobs.test.ts: the ROM files the classification and battery tables
// are read over, and the node types, fields and values the knob table probes, as RetroPlug's test/consoles/cases.ts
// held them for this pack's consoles before Mesen left RetroPlug. Each ROM case names its row in RetroPlug's tables
// (`rp`: its index in CLASSIFY_CASES or BATTERY_CASES there, at RetroPlug e337fdcac), which is how the first recording
// was held equal to RetroPlug's. The Game Boy's own cases stayed there; the two polyglots carrying its logo are here
// because which console wins them is this pack's detectors' rank, and so are the Game Boy images behind an extension
// one of this pack's consoles claims, because content beating that extension is held here. Nothing here knows the SDK: it is bytes, extensions
// and values. Not a *.test.ts, so the harness strips it beside the tests and runs none of it.
import { nesRom, nesRomBattery } from "./fixtures.js";

export interface ClassifyCase {
  readonly name: string;
  /** The case's index in RetroPlug's CLASSIFY_CASES. */
  readonly rp: number;
  readonly bytes: Uint8Array;
  /** Lowercase, dot included; absent leaves the store no extension to fall back on. */
  readonly ext?: string;
}

export interface BatteryCase {
  readonly name: string;
  /** The case's index in RetroPlug's BATTERY_CASES. */
  readonly rp: number;
  readonly bytes: Uint8Array;
  readonly ext: string;
  /** The platform the file classifies as, whose battery rule the store reads it with. */
  readonly platform: string;
}

// iNES magic "NES\x1A" at offset 0, the GBA logo (its first 32 bytes) at 0x04, the Game Boy logo (48 bytes) at 0x104,
// and "TMR SEGA" at a Sega bank's end.
const NES_MAGIC = [0x4e, 0x45, 0x53, 0x1a];
const GBA_LOGO = [
  0x24, 0xff, 0xae, 0x51, 0x69, 0x9a, 0xa2, 0x21, 0x3d, 0x84, 0x82, 0x0a, 0x84, 0xe4, 0x09, 0xad,
  0x11, 0x24, 0x8b, 0x98, 0xc0, 0x81, 0x7f, 0x21, 0xa3, 0x52, 0xbe, 0x19, 0x93, 0x09, 0xce, 0x20,
];
const GB_LOGO = [
  0xce, 0xed, 0x66, 0x66, 0xcc, 0x0d, 0x00, 0x0b, 0x03, 0x73, 0x00, 0x83, 0x00, 0x0c, 0x00, 0x0d,
  0x00, 0x08, 0x11, 0x1f, 0x88, 0x89, 0x00, 0x0e, 0xdc, 0xcc, 0x6e, 0xe6, 0xdd, 0xdd, 0xd9, 0x99,
  0xbb, 0xbb, 0x67, 0x63, 0x6e, 0x0e, 0xec, 0xcc, 0xdd, 0xdc, 0x99, 0x9f, 0xbb, 0xb9, 0x33, 0x3e,
];
const SEGA_MAGIC = [0x54, 0x4d, 0x52, 0x20, 0x53, 0x45, 0x47, 0x41];

function buf(len: number, at: number, bytes: number[]): Uint8Array {
  const b = new Uint8Array(len);
  b.set(bytes, at);
  return b;
}

// A Sega image with its 16-byte header at `at`: the magic, then `region` as the high nibble of the header's last byte.
// 3/4 are Master System (Japan/Export), 5/6/7 Game Gear, 0 an unfilled homebrew field.
function segaRom(at: number, region: number, len = 0x20000): Uint8Array {
  const b = buf(len, at, SEGA_MAGIC);
  b[at + 0xf] = (region << 4) | 0x0c;
  return b;
}

// An iNES header carrying a flags6 byte (the battery bit is 0x02). RetroPlug's battery cases read a bare header; the
// store reaches the rule only for a file that classifies, so these carry the magic, which the rule does not read.
function inesHeader(flags6: number): Uint8Array {
  const b = buf(0x10, 0, NES_MAGIC);
  b[6] = flags6;
  return b;
}

// The shapes three carts' fixtures gave RetroPlug's tables, with none of a cart's markers: a Master System image 0x8200
// bytes long, an NES 2.0 header for mapper 5 (MMC5) with a battery in a 0x200-byte image, and a 32 KB NROM image with
// no battery.
function sms8200Rom(): Uint8Array {
  const b = buf(0x8200, 0x7ff0, SEGA_MAGIC);
  b[0x7ff0 + 0xf] = 4 << 4;
  return b;
}
function nes2Mmc5Rom(): Uint8Array {
  return buf(0x200, 0, [...NES_MAGIC, 0x20, 0x04, 0x53, 0x08, 0x00, 0x00, 0xa0]);
}
function nromRom(): Uint8Array {
  return buf(0x10 + 0x8000 + 0x2000, 0, [...NES_MAGIC, 0x02, 0x01, 0x01]);
}
function gbaRom(): Uint8Array {
  return buf(0x8000, 0x04, GBA_LOGO);
}
function garbage(): Uint8Array {
  return new Uint8Array(0x8000);
}

// The Game Boy images RetroPlug's fixtures held (its gbRom, gbRomBattery and lsdjRom): the logo at 0x104, then the
// cartridge type (0x147) and RAM size (0x149) of a battery cart, then the title "LSDJ" at 0x134.
function gbRom(): Uint8Array {
  return buf(0x8000, 0x104, GB_LOGO);
}
function gbRomBattery(): Uint8Array {
  const b = gbRom();
  b[0x147] = 0x03;
  b[0x149] = 0x02;
  return b;
}
function lsdjRom(): Uint8Array {
  const b = gbRomBattery();
  b.set([0x4c, 0x53, 0x44, 0x4a], 0x134);
  return b;
}

const nesOverGb = buf(0x8000, 0x104, GB_LOGO);
nesOverGb.set(NES_MAGIC, 0);
const gbaOverGb = buf(0x8000, 0x104, GB_LOGO);
gbaOverGb.set(GBA_LOGO, 0x04);

// RetroPlug's fixtures this pack's consoles answer, each with its index in RetroPlug's fixture list: its CLASSIFY_CASES
// held the ten fixtures bare, then each behind the five extensions in turn, so fixture f behind extension e is row
// 10 + 5f + e.
const FIXTURES: readonly [string, number, Uint8Array][] = [
  ["gbaRom", 3, gbaRom()],
  ["nesRom", 4, nesRom()],
  ["nesRomBattery", 5, nesRomBattery()],
  ["sms8200Rom", 6, sms8200Rom()],
  ["nes2Mmc5Rom", 7, nes2Mmc5Rom()],
  ["nromRom", 8, nromRom()],
  ["garbage", 9, garbage()],
];
const EXTENSIONS = [".gb", ".nes", ".sms", ".gg", ".bin"];

export const CLASSIFY_CASES: readonly ClassifyCase[] = [
  ...FIXTURES.map(([name, rp, bytes]) => ({ name, rp, bytes })),
  ...FIXTURES.flatMap(([name, f, bytes]) =>
    EXTENSIONS.map((ext, e) => ({ name: `${name}${ext}`, rp: 10 + 5 * f + e, bytes, ext })),
  ),
  // Game Boy content behind an extension one of this pack's consoles claims: the content wins, as `gb`. (RetroPlug no
  // longer has a console claiming .nes, .sms or .gg, so this property is held here.)
  ...(
    [
      ["gbRom", 0, gbRom()],
      ["gbRomBattery", 1, gbRomBattery()],
      ["lsdjRom", 2, lsdjRom()],
    ] as const
  ).flatMap(([name, f, bytes]) =>
    [".nes", ".sms", ".gg"].map((ext, e) => ({ name: `${name}${ext}`, rp: 10 + 5 * f + 1 + e, bytes, ext })),
  ),
  // The synthetic headers the detectors are pinned on, and buffers no detector claims.
  { name: "nes magic, 64 bytes", rp: 60, bytes: buf(64, 0, NES_MAGIC) },
  { name: "nes magic, exactly 4 bytes", rp: 61, bytes: new Uint8Array(NES_MAGIC) },
  { name: "gba logo at 0x04", rp: 62, bytes: buf(0x2000, 0x04, GBA_LOGO) },
  { name: "gba logo, exactly to the guard", rp: 63, bytes: buf(0x04 + 32, 0x04, GBA_LOGO) },
  { name: "all zero", rp: 66, bytes: new Uint8Array(0x8000) },
  { name: "six bytes", rp: 67, bytes: new Uint8Array([1, 2, 3, 4, 5, 6]) },
  { name: "empty", rp: 68, bytes: new Uint8Array(0) },
  { name: "three bytes of the nes magic", rp: 69, bytes: new Uint8Array([0x4e, 0x45, 0x53]) },
  // The polyglots: two signatures in one file, so the detectors' order is what answers.
  { name: "polyglot: nes over gb", rp: 71, bytes: nesOverGb },
  { name: "polyglot: gba over gb", rp: 72, bytes: gbaOverGb },
  // Sega 8-bit: each bank-end offset, the copier-header shift, and every region nibble.
  { name: "sega at 0x7ff0", rp: 73, bytes: segaRom(0x7ff0, 4) },
  { name: "sega at 0x3ff0", rp: 74, bytes: segaRom(0x3ff0, 4) },
  { name: "sega at 0x1ff0", rp: 75, bytes: segaRom(0x1ff0, 4) },
  { name: "sega at 0x7ff0 + copier", rp: 76, bytes: segaRom(0x7ff0 + 0x200, 4) },
  { name: "sega at 0x1ff0 + copier, gg", rp: 77, bytes: segaRom(0x1ff0 + 0x200, 6) },
  { name: "sega region 3", rp: 78, bytes: segaRom(0x7ff0, 3) },
  { name: "sega region 4", rp: 79, bytes: segaRom(0x7ff0, 4) },
  { name: "sega region 5", rp: 80, bytes: segaRom(0x7ff0, 5) },
  { name: "sega region 6", rp: 81, bytes: segaRom(0x7ff0, 6) },
  { name: "sega region 7", rp: 82, bytes: segaRom(0x7ff0, 7) },
  { name: "sega unfilled region", rp: 83, bytes: segaRom(0x7ff0, 0) },
  { name: "sega unfilled region, .gg", rp: 84, bytes: segaRom(0x7ff0, 0), ext: ".gg" },
  { name: "sega unfilled region, .sms", rp: 85, bytes: segaRom(0x7ff0, 0), ext: ".sms" },
  { name: "sega unfilled region, .bin", rp: 86, bytes: segaRom(0x7ff0, 0), ext: ".bin" },
  { name: "headerless, .sms", rp: 87, bytes: new Uint8Array(0x8000), ext: ".sms" },
  { name: "headerless, .gg", rp: 88, bytes: new Uint8Array(0x8000), ext: ".gg" },
  { name: "sega truncated to the cheap tier", rp: 90, bytes: segaRom(0x7ff0, 4).subarray(0, 0x134) },
  { name: "sega one byte short of its header", rp: 91, bytes: segaRom(0x7ff0, 4).subarray(0, 0x7ff0 + 7) },
  // Precedence: real content always beats the extension.
  { name: "nes, .sms", rp: 92, bytes: buf(0x8000, 0, NES_MAGIC), ext: ".sms" },
  { name: "gb, .gg", rp: 93, bytes: buf(0x8000, 0x104, GB_LOGO), ext: ".gg" },
  { name: "gba, .sms", rp: 94, bytes: buf(0x8000, 0x04, GBA_LOGO), ext: ".sms" },
  { name: "sega region 6, .sms", rp: 95, bytes: segaRom(0x7ff0, 6), ext: ".sms" },
  { name: "sega region 4, .gg", rp: 96, bytes: segaRom(0x7ff0, 4), ext: ".gg" },
];

/** The battery cases this pack's consoles answer: each console's own reading of its header. */
export const BATTERY_CASES: readonly BatteryCase[] = [
  { name: "nesRom (flags6 0)", rp: 0, bytes: nesRom(), ext: ".nes", platform: "nes" },
  { name: "nesRomBattery (flags6 0x12)", rp: 1, bytes: nesRomBattery(), ext: ".nes", platform: "nes" },
  { name: "iNES flags6 0x02", rp: 2, bytes: inesHeader(0x02), ext: ".nes", platform: "nes" },
  { name: "iNES flags6 0x01", rp: 3, bytes: inesHeader(0x01), ext: ".nes", platform: "nes" },
  { name: "iNES header, four bytes", rp: 4, bytes: new Uint8Array(NES_MAGIC), ext: ".nes", platform: "nes" },
  { name: "gbaRom", rp: 26, bytes: gbaRom(), ext: ".gba", platform: "gba" },
  { name: "sms zeroed header", rp: 27, bytes: new Uint8Array(0x8000), ext: ".sms", platform: "sms" },
  { name: "gg zeroed header", rp: 28, bytes: new Uint8Array(0x8000), ext: ".gg", platform: "gg" },
  // Not empty: the store refuses an empty ROM, and a 16-byte file is still one whose header cannot be read.
  { name: "sms with no header read", rp: 29, bytes: new Uint8Array(16), ext: ".sms", platform: "sms" },
  { name: "sms8200Rom", rp: 30, bytes: sms8200Rom(), ext: ".sms", platform: "sms" },
];

/** This pack's node types, as RetroPlug's tables keyed them. */
export const KNOB_TYPES = ["rp.mesen.nes", "rp.mesen.gba", "rp.mesen.sms"] as const;

/** The fields each node type owns (its descriptor's setting, construct-time and param fields), each probed with every
 *  value of KNOB_VALUES. */
export const OWN_FIELDS: Readonly<Record<string, readonly string[]>> = {
  "rp.mesen.nes": [
    "region",
    "removeSpriteLimit",
    "apuLatencyMs",
    "s5bNoise",
    "mmc5PhaseReset",
    "video",
    "triangle",
    "expansionVolume",
    "sdRoot",
    "fifo",
    "fifoDepth",
    "fifoBytesPerSecond",
    "n8Link",
    "n8LinkRttUs",
    "channelExportMode",
  ],
  "rp.mesen.gba": [],
  "rp.mesen.sms": ["enableFm"],
};

/** Fields a node type does NOT own, probed with the same values: another node's label field, another node's whole
 *  number, and a name no node has. A node carries none of them, whatever the value. */
export const FOREIGN_FIELDS: Readonly<Record<string, readonly string[]>> = {
  "rp.mesen.nes": ["enableFm", "fastBoot", "nope"],
  "rp.mesen.gba": ["enableFm", "fifoDepth", "nope"],
  "rp.mesen.sms": ["region", "fifoDepth", "nope"],
};

/** The values each field is probed with: absent, null, each accepted label and number, and values a node refuses. */
export const KNOB_VALUES: readonly unknown[] = [
  undefined,
  null,
  0,
  1,
  2,
  3,
  0.25,
  -1,
  1.5,
  6,
  100,
  2200,
  1 << 20,
  100_000_000,
  true,
  false,
  "",
  "mix",
  "individualMono",
  "instant",
  "auto",
  "pal",
  "n8",
  "removeDcOffset",
  "gbl",
  "/sd",
];
