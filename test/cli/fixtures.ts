// Minimal ROM byte buffers for the CLI tests. The two NES functions are copied from RetroPlug's test/systems/
// fixtures.ts (part 3b); the GBA image is this repo's own, since no ROM in test/roms is a GBA one. Not a *.test.ts, so
// `retroplug-cli test` strips it beside the tests and runs none of it.

/** A buffer that classifies as an NES ROM (iNES magic at 0). */
export function nesRom(): Uint8Array {
  const b = new Uint8Array(0x4000);
  b.set([0x4e, 0x45, 0x53, 0x1a], 0);
  return b;
}

/** A minimal but VALID iNES ROM (mapper 1 / MMC1, battery flag) that a real Mesen core boots and for
 *  which it allocates battery-backed save RAM, so saveSramBytes() / readSram() are non-empty. 16-byte
 *  header + one 16 KB PRG bank (CHR-RAM); PRG holds a JMP-to-self at the reset vector so the booted CPU
 *  idles instead of running off into garbage. */
export function nesRomBattery(): Uint8Array {
  const PRG = 0x4000; // one 16 KB bank
  const b = new Uint8Array(0x10 + PRG);
  b.set([0x4e, 0x45, 0x53, 0x1a], 0); // "NES\x1A"
  b[4] = 0x01; // 1 x 16 KB PRG
  b[5] = 0x00; // 0 x 8 KB CHR -> CHR-RAM
  b[6] = 0x12; // flags6: mapper low nibble = 1 (MMC1) | bit1 battery
  b[7] = 0x00; // flags7: mapper high nibble = 0, iNES v1
  // A single 16 KB bank maps to $C000-$FFFF. Put `JMP $C000` at $C000 and point the reset vector at it.
  b[0x10 + 0x0000] = 0x4c; // JMP abs
  b[0x10 + 0x0001] = 0x00;
  b[0x10 + 0x0002] = 0xc0; // -> $C000 (infinite loop)
  b[0x10 + 0x3ffc] = 0x00; // reset vector low  ($FFFC)
  b[0x10 + 0x3ffd] = 0xc0; // reset vector high ($FFFD) -> $C000
  return b;
}

// The GBA logo the GBA descriptor's detector reads at 0x04 (ts/consoles.ts).
const GBA_LOGO = [
  0x24, 0xff, 0xae, 0x51, 0x69, 0x9a, 0xa2, 0x21, 0x3d, 0x84, 0x82, 0x0a, 0x84, 0xe4, 0x09, 0xad,
  0x11, 0x24, 0x8b, 0x98, 0xc0, 0x81, 0x7f, 0x21, 0xa3, 0x52, 0xbe, 0x19, 0x93, 0x09, 0xce, 0x20,
];

/** A minimal GBA image a Mesen core builds and idles on: an ARM branch-to-self as the entry point's first word (the
 *  cartridge's 0x08000000) and the logo at 0x04, which is all the detector reads, in 0x200 bytes (Mesen's LoadRom wants
 *  0xC0 at least). For a case that needs a GBA system to exist, not to play. */
export function gbaRomIdle(): Uint8Array {
  const b = new Uint8Array(0x200);
  b.set([0xfe, 0xff, 0xff, 0xea], 0); // b . (ARM, little-endian)
  b.set(GBA_LOGO, 0x04);
  return b;
}
