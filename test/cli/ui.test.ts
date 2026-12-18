// Two spellings of one fact, pinned (RetroPlug's docs/modular-graph-phase-f4b-design.md section 4.3). "Drive Real Cart"
// is a declarative row over the mesen role's `driveRealCart`, and the NES console descriptor names the same field as
// its real-cart opt-out (`realCartOptOut`), which buildGraph reads to decide which system's traffic reaches a physical
// cart. A rename on either side would leave the row editing a key nothing places by, and nothing else would notice.
// Also the descriptor half of the NES's per-channel split: only the NES declares `splits.pins`.
// Moved from this pack's ts/test/ui.test.ts onto the CLI, which serves the pack's halves (part 3b).
import { test, expect } from "retroplug-cli";

test("the Drive Real Cart row edits the field the NES descriptor names as its real-cart opt-out", async () => {
  const { MESEN_ROWS } = await import("pack:mesen/ui");
  const { MESEN_ROLE } = await import("pack:mesen/app");
  const consoles = (await import("pack:mesen/consoles")).default;
  const nes = consoles.consoles?.find((descriptor) => descriptor.platforms.some((p) => p.id === "nes"));
  expect(nes !== undefined).toBe(true);
  const optOut = nes!.platforms.find((p) => p.id === "nes")!.realCartOptOut;
  const row = MESEN_ROWS.find((r) => r.id === "sys-nes-drive-cart");
  expect(row !== undefined).toBe(true);
  expect(row!.key).toBe(optOut);
  // The row is a toggle over the role's own field, and its default is the schema's (ON: every project drove a cart
  // before the setting existed).
  expect("toggle" in row!).toBe(true);
  expect(MESEN_ROLE.schema.parse({})[row!.key]).toBe(true);
});

test("the NES rows are gated on the platform, and every row edits a key of the mesen schema", async () => {
  const { MESEN_ROWS } = await import("pack:mesen/ui");
  const { MESEN_ROLE } = await import("pack:mesen/app");
  const schema = MESEN_ROLE.schema.parse({});
  for (const row of MESEN_ROWS) {
    expect(Object.prototype.hasOwnProperty.call(schema, row.key)).toBe(true);
    expect(row.role).toBe("mesen");
  }
  const nesRows = MESEN_ROWS.filter((row) => row.platforms?.includes("nes")).map((row) => row.id);
  expect(nesRows).toEqual([
    "sys-nes-region",
    "sys-nes-spritelimit",
    "sys-nes-apu-latency",
    "sys-nes-exp-volume",
    "sys-nes-video",
    "sys-nes-triangle",
    "sys-nes-drive-cart",
  ]);
  expect(MESEN_ROWS.find((row) => row.id === "sys-sms-fm")!.platforms).toEqual(["sms", "gg"]);
});

test("only the NES descriptor declares splits.pins; the SMS, GG and GBA descriptors do not", async () => {
  const consoles = (await import("pack:mesen/consoles")).default;
  const descriptorOf = (platform: string) =>
    consoles.consoles?.find((descriptor) => descriptor.platforms.some((p) => p.id === platform));
  const nes = descriptorOf("nes");
  expect(nes !== undefined).toBe(true);
  expect(nes!.splits?.pins !== undefined).toBe(true);
  for (const platform of ["sms", "gg", "gba"]) {
    const descriptor = descriptorOf(platform);
    expect(descriptor !== undefined, `${platform} has a descriptor`).toBe(true);
    expect(descriptor!.splits?.pins === undefined, `${platform} declares no splits.pins`).toBe(true);
  }
});

test("the SD card rows pick a folder for the NES's emulated card, and put the scratch card back", async () => {
  const { SD_CARD_MENU, sdRootOf } = await import("pack:mesen/ui");
  const calls: { id: number; kind: string; patch: unknown }[] = [];
  let browsed: { directory?: boolean; startDir?: string } | null = null;
  const host = {
    dialogs: { browse: async (opts: { directory?: boolean; startDir?: string }) => ((browsed = opts), "/cards/new") },
    systems: { setRoleConfig: (id: number, kind: string, patch: unknown) => void calls.push({ id, kind, patch }) },
  } as never;
  const sys = (sdRoot: string) =>
    ({ id: 7, platform: "nes", roles: [{ kind: "mesen", config: { sdRoot } }] }) as never;
  expect(sdRootOf(sys("/cards/a"))).toBe("/cards/a");

  const scratch = SD_CARD_MENU.build(host, sys(""), {} as never);
  expect(scratch.map((i: { id: string }) => i.id)).toEqual(["sys-nes-sdroot"]);
  expect(scratch[0].label).toBe("SD Card: Scratch");
  scratch[0].onSelect!();
  await Promise.resolve();
  await Promise.resolve();
  expect(browsed!.directory).toBe(true);
  expect(calls).toEqual([{ id: 7, kind: "mesen", patch: { sdRoot: "/cards/new" } }]);

  const picked = SD_CARD_MENU.build(host, sys("/cards/a"), {} as never);
  expect(picked.map((i: { id: string }) => i.id)).toEqual(["sys-nes-sdroot", "sys-nes-sdroot-clear"]);
  expect(picked[0].label).toBe("SD Card: /cards/a");
  picked[1].onSelect!();
  expect(calls[1]).toEqual({ id: 7, kind: "mesen", patch: { sdRoot: "" } });

  const gba = { id: 8, platform: "gba", roles: [{ kind: "mesen", config: {} }] } as never;
  expect(SD_CARD_MENU.build(host, gba, {} as never)).toEqual([]);
  // An NES system with no mesen role (a hand-edited project) has nothing for the rows to edit.
  const bare = { id: 9, platform: "nes", roles: [] } as never;
  expect(SD_CARD_MENU.build(host, bare, {} as never)).toEqual([]);
});

test("the Video and Triangle rows offer Auto first, and the role defaults both to auto", async () => {
  const { MESEN_ROWS } = await import("pack:mesen/ui");
  const { MESEN_ROLE } = await import("pack:mesen/app");
  for (const id of ["sys-nes-video", "sys-nes-triangle"]) {
    const row = MESEN_ROWS.find((r) => r.id === id);
    expect(row !== undefined, `${id} is a row`).toBe(true);
    expect("choices" in row! && row!.choices?.[0].value).toBe("auto");
    expect(MESEN_ROLE.schema.parse({})[row!.key]).toBe("auto");
  }
});

test("the NES's speed knobs are video and triangle, each a setting field taking auto and both its values", async () => {
  const consoles = (await import("pack:mesen/consoles")).default;
  const nes = consoles.consoles.find((d) => d.platforms.some((p) => p.id === "nes"));
  expect(nes !== undefined).toBe(true);
  expect(JSON.stringify(nes!.speedKnobs)).toBe(
    JSON.stringify({ video: { exact: "exact", perf: "fast" }, triangle: { exact: "exact", perf: "hold" } }),
  );
  // The host stores `auto` and resolves it to one of the two before the node sees it: the node's setting field must
  // take all three, or a resolved value (or a stored auto) would be refused.
  for (const [field, knob] of Object.entries(nes!.speedKnobs ?? {})) {
    const takes = nes!.settingFields?.[field];
    expect(takes !== undefined, `${field} is a setting field`).toBe(true);
    for (const value of ["auto", knob.exact, knob.perf]) expect(takes!(value), `${field} takes ${value}`).toBe(true);
  }
});
