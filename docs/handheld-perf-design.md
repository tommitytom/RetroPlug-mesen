# Handheld performance: design

Branch `feature/handheld-perf`, cut from `main` (c6ea66f), released as Mesen 0.4.0 at RetroPlug API level 7. It
re-lands the NES half of RetroPlug's unmerged `feature/handheld-perf-modular` (041a9b072, built while Mesen was still
in RetroPlug's tree), so risa (NES, MMC5), BlipToaster and smsggdj run with headroom on the Anbernic RG35XX+
(Cortex-A53, muOS). RetroPlug's half (the API 7 contract, the `auto` speed knobs, the handheld app fixes, the Game Boy
wait-loop skip) is designed in RetroPlug's `docs/handheld-perf-design.md` on its `feature/handheld-perf-port` branch;
this pack depends on it only through the SDK.

Device results of the old branch, the bar (A53, real app, screen on, PGO + LTO, `--perf-defaults` launcher): risa fast
71-76% load and realtime (exact 138%, not realtime), smsggdj SMS 71% / GG 69%. Without PGO risa fast was 83-87%:
realtime, but marginal.

| | Topic | Changes output? | Gate |
|---|---|---|---|
| B | Exact speed-ups: lazy MMC5 audio, sparse mixer clear, fast savestate zlib | no | none |
| C | Fast NES PPU (dirty/partial frames) and triangle hold | picture: no; triangle: yes | `video`, `triangle` |
| E | PGO: the linux-arm64 release, and a local cross path for the device | no | build option |

## 1. Order

1. RetroPlug's branch lands its API 7 contract and speed knobs first and pushes; its `build.yml` run is green at a
   commit X. Until then this branch builds against a local SDK (`RETROPLUG_SDK_ARCHIVE` names a RetroPlug build's
   `build/sdk/retroplug-sdk-<platform>.tar.gz`).
2. B, then C, then E, here.
3. `sdk.json` moves to X; `tools/ci.sh` and CI green; risa's full run by hand (its README: `linux-x64-gnu13`, the
   local resources tree) passes against this branch's pack, since B and C change NES paths risa rides; retroplug-packs'
   `packs-ci` with `retroplug_commit` = X and `source_refs` naming this branch builds every entry green.
4. Merge to `main`, tag `v0.4.0`, release, index pull request.
5. The device run (RetroPlug's design, section 7) measures this pack twice: the local PGO + LTO cross-build (section 5)
   and the indexed linux-arm64 release.

Every push, pull request, release and index merge waits for the user's go-ahead at the time.

## 2. B: exact speed-ups (no knob)

Every edit to an upstream file under `deps/mesen` carries a `RetroPlug:` marker (AGENTS.md).

### 2.1 Golden test first
Before any core change, a parity group, `test/parity/mmc5-golden.test.ts` (only the parity run powers a core on in a
fixed state), plays `test/roms/bliptoaster-mmc5.nes` from a MIDI pattern
built to exercise what a lazily clocked MMC5 replays (both pulses and the 2A03, silent stretches, notes that start
inside them, overlaps, and a savestate saved mid-song and loaded back) and pins the PCM hashes, recorded on 0.3.2's
per-cycle MMC5 on `linux-x64-gnu13`. It lands in its own commit and must stay green through B. risa's render baselines,
run by hand from the risa repo, are the second proof.

### 2.2 Changes
- **Lazy MMC5 audio** (`Mmc5Audio.h`, `MMC5.h`, `NesApu.{h,cpp}`, `BaseMapper.h`): the MMC5 pulses are clocked from
  the APU cycle counter on demand rather than every CPU cycle; replay skips event-free stretches; a silent pulse
  advances in closed form. Catch-up runs before any `$5000-$5015` access (reads, writes and debugger peeks), before
  `GetState` and `Serialize`, and at the start of `NesApu::EndFrame`.
- **Sparse mixer clear** (`NesSoundMixer.cpp` `EndFrame`): clear only the slots written this frame.
- **Savestate screenshot** (`Shared/SaveStateManager.cpp` `SaveVideoData`): `compress2(..., MZ_BEST_SPEED)`. The
  0.5 s state snapshot runs on the audio thread and the default level dominated its cost. Old states still load.

## 3. C: fast NES PPU and triangle hold

### 3.1 The knobs
Two role fields on the `mesen` role, additive (zod `.default()` fills them), declared as speed knobs in the NES
descriptor's `speedKnobs` (RetroPlug's API 7 `ConsoleDescriptor.speedKnobs`), so the host resolves `auto`:

| Field | Values | `auto` exact / perf | Meaning of the non-exact value |
|---|---|---|---|
| `video` | `auto` / `exact` / `fast` | `exact` / `fast` | dirty/partial-frame PPU (3.3) |
| `triangle` | `auto` / `exact` / `hold` | `exact` / `hold` | period 0/1 triangle held at its mean (3.4) |

- `ts/app.ts` (the role), `ts/enums.ts`, `ts/consoles.ts` (the descriptor) and `ts/ui/index.ts` (two plain menu rows,
  `Video` and `Triangle`, `Auto` first, with no description under them). `test/cli/recorded-menu.json` gains those
  rows and nothing else.
- Two RetroPlug fields on Mesen's `NesConfig` (`Shared/SettingTypes.h`). `MesenNode` sets them through
  `MesenNesSystem` as live node settings: switching to exact makes the next frame full. `recorded-knobs.json` and
  `console-cases.ts`'s `OWN_FIELDS` follow the descriptor, as `console-tables` requires.
- The README's settings section documents what each trades: `video: fast` redraws only what changed (a game that
  polls sprite-0 hit or sprite overflow can misbehave, and every mapper outside the allowlist runs exact);
  `triangle: hold` parks an ultrasonic triangle at its midpoint instead of stepping it every cycle (cheaper, with one
  soft click when it parks).

### 3.2 Plumbing
- Mapper allowlist in `MesenNesSystem`, checked against the loaded mapper: NROM (0), UxROM (2), CNROM (3), MMC5 (5),
  AxROM (7), N163 (19), VRC6 (24, 26), UNROM-512 (30), FME-7 / Sunsoft 5B (69), VRC7 (85). Anything else (notably the
  MMC3 family, whose IRQ counts PPU A12 edges) runs exact and logs one line. The allowlist means "IRQ not derived from
  PPU fetches"; MMC5's fetch-derived IRQ is kept working by its busy hook (3.3).
- `MesenNesDebugSession` fills `PpuState`'s four fast-video counts (`fastLite`, `fastFull`, `fastPartial`,
  `fastConverted`; every frame counts as full while video runs exact).

### 3.3 Dirty/partial-frame PPU
- Per-frame plan decided at the pre-render line: **lite** (nothing changed: event-only PPU, keeping the fetch pattern
  and timing the mapper sees), **partial** (only changed tile rows and sprite lines drawn, starting from a copy of the
  last published frame), **full**.
- Dirty sources: the scroll/ctrl/mask signature (t, fine X, raw `$2000` / `$2001`, OAMADDR); OAM per sprite; `$2007`
  writes that change a byte (palette or CHR-RAM: whole frame; nametable/attribute: tile rows); MMC5 registers
  (`$5101`, `$5104-$5107`, `$5120-$5130`, `$5200-$5202`) on a value change; MMC5 ExRAM writes in modes 0/1; and a hook
  in `BaseMapper::SetPpuMemoryMapping` and `SetMirroringType` that marks the frame dirty when the CHR or nametable
  mapping actually changes, so a bank switch on any allowlisted mapper dirties the picture.
- Any PPU register write while lines -1..239 run (rendering on or off), and a mapping change then, call
  `RpMidFrame()`: every later line is drawn. The line the change lands on, if fast video was not drawing it, keeps
  the last picture for that one frame; so does the next line when the change lands after dot 256 on a mapper that
  counts the PPU's fetches (MMC5), or when it turns rendering on at dots 65-256 with it off. The line's sprite
  evaluation is replayed while rendering is on, so the next line's sprites are exact. The frame after is drawn in
  full. A change between frames, or on a line fast video was drawing, is exact.
- A nametable byte written through `$2007` normally reaches the one tile row the main scroll maps it to. When some
  page of `$2000-$2FFF` is also mapped in `$0000-$1FFF` (UNROM-512 four-screen, N163 mapping CIRAM into a pattern
  slot), the byte is tile data too: `BaseMapper::RpNametableWriteReachesOtherRows` then plans the whole frame. A page
  move only marks that comparison stale, so MMC5's per-line CHR swaps pay one store each.
- A drawn line needs the line before it run in full (sprite evaluation, first two tile fetches) without writing
  pixels (`_rpNoDraw`).
- MMC5 busy hook (`BaseMapper::SetPpuLiteBusy`, `MMC5.h`): keeps the in-frame idle counter alive across sparse lite
  reads, so the scanline IRQ fires on the same dot.
- Safety net: a full frame every 60.

### 3.4 Triangle hold
`TriangleChannel.h`: when the timer period is 0 or 1 (ultrasonic, risa's parked triangle), output the sequencer mean
(8) instead of stepping the sequence every CPU cycle. Not sample-exact: one brief low-frequency step per park or
unpark, residue measured at -64 dB.

## 4. E: PGO

- A CMake option `RETROPLUG_PGO=off|gen|use` in `native/CMakeLists.txt`, default `off`, on the `mesen` core and the
  pack's wrapper. `gen`: `-fprofile-generate -fprofile-update=single`. `use`: `-fprofile-use -fprofile-correction
  -fprofile-partial-training -Wno-missing-profile`. GCC only; configure fails with a clear message on any other
  compiler.
- `tools/pgo-build.sh <sdk dir> <build dir> [--roms <dir>]`: configure `gen`, build, train, reconfigure `use`,
  rebuild, in the same build dir so the `.gcda` files sit beside the objects. Training is a `retroplug-cli` session
  (`tools/pgo/train.ts`, `report.ts`) on the SDK's CLI with the `gen` pack on its pack path:

  | ROM | Workload | Knobs |
  |---|---|---|
  | the six BlipToaster variants (`test/roms`) | MIDI | `video` exact and fast, `triangle` exact and hold |
  | smsggdj SMS and GG (`test/roms`) | the parity scenes' metronome song playing (the `.sav` holds none) | n/a |
  | every `.nes` / `.sms` / `.gg` under `--roms` (local only, none named) | play from power-on | exact and fast |
  | one of those with its battery beside it (`.sav`, `.srm`) | from it: START plays; edits playing, stopped | both |

  It prints a before/after speed table per scenario and fails on a scenario more than 3% slower.
- The phase switch is proved: every object's `__gcov` counters are zero after a `use` build, and a control object
  recompiled away from its `.gcda` must differ from the `use` build's.
- **The linux-arm64 release leg is the only CI build with PGO**: on a tag or a dry run, `ci.yml`'s linux-arm64 leg runs
  `tools/pgo-build.sh` (natively, on its arm64 runner) and `tools/ci.sh` then tests and packs the `use` build. That is
  the handheld and Raspberry Pi target, where the headroom matters. linux-x64 holds the exact-byte parity goldens and
  stays unprofiled, as do macOS (Clang) and Windows (MSVC). Release notes say which leg is profiled.
- **A profile must not change the audio**: arm64's goldens only agree with themselves, so the dry run also renders a
  BlipToaster song through the plain and the PGO build and requires identical PCM hashes.

## 5. The local cross path (the device dev loop)

- `cmake/toolchains/aarch64-cortex-a53.cmake`: `aarch64-linux-gnu-gcc-13` / `g++-13` with Ubuntu's arm64 cross libc
  (`libc6-dev-arm64-cross`, no full sysroot: the pack links nothing beyond libc and libstdc++), `-mcpu=cortex-a53`.
- `tools/cross-build.sh <linux-arm64 sdk dir> <build dir> [--pgo [--roms <dir>]]`: builds the pack for the handheld
  against a linux-arm64 SDK (fetched with `tools/fetch-sdk.sh <dir> linux-arm64`, or a local RetroPlug cross-build's
  archive), LTO on. With `--pgo` it runs `tools/pgo-build.sh`'s phases with training under `qemu-aarch64-static`,
  running the SDK's arm64 `retroplug-cli`; `QEMU_LD_PREFIX` names an arm64 root that has the CLI's shared libraries
  (the README says how to get one).
- A glibc floor check: `readelf -V` on the module must name nothing above `GLIBC_2.38` (muOS's glibc), or the build
  fails. 0.3.2's released linux-arm64 module is at 2.38 today; the check keeps a release from drifting past it, and
  `ci.yml`'s linux-arm64 leg runs it too.

## 6. Verification

Each topic is done when its gate exits zero.

| Topic | Gate |
|---|---|
| B | `mmc5-golden` unchanged through every B commit; the parity goldens unmoved; `tools/ci.sh` green. |
| C | Native `NesFastVideo` (every BlipToaster variant exact against fast, frame for frame and PCM; a non-allowlisted mapper reports exact; the VRC6 mapping-change and N163 pattern-page cases within 3.3's bound), `NesSpeedKnobs`, `NesTriangleHold` (identical PCM for period 2 or more, residue below -45 dB parked); the parity goldens unmoved with the knobs at their defaults; the recorded menu gains only the two rows; `tools/ci.sh` green; risa's full run by hand, including its fast-video case (play, edit while playing, edit while stopped: pictures identical but for 3.3's torn lines, PCM identical with `triangle: exact`). |
| E | `tools/pgo-build.sh` completes all four phases with no scenario slower; `tools/cross-build.sh --pgo` completes and the floor check passes; a `ci.yml` dry run builds, tests and packs the PGO'd linux-arm64 leg with the PCM hashes identical. |
| Release | `sdk.json` at X; CI green on all four legs; retroplug-packs' `packs-ci` at X green; the device run's numbers within a few points of the bar for both builds. |

## 7. Out of scope

- PGO on linux-x64, macOS and Windows.
- A finding the old branch left open, kept as a note for later work here: upstream's
  `BaseMapper::SetPpuMemoryMapping` (`ChrMemoryType` overload) clears `_chrPages[i]` from 0 rather than
  `firstSlot + i` when `sourceSize == 0` or `accessType == 0`.
