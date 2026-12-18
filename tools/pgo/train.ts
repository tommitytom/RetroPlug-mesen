// The PGO training workload (tools/pgo-build.sh; README, PGO): one retroplug-cli session that runs every scenario on
// the pack being profiled, weighted towards the handheld's knob set, so the profile carries the code the device runs
// while the exact paths stay warm enough to be optimised too. tools/pgo-build.sh bundles it (tools/pgo/bundle.mjs) and
// runs it from the repo's root on the SDK's CLI, with the built pack as its one pack and RETROPLUG_DETERMINISTIC=1, so
// two builds' runs render the same bytes.
//
// A scenario adds one system, sets its knobs, boots it and brings it to the state it is measured in, then takes the
// savestate the core publishes: every pass rebuilds the system from those bytes, renders the measured window and
// removes it, so the passes agree with each other byte for byte, and with the same scenario in another build.
//
// Env:
//   RP_PGO_MEASURE=1  time each scenario best of three and print `PGO {json}` (tools/pgo/report.mjs reads it);
//                     otherwise run each scenario's training passes (its weight) and print `PGO-TRAINED <name>`
//   RP_PGO_MS=<n>     the measured window per pass, 1500 by default
//   RP_PGO_ONLY=<sub> only the scenarios whose name contains <sub>
//   RP_PGO_ROMS=<dir> a local folder whose .nes, .sms and .gg files (at any depth) join the workload: one with its
//                     battery beside it (the same name with .sav or .srm) boots from that battery and is played with
//                     START, edited while playing, and edited stopped; one without plays from power-on with no input
// Every scenario also prints `PGO-HASH {json}`: its PCM's FNV-1a 64, which a profile must never move.
import { Button, runSession, type Session } from "retroplug-cli";
import { buildSmsMetronomeSav, pokeMetronomeIntoWram, SMS_SYNC_OFF, WRAM_BASE } from "../../test/parity/smsSyncSong.js";

declare const tjs: { env: Record<string, string> };
/** Fractional milliseconds, which the SDK's CLI runtime provides (Date.now() ticks whole ones). */
declare const performance: { now(): number };

const envInt = (name: string, fallback: number): number => {
  const n = Number.parseInt(tjs.env[name] ?? "", 10);
  return Number.isFinite(n) ? n : fallback;
};

const MEASURING = tjs.env.RP_PGO_MEASURE === "1";
const MEASURE_MS = Math.max(200, envInt("RP_PGO_MS", 1500));
const ONLY = tjs.env.RP_PGO_ONLY ?? "";
const ROMS = tjs.env.RP_PGO_ROMS ?? "";

const SAMPLE_RATE = 48000; // the device's rate: a profile trained at 44.1 kHz carries a resampler path it never runs
const CHUNK_MS = 100; // the input granularity (one MIDI stage) and the render unit
const CHUNKS = Math.max(2, Math.round(MEASURE_MS / CHUNK_MS));
const NES_BOOT_MS = 1500; // test/parity/scenes.ts's BOOT_MS: a BlipToaster build drops MIDI sent before its init ends
const SMS_BOOT_MS = 3000; // scenes.ts's SMS_BOOT_MS: smsggdj wipes a song written before its own init
// Rendered after a scenario's last input and before its savestate is taken: the core publishes one every half second
// of audio, so this is long enough that the state taken is one published after the input.
const SETTLE_MS = 600;
const MEASURE_REPEATS = 3;
const HANDHELD_WEIGHT = 2; // the handheld's knob set trains twice as often as the exact one
const EXACT_WEIGHT = 1;
const AUDIO_FLOOR = 1e-4; // a scenario that should sound and peaks below this never started
const PAUSE = 7; // the Master System's Pause button (scenes.ts)
const SCALE = [60, 62, 64, 65, 67, 69, 71, 72];

interface Knobs {
  name: string;
  weight: number;
  fields?: { video: string; triangle: string };
}
const NES_FAST: Knobs = { name: "fast", weight: HANDHELD_WEIGHT, fields: { video: "fast", triangle: "hold" } };
const NES_EXACT: Knobs = { name: "exact", weight: EXACT_WEIGHT, fields: { video: "exact", triangle: "exact" } };
const NO_KNOBS: Knobs = { name: "play", weight: HANDHELD_WEIGHT };

interface Scenario {
  name: string;
  knobs: Knobs;
  /** A MIDI-driven or playing scenario must sound; a ROM from RP_PGO_ROMS may legitimately be silent. */
  expectAudio: boolean;
  /** Fast video must have planned fast frames (every BlipToaster build is on the allowlist). */
  checkFastVideo: boolean;
  open(s: Session): number;
  prepare(s: Session, id: number): void;
  advance(s: Session, id: number, chunk: number): void;
}

/** A note on every channel in `channels` every `everyChunks` chunks, the previous step's note released first.
 *  Stateless: every pass stages the same bytes. */
function midiPattern(channels: number[], everyChunks: number): (chunk: number) => number[][] {
  return (chunk) => {
    if (chunk % everyChunks !== 0) return [];
    const step = (chunk / everyChunks) % SCALE.length;
    const released = SCALE[(step + SCALE.length - 1) % SCALE.length];
    const out: number[][] = [];
    for (const ch of channels) {
      out.push([0x80 | ch, released, 0]);
      out.push([0x90 | ch, SCALE[step], 100]);
    }
    return out;
  };
}

function renderMs(s: Session, ms: number): void {
  for (let t = 0; t < ms; t += CHUNK_MS) s.audio.renderAudio(Math.min(CHUNK_MS, ms - t));
}

const stem = (path: string): string => path.replace(/\.[^./]+$/, "");

/** `path` copied under the config folder as `name`, with `battery` (when given) as the copy's sibling .sav: a battery
 *  cart is never booted where it lives, since a rebuild flushes into the sibling. */
function copyRom(s: Session, path: string, name: string, battery: string | null): string {
  const bytes = s.backend.readFile(path);
  if (!bytes) throw new Error(`cannot read ${path} (run from the repo's root)`);
  const dst = `${s.backend.configDir()}/pgo-roms/${name}`;
  if (!s.backend.writeFile(dst, bytes)) throw new Error(`cannot write ${dst}`);
  if (battery !== null) {
    const sav = s.backend.readFile(battery);
    if (!sav) throw new Error(`cannot read ${battery}`);
    if (!s.backend.writeFile(`${stem(dst)}.sav`, sav)) throw new Error(`cannot write ${stem(dst)}.sav`);
  }
  return dst;
}

/** A tap of `buttons` held `holdMs`, rendered in chunks like every other boot. */
function tap(s: Session, id: number, buttons: number[], holdMs: number): void {
  for (const b of buttons) s.audio.pressButton(id, b, true);
  renderMs(s, holdMs);
  for (const b of buttons) s.audio.pressButton(id, b, false);
}

/** A press that lands on measured chunk `at` and is released `holdChunks` later. Chunk-stamped, so every pass stages
 *  the same input. */
interface Press {
  at: number;
  buttons: number[];
  holdChunks: number;
}

function runPresses(s: Session, id: number, presses: Press[], chunk: number): void {
  for (const p of presses) {
    if (chunk === p.at) for (const b of p.buttons) s.audio.pressButton(id, b, true);
    if (chunk === p.at + p.holdChunks) for (const b of p.buttons) s.audio.pressButton(id, b, false);
  }
}

/** Add `path` and set its knobs, reading the stored role back: a field the role dropped would train nothing. */
function add(s: Session, path: string, k: Knobs, what: string): number {
  const id = s.project.systems.addSystem(path);
  if (id == null) throw new Error(`${what}: addSystem(${path}) failed`);
  if (k.fields) {
    if (!s.project.systems.setRoleConfig(id, "mesen", k.fields)) throw new Error(`${what}: setRoleConfig refused`);
    const role = s.project.systems.view().find((v) => v.id === id)?.roles.find((r) => r.kind === "mesen");
    for (const [field, value] of Object.entries(k.fields))
      if (role?.config[field] !== value) throw new Error(`${what}: the mesen role dropped ${field} (wanted ${value})`);
  }
  return id;
}

/** Every BlipToaster build under both knob sets, MIDI on the 2A03's four voices and the cart's first two. */
function nesScenarios(): Scenario[] {
  const roms = ["bliptoaster.nes", "bliptoaster-mmc5.nes", "bliptoaster-n163.nes", "bliptoaster-s5b.nes",
    "bliptoaster-vrc6.nes", "bliptoaster-vrc7.nes"];
  const out: Scenario[] = [];
  for (const rom of roms) {
    for (const k of [NES_FAST, NES_EXACT]) {
      const midi = midiPattern([0, 1, 2, 3, 5, 6], 2);
      const name = `nes/${rom}/${k.name}`;
      out.push({
        name,
        knobs: k,
        expectAudio: true,
        checkFastVideo: true,
        open: (s) => add(s, `test/roms/${rom}`, k, name),
        prepare: (s) => renderMs(s, NES_BOOT_MS),
        advance: (s, _id, chunk) => {
          for (const m of midi(chunk)) s.audio.stageMidiIn(m);
        },
      });
    }
  }
  return out;
}

/** smsggdj on both machines playing the metronome song the parity scenes play (scenes.ts smsStart): the Z80, the VDP
 *  and the PSG, which no NES scenario reaches. Its in-repo battery holds no song, so the song is written into work RAM
 *  after the cart's own init, then Pause starts it. */
function smsScenarios(): Scenario[] {
  const out: Scenario[] = [];
  for (const machine of ["sms", "gg"]) {
    const name = `sms/smsggdj_v0_45.${machine}/play`;
    out.push({
      name,
      knobs: NO_KNOBS,
      expectAudio: true,
      checkFastVideo: false,
      open: (s) => {
        const rom = copyRom(s, `test/roms/smsggdj_v0_45.${machine}`, `${machine}-smsggdj_v0_45.${machine}`, null);
        if (!s.backend.writeFile(`${stem(rom)}.sav`, buildSmsMetronomeSav(SMS_SYNC_OFF)))
          throw new Error(`${name}: cannot write its battery`);
        return add(s, rom, NO_KNOBS, name);
      },
      prepare: (s, id) => {
        renderMs(s, SMS_BOOT_MS);
        const caps = {
          writeCpu: (_: number, addr: number, v: number) =>
            s.project.systems.writeRam(id, addr - WRAM_BASE, Uint8Array.of(v)),
        };
        if (pokeMetronomeIntoWram(caps, id) === 0) throw new Error(`${name}: the song did not differ from a blank one`);
        s.audio.pressButton(id, PAUSE, true);
        renderMs(s, 100);
        s.audio.pressButton(id, PAUSE, false);
        renderMs(s, 100);
      },
      advance: () => {},
    });
  }
  return out;
}

/** A cart booted from its battery: how long it runs before START, and START's hold. */
const BATTERY_BOOT_MS = 2000;
const START_HOLD_MS = 100;

/** What a battery cart is trained on, mirroring the device's sessions: the song playing, the song edited while it
 *  plays (cursor moves and A+Up value edits), and the same edits with nothing playing (no START). */
interface BatteryWork {
  kind: string;
  start: boolean;
  presses: Press[];
}
const BATTERY_WORK: BatteryWork[] = [
  { kind: "play", start: true, presses: [] },
  {
    kind: "edit",
    start: true,
    presses: [
      { at: 4, buttons: [Button.Down], holdChunks: 1 },
      { at: 6, buttons: [Button.Right], holdChunks: 1 },
      { at: 8, buttons: [Button.A, Button.Up], holdChunks: 1 },
      { at: 10, buttons: [Button.A, Button.Up], holdChunks: 1 },
    ],
  },
  {
    kind: "stopped",
    start: false,
    presses: [
      { at: 3, buttons: [Button.Down], holdChunks: 1 },
      { at: 6, buttons: [Button.A, Button.Up], holdChunks: 1 },
    ],
  },
];

/** Every .nes, .sms and .gg under RP_PGO_ROMS: a NES under both knob sets, the others as they are. A ROM with its
 *  battery beside it (the same name with .sav, else .srm) boots from that battery and trains BATTERY_WORK, and its
 *  START must make it sound (a save that plays nothing is a fixture to remove, not a workload); one without plays from
 *  power-on with no input and may be silent. Local only: no ROM is named here. */
function romScenarios(s: Session): Scenario[] {
  if (!ROMS) return [];
  const root = ROMS.replace(/\/+$/, "");
  const files: string[] = [];
  const walk = (dir: string): void => {
    for (const entry of s.backend.listDir(dir)) {
      if (entry.endsWith("/")) walk(`${dir}/${entry.slice(0, -1)}`);
      else if (/\.(nes|sms|gg)$/i.test(entry)) files.push(`${dir}/${entry}`);
    }
  };
  walk(root);
  const out: Scenario[] = [];
  files.sort().forEach((path, i) => {
    const relative = path.slice(root.length + 1);
    const copyName = `rom${i}-${path.slice(path.lastIndexOf("/") + 1)}`;
    const battery = [".sav", ".srm"].map((ext) => `${stem(path)}${ext}`).find((p) => s.backend.fileExists(p)) ?? null;
    const knobSets = /\.nes$/i.test(path) ? [NES_FAST, NES_EXACT] : [NO_KNOBS];
    for (const k of knobSets) {
      if (battery === null) {
        const name = `roms/${relative}/${k.name}`;
        out.push({
          name,
          knobs: k,
          expectAudio: false,
          checkFastVideo: false,
          open: (sess) => add(sess, copyRom(sess, path, copyName, null), k, name),
          prepare: (sess) => renderMs(sess, NES_BOOT_MS),
          advance: () => {},
        });
        continue;
      }
      for (const w of BATTERY_WORK) {
        const name = `roms/${relative}/${w.kind}/${k.name}`;
        out.push({
          name,
          knobs: k,
          expectAudio: w.start,
          checkFastVideo: false,
          open: (sess) => add(sess, copyRom(sess, path, copyName, battery), k, name),
          prepare: (sess, id) => {
            renderMs(sess, BATTERY_BOOT_MS);
            if (w.start) tap(sess, id, [Button.Start], START_HOLD_MS);
          },
          advance: (sess, id, chunk) => runPresses(sess, id, w.presses, chunk),
        });
      }
    }
  });
  return out;
}

/** What the core recorded: fast video planned lite / partial frames, and exact video none. */
function checkKnobsRan(s: Session, id: number, sc: Scenario): void {
  const video = sc.knobs.fields?.video;
  if (!video) return;
  const ppu = s.backend.getPpuState(id);
  if (typeof ppu.fastLite !== "number") throw new Error("getPpuState has no fast-video counts: is the SDK at API 7?");
  const fast = ppu.fastLite + ppu.fastPartial + ppu.fastConverted;
  if (video === "exact" && fast !== 0) throw new Error(`${sc.name}: exact video planned ${fast} fast frame(s)`);
  if (video === "fast" && fast === 0) {
    if (sc.checkFastVideo) throw new Error(`${sc.name}: fast video planned no lite or partial frame`);
    console.log(`PGO-NOTE ${sc.name}: fast video ran exact (its mapper is off the allowlist)`);
  }
}

function peakOf(samples: Float32Array): number {
  let peak = 0;
  for (let i = 0; i < samples.length; i++) peak = Math.max(peak, Math.abs(samples[i]));
  return peak;
}

/** FNV-1a 64 of every chunk's little-endian float bytes, as 16 hex digits. */
function pcmHash(chunks: Float32Array[]): string {
  let hi = 0xcbf29ce4;
  let lo = 0x84222325;
  for (const chunk of chunks) {
    const bytes = new Uint8Array(chunk.length * 4);
    const view = new DataView(bytes.buffer);
    chunk.forEach((v, i) => view.setFloat32(i * 4, v, true));
    for (let i = 0; i < bytes.length; i++) {
      lo = (lo ^ bytes[i]) >>> 0;
      const product = lo * 0x1b3;
      const carry = Math.floor(product / 0x100000000);
      const nextHi = (Math.imul(hi, 0x1b3) >>> 0) + carry + (((lo & 0xffffff) << 8) >>> 0);
      lo = product >>> 0;
      hi = nextHi >>> 0;
    }
  }
  return hi.toString(16).padStart(8, "0") + lo.toString(16).padStart(8, "0");
}

runSession((s) => {
  if (!s.audio.setSampleRate(SAMPLE_RATE)) throw new Error(`setSampleRate(${SAMPLE_RATE}) was refused`);
  const list = [...nesScenarios(), ...smsScenarios(), ...romScenarios(s)].filter((sc) => sc.name.includes(ONLY));
  if (list.length === 0) throw new Error(`no scenario name contains '${ONLY}' (RP_PGO_ONLY)`);
  let ran = 0;
  for (const sc of list) {
    const id = sc.open(s);
    sc.prepare(s, id);
    renderMs(s, SETTLE_MS);
    const view = s.project.systems.view().find((v) => v.id === id);
    const state = s.backend.readState(id);
    if (!view || !state) throw new Error(`${sc.name}: no published savestate to re-enter from`);
    s.project.systems.removeSystem(id);
    const passes = MEASURING ? MEASURE_REPEATS : sc.knobs.weight;
    let best = Infinity;
    let peak = 0;
    let hash: string | undefined;
    for (let pass = 0; pass < passes; pass++) {
      const live = s.project.systems.adopt(
        { core: view.core, romPath: view.romPath, roles: view.roles },
        { stateBytes: state },
      );
      if (live == null) throw new Error(`${sc.name}: the savestate did not boot for pass ${pass}`);
      const chunks: Float32Array[] = [];
      const t0 = performance.now();
      for (let chunk = 0; chunk < CHUNKS; chunk++) {
        sc.advance(s, live, chunk);
        const pcm = s.audio.renderAudio(CHUNK_MS);
        chunks.push(pcm);
        peak = Math.max(peak, peakOf(pcm));
      }
      best = Math.min(best, performance.now() - t0);
      if (pass === 0) checkKnobsRan(s, live, sc);
      s.project.systems.removeSystem(live);
      const h = pcmHash(chunks);
      if (hash === undefined) hash = h;
      else if (h !== hash) throw new Error(`${sc.name}: pass ${pass} rendered other PCM (${h}, not ${hash})`);
    }
    if (sc.expectAudio && peak < AUDIO_FLOOR) throw new Error(`${sc.name}: stayed silent (peak ${peak})`);
    ran++;
    const audioMs = CHUNKS * CHUNK_MS;
    if (MEASURING) {
      // xrt: emulated ms per wall ms (load is 100 / xrt). weight is the corpus weight, not the repeat count. peak is
      // the window's loudest sample, which says a scenario that may be silent really played.
      const xrt = audioMs / Math.max(best, 1);
      const row = { scenario: sc.name, weight: sc.knobs.weight, audioMs, wallMs: best, xrt, hash, peak };
      console.log(`PGO ${JSON.stringify(row)}`);
    } else {
      console.log(`PGO-TRAINED ${sc.name}`);
    }
    console.log(`PGO-HASH ${JSON.stringify({ scenario: sc.name, hash })}`);
  }
  console.log(`PGO-DONE ${ran} scenarios`);
});
