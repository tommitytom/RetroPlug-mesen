// FOUNDATION F1/F2: the Mesen (NES) backend joins the live snapshot plane like SameBoy. Against a
// REAL Mesen core: readState must republish as the core runs (not freeze at the boot seed), a ROM
// that passes the NES magic gate but fails Mesen's LoadRom must fail the construct (no zombie tile),
// and a battery cart's SRAM must read back through the registry (F2). bliptoaster.nes is committed
// in-repo; the battery NES fixture is authored inline (no real-core battery ROM ships).
// Moved from RetroPlug's test-native/app-mesen-persistence.test.ts (part 3b).
import { test, expect, skip, bootSession } from "retroplug-cli";
import { nesRom, nesRomBattery } from "./fixtures.js";

const NES = "test/roms/bliptoaster.nes";
const bytesEqual = (a: Uint8Array, b: Uint8Array): boolean =>
  a.length === b.length && a.every((v, i) => v === b[i]);

test("F1: a live NES core republishes its savestate - readState isn't frozen at the boot seed", () => {
  const s = bootSession();
  const be = s.backend;
  if (!be.fileExists(NES)) skip("no NES rom");
  const project = s.project;
  const audio = s.audio;

  const id = (project.systems.loadRom(NES) as { system: number }).system;
  expect(project.systems.view()[0].platform).toBe("nes");

  // Boot seed: the registry captured this at construct (before any block ran).
  const boot = be.readState(id);
  expect(boot != null && boot.length > 0).toBeTruthy();

  // Advance the core well past the ~0.5s snapshot interval so the registry republishes the LIVE state.
  audio.renderAudio(1500);
  const live = be.readState(id);
  expect(live != null && live.length > 0).toBeTruthy();

  // Before F1 (no enableStateSnapshot + the registry's == guard) these were byte-identical - the core
  // ran but the published state stayed the power-on seed, silently breaking Save State / Duplicate.
  expect(bytesEqual(boot!, live!)).toBeFalsy();
  project.systems.removeSystem(id);
});

test("F1: Duplicate clones a live NES core off its published (advanced) state, not the boot seed", () => {
  const s = bootSession();
  const be = s.backend;
  if (!be.fileExists(NES)) skip("no NES rom");
  const project = s.project;
  const audio = s.audio;

  const id = (project.systems.loadRom(NES) as { system: number }).system;
  audio.renderAudio(1500); // advance the core so the registry has republished a LIVE savestate

  // duplicateSystem reads backend.readState(id) (the live snapshot) and builds a seeded clone. Before
  // the registry's variable-size fix this read returned the frozen boot seed, so the clone was a cold
  // reboot; now it carries the advanced state forward.
  const dupId = project.systems.duplicateSystem(id);
  expect(dupId != null && dupId !== id).toBeTruthy();
  expect(project.systems.view().length).toBe(2);

  // The clone constructed from a valid live savestate -> it has its own published snapshot and renders.
  expect(be.readState(dupId as number)!.length > 0).toBeTruthy();
  audio.renderAudio(300);
  expect(be.getFrame(dupId as number)?.published).toBeTruthy();
  project.systems.removeSystem(dupId as number);
  project.systems.removeSystem(id);
});

test("F1: a ROM that passes the NES magic gate but fails Mesen LoadRom fails the construct", () => {
  const s = bootSession();
  const be = s.backend;
  const bad = be.configDir() + "/roms/bad.nes";
  be.writeFile(bad, nesRom()); // iNES magic, but 0 PRG banks -> Mesen rejects it at LoadRom

  const id = s.project.systems.addSystem(bad);
  expect(id).toBe(null); // the activation guard rejects the build instead of adopting a dead system
  expect(s.project.systems.systems().length).toBe(0);
});

test("F2: a battery NES cart's SRAM reads back through the registry; reset carries it forward", () => {
  const s = bootSession();
  const be = s.backend;
  const rom = be.configDir() + "/roms/batt.nes";
  be.writeFile(rom, nesRomBattery());

  const store = s.project.systems;
  const a = store.addSystem(rom);
  expect(typeof a).toBe("number");
  expect(store.view()[0].platform).toBe("nes");

  // Before F2, readSram was ALWAYS null for Mesen: the registry only sliced SRAM out of the savestate,
  // and Mesen's streamed format exposes no SRAM region there. Now it's sourced from the live core.
  const sram = be.readSram(a as number);
  expect(sram != null && sram!.length > 0).toBeTruthy();

  // saveSram writes the live battery to disk (real bytes reached the .sav).
  const sramPath = be.configDir() + "/batt.sav";
  expect(store.saveSram(a as number, sramPath)).toBeTruthy();
  const onDisk = be.readFile(sramPath);
  expect(onDisk != null && onDisk!.length > 0).toBeTruthy();

  // New SRAM zeros the battery; Reset then carries the live (blanked) battery forward - a cold boot
  // (dropping the live battery) would re-read the cart's power-up fill and fail the all-zero check.
  const blanked = store.newSram(a as number)!;
  expect(be.readSram(blanked)!.every((b) => b === 0)).toBeTruthy();
  const rst = store.reset(blanked)!;
  expect(be.readSram(rst)!.every((b) => b === 0)).toBeTruthy();
  store.removeSystem(rst);
});
