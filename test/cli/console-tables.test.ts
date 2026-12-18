// The shell's answers for this pack's consoles, held to ./recorded-consoles.json: what a ROM file classifies as (the
// store's own classification: the content first, the extension where the content says nothing), whether the cart the
// store builds from it has a battery, and the streams each export mode names; and three invariants of the descriptors
// (the knob cases probe exactly the fields they carry, every field the mesen role fills reaches one of them, and each
// split arms the export mode its config patch names). The classification and the battery are read through a mock
// project, the store over an in-memory backend that runs no core, so a header no core would boot still classifies: the
// platform from the project file it saves, the battery from whether a battery written to the system is an unsaved
// change. These are the Mesen rows of RetroPlug's test/consoles/recorded.ts (RECORDED_CLASSIFY, RECORDED_BATTERY and
// RECORDED_STREAMS at RetroPlug e337fdcac), each record naming its row there (`rp`), and the first recording was held
// equal to them. Moved from RetroPlug's test/consoles/registry.test.ts, test/paths/rom-format.test.ts and
// test/systems/battery.test.ts when Mesen left RetroPlug; the shell's mechanism (the tiered reader, its refusals) is
// RetroPlug's, held there on its fixture console.
//
// A re-record is one run with the variable set, from the repo's root:
// `RP_MESEN_CONSOLES_UPDATE=1 retroplug-cli --pack <the pack> test test/cli console-tables`; read the diff.
import { test, expect, bootSession, mockProjects, type MockProject } from "retroplug-cli";
import { BATTERY_CASES, CLASSIFY_CASES, FOREIGN_FIELDS, KNOB_TYPES, OWN_FIELDS } from "./console-cases.js";
import { envVar, readRepoJson, writeRepoText } from "./rig.js";

const RECORD = "test/cli/recorded-consoles.json";
const s = bootSession();
const mock = await mockProjects(s);
const consoles = (await import("pack:mesen/consoles")).default.consoles;
const { MESEN_ROLE } = await import("pack:mesen/app");

interface Recorded {
  classify: { case: string; rp: number; platform: string }[];
  battery: { case: string; rp: number; battery: boolean }[];
  streams: { type: string; mode: number; ports: string[] | null; stereo: boolean[] | null }[];
}

/** The platform of each system of `m`, in slot order, as the project file it saves names it. */
function savedPlatforms(m: MockProject, count: number): string[] {
  const path = "/proj/saved.rplg";
  if (!m.project.save(path)) throw new Error("the mock project did not save");
  const saved = JSON.parse(new TextDecoder().decode(m.backend.readFile(path)!));
  const platforms = (saved.systems as { platform: string }[]).map((sys) => sys.platform);
  if (platforms.length !== count) throw new Error(`the project saved ${platforms.length} systems, not ${count}`);
  return platforms;
}

function classify(): Recorded["classify"] {
  const m = mock.create();
  const added: number[] = []; // the case each system was added for, in slot order
  const ids: number[] = [];
  CLASSIFY_CASES.forEach((c, i) => {
    const path = `/roms/c${i}${c.ext ?? ""}`;
    m.backend.seed(path, c.bytes);
    const id = m.project.systems.addSystem(path);
    if (id !== null) {
      added.push(i);
      ids.push(id);
    }
  });
  const platforms = savedPlatforms(m, added.length);
  const platformOf = new Map(added.map((i, slot) => [i, platforms[slot]]));
  for (const id of ids) m.project.systems.removeSystem(id);
  return CLASSIFY_CASES.map((c, i) => ({ case: c.name, rp: c.rp, platform: platformOf.get(i) ?? "unknown" }));
}

function battery(): Recorded["battery"] {
  const m = mock.create();
  const ids = BATTERY_CASES.map((c, i) => {
    const path = `/roms/b${i}${c.ext}`;
    m.backend.seed(path, c.bytes);
    const id = m.project.systems.addSystem(path);
    if (id === null) throw new Error(`${c.name} did not load`);
    // A battery the cart wrote: an unsaved change exactly when the store gave the cart a battery.
    m.backend.setSram(id, Uint8Array.of(1));
    return id;
  });
  const dirty = new Set(m.unsavedChanges().flatMap((item) => (item.kind === "sram" ? [item.id] : [])));
  const platforms = savedPlatforms(m, ids.length);
  BATTERY_CASES.forEach((c, i) => {
    if (platforms[i] !== c.platform) throw new Error(`${c.name} classified as ${platforms[i]}, not ${c.platform}`);
  });
  for (const id of ids) m.project.systems.removeSystem(id);
  return BATTERY_CASES.map((c, i) => ({ case: c.name, rp: c.rp, battery: dirty.has(ids[i]) }));
}

/** Each node type's descriptor. */
function descriptorOf(type: string): any {
  const d = consoles.find((x: { nodeType: string }) => x.nodeType === type);
  if (!d) throw new Error(`no descriptor for ${type}`);
  return d;
}

function streams(): Recorded["streams"] {
  // A console that declares no streams reports the shell's one stereo mix: recorded as null, which is its declaration.
  return KNOB_TYPES.flatMap((type) => {
    const d = descriptorOf(type);
    return [0, 1, 2, 3].map((mode) => ({
      type,
      mode,
      ports: d.streams ? d.streams(mode).map((p: { port: string }) => p.port) : null,
      stereo: d.streams ? d.streams(mode).map((p: { stereo: boolean }) => p.stereo) : null,
    }));
  });
}

let current: Recorded | undefined;
const now = (): Recorded => (current ??= { classify: classify(), battery: battery(), streams: streams() });
const recorded = (): Recorded => readRepoJson(s, RECORD);

/** The record as text: one row a line, so a diff names the rows that moved. */
function text(r: Recorded): string {
  const rows = (list: unknown[]) => list.map((row) => `  ${JSON.stringify(row)}`).join(",\n");
  return `{\n "classify": [\n${rows(r.classify)}\n ],\n "battery": [\n${rows(r.battery)}\n ],\n` +
    ` "streams": [\n${rows(r.streams)}\n ]\n}\n`;
}

/** The rows of `got` that differ from `want`'s, each named by `label`. */
function differs<T>(got: T[], want: T[], label: (row: T) => string): string[] {
  return got.flatMap((row, i) =>
    JSON.stringify(row) === JSON.stringify(want[i])
      ? []
      : [`${label(row)}: ${JSON.stringify(row)}, recorded ${JSON.stringify(want[i])}`],
  );
}

if (envVar("RP_MESEN_CONSOLES_UPDATE") === "1") {
  test("re-record the console tables", () => writeRepoText(s, RECORD, text(now())));
}

test("the record holds exactly the case lists", () => {
  expect(recorded().classify.map((r) => r.case)).toEqual(CLASSIFY_CASES.map((c) => c.name));
  expect(recorded().battery.map((r) => r.case)).toEqual(BATTERY_CASES.map((c) => c.name));
  expect(recorded().streams.map((r) => `${r.type} ${r.mode}`)).toEqual(now().streams.map((r) => `${r.type} ${r.mode}`));
});

test("each ROM file classifies as recorded", () => {
  expect(differs(now().classify, recorded().classify, (r) => r.case)).toEqual([]);
});

test("each cart's battery is as recorded", () => {
  expect(differs(now().battery, recorded().battery, (r) => r.case)).toEqual([]);
});

test("each export mode names the recorded streams", () => {
  expect(differs(now().streams, recorded().streams, (r) => `${r.type} mode ${r.mode}`)).toEqual([]);
});

test("the knob cases probe exactly the fields each descriptor carries, and another console's field is on none", () => {
  const wrong: string[] = [];
  for (const type of KNOB_TYPES) {
    const d = descriptorOf(type);
    const fields = [
      ...Object.keys(d.settingFields ?? {}),
      ...Object.keys(d.constructFields ?? {}),
      ...(d.configParams ?? []),
    ];
    if (JSON.stringify([...fields].sort()) !== JSON.stringify([...OWN_FIELDS[type]].sort())) {
      wrong.push(`${type}: ${fields.join(",")} (the cases probe ${OWN_FIELDS[type].join(",")})`);
    }
    for (const field of FOREIGN_FIELDS[type]) if (fields.includes(field)) wrong.push(`${type} carries ${field}`);
  }
  expect(wrong).toEqual([]);
});

test("every field the mesen role fills reaches a node here, and a construct field falls back to its default", () => {
  // A field in no descriptor is dead: a knob added to the role and forgotten there would never reach a core. And a
  // construct-time field's fallback is what a document names when the stored config holds no value the node takes, so
  // it must be the schema's default, or an old project's sparse config would name another value than a fresh one and
  // its first edit would rebuild the system for nothing.
  const defaults = MESEN_ROLE.schema.parse({}) as Record<string, unknown>;
  const wrong: string[] = [];
  for (const field of Object.keys(defaults)) {
    // Placement, not a knob: it decides whether the shell places a real cart, and no node carries it.
    if (field === "driveRealCart") continue;
    const carriers = KNOB_TYPES.filter((type) => OWN_FIELDS[type].includes(field));
    if (carriers.length === 0) wrong.push(`${field} reaches no node`);
    for (const type of carriers) {
      const construct = descriptorOf(type).constructFields?.[field];
      if (!construct) continue;
      const fallback = JSON.stringify(construct.fallback);
      const fill = JSON.stringify(defaults[field]);
      if (fallback !== fill || !construct.takes(defaults[field])) {
        wrong.push(`${type}.${field}: fallback ${fallback}, default ${fill}`);
      }
    }
  }
  expect(wrong).toEqual([]);
});

test("each split arms the export mode its config patch names", () => {
  // The mode a render builds a node in (the split's configPatch label) and the mode the engine arms for a lone system
  // (its tapMode) must be the same ordinal, or a split renders one layout and arms another.
  const wrong: string[] = [];
  for (const d of consoles) {
    for (const [name, split] of Object.entries((d.splits ?? {}) as Record<string, any>)) {
      if (split.tapMode === undefined && split.configPatch === undefined) continue;
      const modes = d.exportModes;
      const label = modes === undefined ? undefined : split.configPatch?.[modes.field];
      const want = modes !== undefined && typeof label === "string" ? modes.values.indexOf(label) : -1;
      if (want < 0) wrong.push(`${d.id} ${name}: its patch names no export mode`);
      else if (split.tapMode !== want) wrong.push(`${d.id} ${name}: tapMode ${split.tapMode}, the mode is ${want}`);
    }
  }
  expect(wrong).toEqual([]);
  // The NES is this pack's one console with splits, so the loop above was not vacuous.
  const withSplits = consoles.filter((d: { splits?: unknown }) => d.splits !== undefined);
  expect(withSplits.map((d: { id: string }) => d.id)).toEqual(["mesen.nes"]);
});
