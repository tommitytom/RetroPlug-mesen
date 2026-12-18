// The mesen role (this pack's app half): the core-config role every Mesen system carries, the defaults its schema
// fills, the value an unknown label falls back to, and the whole percent its expansion volume is held to, read from the
// role itself and through the store a session drives (a NES's roles as the shell fills them, and an edit the store
// parses through the schema). Moved from RetroPlug's test/system-settings/registry.test.ts (its mesen cases) when Mesen
// left RetroPlug.
import { test, expect, bootSession } from "retroplug-cli";
import { stageRom } from "./rig.js";

const { MESEN_ROLE } = await import("pack:mesen/app");

/** What the schema fills for an empty config: every field at its default. */
const DEFAULTS = {
  region: "auto",
  removeSpriteLimit: false,
  enableFm: true,
  apuLatencyMs: 1.4,
  s5bNoise: "n8",
  mmc5PhaseReset: "n8",
  expansionVolume: 100,
  channelExportMode: "mix",
  sdRoot: "",
  fifo: "instant",
  fifoDepth: 0,
  fifoBytesPerSecond: 0,
  n8Link: "auto",
  n8LinkRttUs: 2200,
  driveRealCart: true,
};

test("the mesen role is a system role named after its core, and its schema fills every default", () => {
  expect(MESEN_ROLE.kind).toBe("mesen");
  expect(MESEN_ROLE.category).toBe("system");
  expect(MESEN_ROLE.schema.parse({})).toEqual(DEFAULTS);
});

test("an unknown region falls back to auto, and a field given keeps its value", () => {
  expect(MESEN_ROLE.schema.parse({ region: 99 })).toEqual(DEFAULTS);
  expect(MESEN_ROLE.schema.parse({ removeSpriteLimit: true })).toEqual({ ...DEFAULTS, removeSpriteLimit: true });
});

test("expansion volume is a whole percent from 0 to 200, as its node takes it", () => {
  // The node's param is an int: the planner rounds a document's value and the core takes whole percent, so the schema a
  // store holds rounds too.
  const volume = (v: unknown): number => MESEN_ROLE.schema.parse({ expansionVolume: v }).expansionVolume;
  expect(volume(25.7)).toBe(26);
  expect(volume(25.2)).toBe(25);
  expect(volume(-5)).toBe(0);
  expect(volume(250)).toBe(200);
  expect(volume(Number.NaN)).toBe(100); // the field's default, as a non-number gets
});

test("a FIFO depth beyond the node's range is clamped to its ceiling", () => {
  // The value an edit stores for a hand-edited depth: RetroPlug's store held, until Mesen left it, that a stored
  // 2_000_000 reaches the document as the node's default and that the next edit stores this clamp (the rebuild that
  // follows is the shell's, held there on its fixture console; the node's default is the knob table's construct column).
  const depth = (v: unknown): number => MESEN_ROLE.schema.parse({ fifoDepth: v }).fifoDepth;
  expect(depth(2_000_000)).toBe(1 << 20);
  expect(depth(-1)).toBe(0);
});

test("a NES system carries the mesen role first, at the schema's defaults", () => {
  const s = bootSession();
  const id = s.project.systems.addSystem(stageRom(s, "test/roms/bliptoaster.nes", "defaults.nes"));
  expect(id != null).toBe(true);
  try {
    const roles = s.project.systems.view().find((v) => v.id === id)!.roles;
    expect(roles[0]).toEqual({ kind: "mesen", config: DEFAULTS });
  } finally {
    s.project.systems.removeSystem(id!);
  }
});

test("the store holds an expansion-volume edit to the whole percent the schema gives", () => {
  const s = bootSession();
  const id = s.project.systems.addSystem(stageRom(s, "test/roms/bliptoaster.nes", "volume.nes"));
  expect(id != null).toBe(true);
  try {
    // A param edit: set live, so the system keeps its id.
    const stored = (v: number): unknown => {
      expect(s.project.systems.setRoleConfig(id!, "mesen", { expansionVolume: v }), `edit ${v}`).toBe(true);
      return s.project.systems.view().find((x) => x.id === id)!.roles.find((r) => r.kind === "mesen")!.config
        .expansionVolume;
    };
    expect(stored(25.7)).toBe(26);
    expect(stored(250)).toBe(200);
    expect(stored(-5)).toBe(0);
  } finally {
    s.project.systems.removeSystem(id!);
  }
});
