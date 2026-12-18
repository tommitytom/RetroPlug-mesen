// This pack's rows of the instance menu, replayed through the SDK's menu model and held to ./recorded-menu.json. For a
// GBA, a NES, a Master System, a Game Gear and a NES whose mesen config was written by hand: every row the pack's ui
// half contributes (the `sys-nes-*` and `sys-sms-*` ids: its role rows and its SD card builder's), the node it sits
// under, and each of its cyclers stepped one full cycle, read the way a user reads it: the label after each step, what
// the step wrote to the system's mesen config, and the node MIDI it staged. A record holds this pack's rows only; the
// shell's rows around them are RetroPlug's to record. They are this pack's rows of the `gba`, `nes`, `sms`, `gg` and
// `hand-nes` records of RetroPlug's test/menu/recorded-matrix.json at RetroPlug e337fdcac, and the first recording was
// held equal to them. Moved from RetroPlug's test/menu/recorded-trees.test.ts (and the NES knob rows of its
// test/menu/leaves.test.ts) when Mesen left RetroPlug.
//
// A re-record is one run with the variable set, from the repo's root:
// `RP_MESEN_MENU_UPDATE=1 retroplug-cli --pack <the pack> test test/cli menu-recorded`; read the diff.
import { test, expect, bootSession, menuModel, type MenuNode } from "retroplug-cli";
import { gbaRomIdle } from "./fixtures.js";
import { envVar, readRepoJson, stage, stageRom, writeRepoText } from "./rig.js";

const RECORD = "test/cli/recorded-menu.json";
const NES = "test/roms/bliptoaster.nes";
const SMS = "test/roms/smsggdj_v0_45.sms";
const GG = "test/roms/smsggdj_v0_45.gg";

const s = bootSession();
const menu = await menuModel(s);
const systems = s.project.systems;

/** The ids this pack's ui half contributes (ts/ui/index.ts): its rows and its SD card builder's. */
const OWN = /^sys-(nes|sms|gg|gba)-/;

interface Placed {
  parent: string;
  id: string;
  kind: string;
  label: string;
  disabled?: true;
}
interface Step {
  label: string;
  stored: Record<string, unknown>;
  staged: { nodeId: string; bytes: number[] }[];
}
interface Cycler {
  default: string;
  steps: Step[];
}
interface Recorded {
  nodes: Placed[];
  cyclers: Record<string, Cycler>;
}
interface Case {
  name: string;
  /** Build the case's one system; its id. */
  build(): number;
}

function add(path: string): number {
  const id = systems.addSystem(path);
  if (id == null) throw new Error(`${path} did not load`);
  return id;
}

const CASES: readonly Case[] = [
  { name: "gba", build: () => add(stage(s, "a.gba", gbaRomIdle())) },
  { name: "nes", build: () => add(stageRom(s, NES, "n.nes")) },
  { name: "sms", build: () => add(stageRom(s, SMS, "s.sms")) },
  { name: "gg", build: () => add(stageRom(s, GG, "g.gg")) },
  {
    // A project whose mesen config was written by hand: adopt keeps a core role's config as stored, which is the case
    // the rows' fallbacks exist for (an unknown label, a value out of range, a number or a string where a flag goes).
    name: "hand-nes",
    build: () => {
      const config = {
        region: "no-such-region",
        removeSpriteLimit: "yes",
        apuLatencyMs: 99,
        expansionVolume: -5,
        driveRealCart: 1,
        enableFm: "off",
      };
      const romPath = stageRom(s, NES, "h.nes");
      const id = systems.adopt({ romPath, core: "mesen", roles: [{ kind: "mesen", config }] });
      if (id == null) throw new Error("the hand-edited NES did not adopt");
      return id;
    },
  },
];

function clear(): void {
  for (const v of systems.view()) systems.removeSystem(v.id);
}

/** Every node of a tree that is this pack's, with the id of the node it sits under ("" at the top), in order. */
function placed(items: readonly MenuNode[], parent: string, out: Placed[] = []): Placed[] {
  for (const i of items) {
    if (OWN.test(i.id)) {
      const gate = i.disabled === true ? { disabled: true as const } : {};
      out.push({ parent, id: i.id, kind: i.kind, label: i.label, ...gate });
    }
    if (i.children) placed(i.children, i.id, out);
  }
  return out;
}

/** Node `id` anywhere in a tree. */
function find(items: readonly MenuNode[], id: string): MenuNode | undefined {
  for (const i of items) {
    if (i.id === id) return i;
    const below = i.children ? find(i.children, id) : undefined;
    if (below) return below;
  }
  return undefined;
}

/** System `id`'s mesen config, as the store holds it. */
function configOf(id: number): Record<string, unknown> {
  return systems.view().find((v) => v.id === id)?.roles.find((r) => r.kind === "mesen")?.config ?? {};
}

/** The keys at which `after` differs from `before`, with the value each holds after ("<absent>" for one removed). */
function diff(before: Record<string, unknown>, after: Record<string, unknown>): Record<string, unknown> {
  const out: Record<string, unknown> = {};
  for (const key of new Set([...Object.keys(before), ...Object.keys(after)])) {
    if (JSON.stringify(before[key]) === JSON.stringify(after[key])) continue;
    out[key] = after[key] === undefined ? "<absent>" : after[key];
  }
  return out;
}

/** A staged node's id by its system's position rather than the id a run allocated: "sys-<id>" is "sys0". */
function nodeKey(nodeId: string): string {
  const m = /^(sys|cart)-(\d+)$/.exec(nodeId);
  if (!m) return nodeId;
  const at = systems.view().findIndex((v) => v.id === Number(m[2]));
  return at < 0 ? nodeId : `${m[1]}${at}`;
}

/** One case: its rows, then each cycler stepped one full cycle in document order (a row a step gates away ends its own
 *  cycle there, since there is no next label to read). */
async function recordCase(c: Case): Promise<Recorded> {
  clear();
  let id = c.build();
  try {
    const nodes = placed(menu.instance(id).items, "");
    const cyclers: Record<string, Cycler> = {};
    for (const node of nodes) {
      if (node.kind !== "cycler") continue;
      const start = find(menu.instance(id).items, node.id)?.label;
      if (start === undefined) continue;
      const steps: Step[] = [];
      for (let n = 0; n < 60; n++) {
        const before = configOf(id);
        const run = await menu.cycle(id, node.id, 1);
        if (run.system === null) throw new Error(`${c.name}: ${node.id} took its system away`);
        id = run.system; // a construct-time field's edit rebuilds the system under a new id
        const stored = diff(before, configOf(id));
        const staged = run.staged.map((m) => ({ nodeId: nodeKey(m.nodeId), bytes: [...m.bytes] }));
        const next = find(menu.instance(id).items, node.id);
        if (!next) {
          steps.push({ label: "<row gone>", stored, staged });
          break;
        }
        steps.push({ label: next.label, stored, staged });
        if (next.label === start) break;
      }
      cyclers[node.id] = { default: start, steps };
    }
    return { nodes, cyclers };
  } finally {
    clear();
  }
}

let current: Promise<Record<string, Recorded>> | undefined;
function now(): Promise<Record<string, Recorded>> {
  current ??= (async () => {
    const out: Record<string, Recorded> = {};
    for (const c of CASES) out[c.name] = await recordCase(c);
    return out;
  })();
  return current;
}

const recorded = (): Record<string, Recorded> => readRepoJson(s, RECORD);

if (envVar("RP_MESEN_MENU_UPDATE") === "1") {
  test("re-record the menu cases", async () => writeRepoText(s, RECORD, JSON.stringify(await now(), null, 1) + "\n"));
}

test("the records are exactly the cases", () => {
  expect(Object.keys(recorded()).sort()).toEqual(CASES.map((c) => c.name).sort());
});

test("a GBA shows no row of this pack", async () => {
  expect((await now()).gba).toEqual({ nodes: [], cyclers: {} });
});

for (const c of CASES) {
  test(`${c.name}: this pack's rows sit where they were recorded, with the recorded labels`, async () => {
    expect((await now())[c.name].nodes, `${c.name} nodes`).toEqual(recorded()[c.name].nodes);
  });

  test(`${c.name}: each of this pack's cyclers steps as recorded`, async () => {
    expect((await now())[c.name].cyclers, `${c.name} cyclers`).toEqual(recorded()[c.name].cyclers);
  });
}
