// The SDK's menu model on a real NES: the CLI links the N8 package, whose rows show on a NES once a physical N8 is
// detected, and the model pins the device seams to "no client", so composing and reading a NES's instance menu shows no
// N8 row and reaches no device over the RPC channel. Moved from the NES half of RetroPlug's
// tools/fixtures/ts-harness-console/tests/menu-model.test.ts when Mesen left RetroPlug. A file of its own: it wraps the
// CLI's RPC send for the whole run.
import { test, expect, bootSession, menuModel, type MenuNode } from "retroplug-cli";
import { stageRom } from "./rig.js";

// What crosses the RPC channel from here on, by method: the device seams (the N8 link, the Launchpad scan) reach their
// hosts through it, so a menu that probed a device would show here whether or not one is attached.
const plugin = (globalThis as Record<symbol, { __rpcSend: (request: unknown) => unknown }>)[Symbol.for("plugin")];
const methods: string[] = [];
const send = plugin.__rpcSend;
plugin.__rpcSend = (request: unknown): unknown => {
  methods.push((request as { method?: string }).method ?? "");
  return send(request);
};

const s = bootSession();
const model = menuModel(s);

const ids = (items: readonly MenuNode[]): string[] =>
  items.flatMap((i) => [i.id, ...(i.children ? ids(i.children) : [])]);

test("a NES's instance menu shows no N8 row with no N8 attached, and composing it probes no device", async () => {
  const menu = await model;
  const id = s.project.systems.addSystem(stageRom(s, "test/roms/bliptoaster.nes", "devices.nes"));
  expect(id != null).toBe(true);
  try {
    const mark = methods.length;
    const rows = ids(menu.instance(id!).items);
    expect(rows.some((row) => row.startsWith("sys-nes-")), "this pack's NES rows are there").toBe(true);
    expect(rows.some((row) => /^n8/.test(row))).toBe(false);
    const g = globalThis as Record<string, unknown>;
    expect(g.__rp_n8LinkClient).toBe(null);
    expect(g.__rp_launchpadClient).toBe(null);
    const probed = methods.slice(mark).filter((m) => /^(n8|launchpad)/i.test(m));
    expect(probed, "the menu reached a device over the channel").toEqual([]);
  } finally {
    s.project.systems.removeSystem(id!);
  }
});
