// What the shell does with a Mesen system that is this pack's own fact. A Sega 8-bit cart's machine is its header's
// region nibble whatever its extension says, and a Game Gear's `gameGear` is a setting the shell writes from the
// platform, so a stored one is never reported as a dropped knob; the machine's proof is its picture's size, as
// app-cores' Game Gear case reads it. And an `sdRoot` a hand edit left null loads at the node's own empty root, with
// the load saying so, rather than failing. Moved from RetroPlug's test/systems/store-graph.test.ts (its Game Gear and
// sdRoot cases) when Mesen left RetroPlug.
import { test, expect, bootSession, type Session } from "retroplug-cli";
import { stageRom, warned } from "./rig.js";

const GG = "test/roms/smsggdj_v0_45.gg"; // its header's region nibble is 6: a Game Gear
const SMS = "test/roms/smsggdj_v0_45.sms"; // 4: a Master System
const NES = "test/roms/bliptoaster.nes";

/** The picture system `id` publishes after a second of rendering: its size, and whether it published at all. */
function picture(s: Session, id: number): string {
  s.audio.renderAudio(1000);
  const frame = s.backend.getFrame(id);
  return `${frame?.width}x${frame?.height} ${frame?.published ? "published" : "not published"}`;
}

test("a Game Gear header named .sms boots a Game Gear, and a Master System header named .gg a Master System", () => {
  const s = bootSession();
  const cases: [string, string, string, string][] = [
    [GG, "nibble-gg.sms", "gg", "160x144 published"],
    [SMS, "nibble-sms.gg", "sms", "256x192 published"],
  ];
  for (const [rom, name, platform, seen] of cases) {
    const id = s.project.systems.addSystem(stageRom(s, rom, name));
    expect(id != null, name).toBe(true);
    try {
      expect(s.project.systems.view().find((v) => v.id === id)!.platform, name).toBe(platform);
      expect(picture(s, id!), name).toBe(seen);
    } finally {
      s.project.systems.removeSystem(id!);
    }
  }
});

test("an adopted Game Gear's stored gameGear is not reported as a dropped knob, and it boots a Game Gear", () => {
  const s = bootSession();
  const rom = stageRom(s, GG, "adopt-gg.sms");
  const { result: id, warnings } = warned(() =>
    s.project.systems.adopt({ romPath: rom, core: "mesen", roles: [{ kind: "mesen", config: { gameGear: true } }] }),
  );
  expect(id != null).toBe(true);
  try {
    expect(warnings.filter((w) => w.includes("gameGear"))).toEqual([]);
    expect(s.project.systems.view().find((v) => v.id === id)!.platform).toBe("gg");
    expect(picture(s, id!)).toBe("160x144 published");
  } finally {
    s.project.systems.removeSystem(id!);
  }
});

test("a hand-edited sdRoot that is not a string loads at the node's empty root, and the load says so", () => {
  // A hand edit for "no SD root" is null. The document cannot carry it (the node reads a string), so the node's own
  // default, the empty root (a per-build scratch card), is written in its place, and the store keeps what the file
  // said.
  const s = bootSession();
  const rom = stageRom(s, NES, "sdroot.nes");
  const { result: id, warnings } = warned(() =>
    s.project.systems.adopt({ romPath: rom, core: "mesen", roles: [{ kind: "mesen", config: { sdRoot: null } }] }),
  );
  expect(id != null).toBe(true);
  try {
    expect(warnings.filter((w) => w.startsWith("[systems]"))).toEqual([
      `[systems] ${rom}: its stored mesen config holds a value this build does not read as written: ` +
        "dropped sdRoot null",
    ]);
    const config = s.project.systems.view().find((v) => v.id === id)!.roles.find((r) => r.kind === "mesen")!.config;
    expect(config.sdRoot).toBe(null);
    expect(picture(s, id!).endsWith(" published")).toBe(true);
  } finally {
    s.project.systems.removeSystem(id!);
  }
});
