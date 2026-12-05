// C2: the "mesen" system-role knobs (NES Region + Remove Sprite Limit) reach a REAL Mesen core.
// Two native paths: (1) a non-default region is a construct-time field its system node builds the core with
// (the config reaches configureNes before LoadRom); (2) live setRoleConfig edits ride the published document as the
// NES node's settings, which it hands the setters at its next block: the live sprite-limit toggle and the
// region change (which forces emu_->Reset()) both leave the core alive and rendering. (Honest scope: this proves the
// round-trip reaches the core and survives both apply modes; the knobs' visible/timing effect isn't
// asserted headlessly - the TS mock tests carry the semantics.)
// Moved from RetroPlug's test-native/app-mesen-settings.test.ts (part 3b).
import { test, expect, skip, bootSession } from "retroplug-cli";

const NES = "test/roms/bliptoaster.nes";

test("a NES core boots with a non-default region from its role config (its node's build)", () => {
  const s = bootSession();
  const be = s.backend;
  if (!be.fileExists(NES)) skip("no NES rom");
  const project = s.project;
  const audio = s.audio;

  // adopt a saved NES system whose mesen role carries region PAL -> its node's settings carry it -> the build's
  // MesenNesConfig gives it to configureNes before LoadRom.
  project.systems.adopt({ romPath: NES, roles: [{ kind: "mesen", config: { region: "pal", removeSpriteLimit: false } }] });
  const v = project.systems.view()[0];
  expect(v.platform).toBe("nes");
  expect(v.roles.find((r) => r.kind === "mesen")?.config.region).toBe("pal");

  audio.renderAudio(500);
  expect(be.getFrame(v.id)?.published).toBeTruthy(); // booted + rendered
  project.systems.removeSystem(v.id);
});

test("live NES knob edits reach the core: sprite-limit (live) + region (resets) both keep it rendering", () => {
  const s = bootSession();
  const be = s.backend;
  if (!be.fileExists(NES)) skip("no NES rom");
  const project = s.project;
  const audio = s.audio;

  const id = (project.systems.loadRom(NES) as { system: number }).system;
  audio.renderAudio(500);
  expect(be.getFrame(id)?.published).toBeTruthy();

  // Live: mutates GetNesConfig().RemoveSpriteLimit, no reset.
  expect(project.systems.setRoleConfig(id, "mesen", { removeSpriteLimit: true })).toBeTruthy();
  audio.renderAudio(200);
  expect(be.getFrame(id)?.published).toBeTruthy();

  // Region change forces emu_->Reset() (RunFrame is bypassed). The core reboots and must render again.
  expect(project.systems.setRoleConfig(id, "mesen", { region: "pal" })).toBeTruthy(); // PAL
  audio.renderAudio(500);
  expect(be.getFrame(id)?.published).toBeTruthy(); // survived the reset

  // Re-sending the same region is a no-op (value-guarded - no spurious reset).
  expect(project.systems.setRoleConfig(id, "mesen", { region: "pal" })).toBeTruthy();
  audio.renderAudio(200);
  expect(be.getFrame(id)?.published).toBeTruthy();
  project.systems.removeSystem(id);
});
