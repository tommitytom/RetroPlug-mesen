// RetroPlug's v2 to v3 project step rewrites a mesen role's integer region and channelExportMode to the strings it
// froze for them (V3_ROLE_ENUMS.mesen in RetroPlug's src/projectConfig.ts), and goes on writing those whatever this
// pack's enums become: so every frozen value must stay one this pack's schema accepts as written, or an old NES project
// loads at a default. A literal copy of the frozen table, held to the schema, and an old project loaded through the
// session to the values its integers meant. Moved from RetroPlug's test/project/migrate-v3-frozen.test.ts (its mesen
// cross-check) when Mesen left RetroPlug.
import { test, expect, bootSession } from "retroplug-cli";
import { stage, stageRom } from "./rig.js";

const { MESEN_ROLE } = await import("pack:mesen/app");

/** RetroPlug's V3_ROLE_ENUMS.mesen, copied as literals. A frozen list never moves: a difference from RetroPlug's is
 *  this copy's mistake, never a reason to change the list. */
const V3_MESEN: Readonly<Record<string, readonly string[]>> = {
  region: ["auto", "ntsc", "pal", "dendy", "ntscJapan"],
  channelExportMode: ["mix", "stereoModPins", "pinsPlusRef", "individualMono"],
};

for (const [field, frozen] of Object.entries(V3_MESEN)) {
  test(`every frozen mesen.${field} value is one the schema accepts as written`, () => {
    expect(frozen.filter((value) => MESEN_ROLE.schema.parse({ [field]: value })[field] !== value)).toEqual([]);
  });
}

test("a v2 NES project's integer region and export mode load as the values their writer meant", () => {
  const s = bootSession();
  const rom = stageRom(s, "test/roms/bliptoaster.nes", "v2.nes");
  for (let i = 0; i < V3_MESEN.region.length; i++) {
    const config: Record<string, number> = { region: i };
    if (i < V3_MESEN.channelExportMode.length) config.channelExportMode = i;
    const file = {
      schemaVersion: "2",
      settings: {},
      systems: [{ platform: "nes", core: "mesen", romPath: rom, roles: [{ kind: "mesen", config }] }],
    };
    const path = stage(s, `v2-${i}.rplg`, new TextEncoder().encode(JSON.stringify(file)));
    expect(s.project.load(path).kind, `ordinal ${i}`).toBe("loaded");
    const view = s.project.systems.view();
    expect(view.length, `ordinal ${i}`).toBe(1);
    try {
      const got = view[0].roles.find((r) => r.kind === "mesen")!.config;
      expect(got.region, `region ordinal ${i}`).toBe(V3_MESEN.region[i]);
      if (i < V3_MESEN.channelExportMode.length) {
        expect(got.channelExportMode, `channelExportMode ordinal ${i}`).toBe(V3_MESEN.channelExportMode[i]);
      }
    } finally {
      s.project.systems.removeSystem(view[0].id);
    }
  }
});
