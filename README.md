# RetroPlug Mesen pack

RetroPlug's Mesen pack: the NES, GBA, SMS and Game Gear consoles, emulated by a vendored copy of
[SourMesen/Mesen2](https://github.com/SourMesen/Mesen2) (currently at upstream `b9fa69d`, with RetroPlug's marked
edits). It is a downloadable pack for [RetroPlug](https://github.com/tommitytom/RetroPlug), which loads it at run time;
it builds and tests against RetroPlug's pack SDK alone.

## Licence

`GPL-3.0-only` (see `LICENSE`). `deps/mesen/LICENSE` is the core's own, upstream's.

## Test ROMs

`test/roms/` holds the ROMs the CLI tests boot, each under its own licence, not this repo's `GPL-3.0-only`:

- `bliptoaster*.nes` and `bliptoaster.dbg` (the hand-written label file the pinned addresses come from) are
  BlipToaster's, MIT: `test/roms/LICENSE-bliptoaster`.
- `smsggdj_v0_45.sms`, `.gg` and `.sav` are smsggdj's, MIT: `test/roms/LICENSE-smsggdj`.

A case that needs a ROM no public repo may carry (nanoloop, risa builds) reads it from the folder a by-hand run names
with `-- --resources <dir>` (`test/cli/resources.ts`) and skips without it.

`retroplug-mesen-test`'s GBA cases read nanoloop from `RETROPLUG_RESOURCES_DIR` (`roms/nanoloop287d.gba` under it) and
`SKIP` without it: they are the only Catch2 skips in that binary, so a run without the variable reports 9 skipped.
A run with it (a by-hand run, `RETROPLUG_RESOURCES_DIR=<dir> build/bin/retroplug-mesen-test`) passes them.

## Settings

The `mesen` role's two NES speed knobs trade exactness for headroom on a slow device (the Anbernic handheld, a
Raspberry Pi). Each is `auto` by default, and `auto` is what a project saves: RetroPlug resolves it per host, to the
cheaper value under `retroplug-sdl --perf-defaults` (the handheld's launcher) and to the exact one on every other host
and in every offline render, so a project moved between machines leaves the choice to the host. An explicit value
wins everywhere. Both are live, and the System menu shows them as `Video` and `Triangle`.

- **`video`** (`auto` / `exact` / `fast`): `fast` redraws only what changed since the last drawn frame. A frame where
  nothing changed runs the PPU event-only (the fetch pattern and timing the mapper sees are kept), and a frame where
  only some tile rows or sprite lines changed draws those. A game that polls sprite-0 hit or sprite overflow can
  misbehave. A cart on a mapper outside the allowlist (NROM, UxROM, CNROM, MMC5, AxROM, N163, VRC6, UNROM-512,
  FME-7 / Sunsoft 5B, VRC7) runs exact whatever the knob says: the MMC3 family, whose IRQ counts the PPU's fetches,
  among them. A change landing mid-frame on a line fast video was not drawing leaves that line (on MMC5, at most the
  next too) showing the last picture for that one frame. Fast video is off while Mesen's debugger is attached.
- **`triangle`** (`auto` / `exact` / `hold`): `hold` parks an ultrasonic triangle (timer period 0 or 1, where a
  tracker parks it to silence it) at its midpoint instead of stepping it every CPU cycle: cheaper, with one soft
  click when it parks or unparks (measured at -64 dB). A triangle playing notes (period 2 or more) is sample-exact
  either way.

## The CLI tests

`test/cli` is the pack's own test folder: `tools/ci.sh` runs it on every platform with `retroplug-cli test test/cli
--fail-on-skip`, the built pack as the one pack on the path. A skip fails the run unless `tools/ci.sh` allows it with
`--allow-skip <file>=<n>`; the three it allows are the cases whose ROM is not in this repo and which skip without
`--resources`: `app-cores=1` (the GBA boot), `mesen-state-ceiling=1` (the GBA leg) and `risa-m0-spike=1` (a risa build).
To run those too, on a machine with RetroPlug's sibling resources tree:

```
retroplug-cli --pack <built pack folder> test test/cli --fail-on-skip -- --resources /workspaces/resources
```

The rules for a test here: it imports only the SDK (`from "retroplug-cli"`, and `pack:mesen/ui`, `pack:mesen/app`,
`pack:mesen/consoles` for the pack's own halves), never an `@retroplug/*` package or a path into RetroPlug's tree;
the folder is flat, with a helper beside the tests, and a relative import spells `.js`; ROMs are `test/roms/<file>`
(the CLI tests run from this repo's root); a scratch file goes under `s.backend.configDir()`; and a battery cart (an
smsggdj ROM, which has a sibling `.sav`, or a battery NES) is copied with its `.sav` to `configDir()` and booted
from the copy, since a rebuild flushes into the sibling. The roles these tests see are Mesen's and n8's
(`nes-n8-midi`), from the SDK's CLI; the cart packages' roles are their own repos' since RetroPlug's part 6.

Some files of `test/cli` are records a test holds the run to, each written only by its test's update variable, whose
diff is read before it is committed: `recorded-consoles.json` (`RP_MESEN_CONSOLES_UPDATE=1`, `console-tables`) and
`recorded-menu.json` (`RP_MESEN_MENU_UPDATE=1`, `menu-recorded`) and `recorded-knobs.json`
(`RP_MESEN_KNOBS_UPDATE=1`, `console-knobs`). Each was first recorded when its tests moved here from RetroPlug, and held
equal then to the record RetroPlug kept (each record's test names where).

## The parity tests

`test/parity` is RetroPlug's parity rig on the SDK (`rig.ts`, `group.ts`, `digest.ts`), with the groups that boot only
Mesen and their baselines in `test/parity/baseline`: every lane's hash, the MIDI out, the SRAM and the work RAM of each
case, compared exactly. `tools/ci.sh` runs the folder as a second invocation with `RETROPLUG_DETERMINISTIC=1` (the
cores power on in a fixed state; the CLI hands every file its parent's environment, so it cannot be set per file).
The baselines are one target's bytes (`linux-x64-gnu13`, gcc 13): elsewhere a case must agree with itself, and with
`RP_PARITY_REQUIRE_TARGET=1` (the linux-x64 CI leg, built with `CC=gcc-13 CXX=g++-13`) `tools/ci.sh` first refuses a
pack built by another compiler than the SDK's and every case must match its baseline. A mismatch is a real change to the
audio, never noise; an intentional one re-records the groups it moves, through `tools/ci.sh` so the pack's compiler
is held to the SDK's: `RP_PARITY_UPDATE=1 tools/ci.sh .retroplug-sdk build-ci` (add `RP_PARITY_ONLY=<case>` for one
case; this records every parity group it runs, and an unfiltered recording also runs each case alone in a child
process to prove it does not depend on the cases before it). The `gba` group needs nanoloop and skips without
`-- --resources <dir>` (`--allow-skip gba=2` in `tools/ci.sh`; a by-hand gba run or re-record passes the flag to
`retroplug-cli test`, and the alone-run children get it too).

## Cutting a release

A release is `.github/workflows/ci.yml` on a `v<version>` tag: bump `version` in `pack.json` and `package.json`, merge
to `main`, tag `v<version>` on `main` and push the tag. Every leg checks the tag against `pack.json`, builds with LTO
and the macOS leg must sign; the linux-arm64 leg is profiled (see PGO) and held to muOS's glibc 2.38
(`tools/check-glibc-floor.sh`); the `release` job then publishes `mesen-<version>-<platform>.rppack` for the four
platforms, with the licence, RetroPlug API level, SDK commit and SHA-256s in the notes. A manual run of `ci.yml` with
`dry_run` does all of it but the release, and uploads the renamed files as the `mesen-release-dry-run` artifact.

## Layout

- `package.json`, `pack.json`: the package and the pack manifest.
- `native/`: the `retroplug-mesen` library, its roles, the `rp.mesen.*` nodes, and `retroplug-mesen-test`.
- `ts/`: the app, UI and consoles halves.
- `examples/`: example scripts.
- `test/cli/`: the CLI tests (see The CLI tests); `test/parity/`: the parity rig, groups and baselines (see The parity
  tests); `test/roms/`: the ROMs they boot, with their licences.
- `deps/mesen/`: the core, at upstream `b9fa69d` with RetroPlug's marked edits (`RetroPlug:` comments).

## How it builds

Against RetroPlug's pack SDK, the only way it builds (RetroPlug's tree builds no pack):

- `tools/fetch-sdk.sh .retroplug-sdk` fetches the SDK `sdk.json` pins (a RetroPlug CI run's artifact; needs `gh`,
  signed in, and Node; to use a local RetroPlug build's SDK, set `RETROPLUG_SDK_ARCHIVE=<file>`), then
  `tools/ci.sh .retroplug-sdk build` typechecks `ts/`, `examples/` and `tools/pgo` against the SDK's contract
  declarations (`types/`, with the TypeScript the SDK installed), builds the pack at `build/packs/mesen/<version>/` with
  its `.rppack`, and runs `retroplug-mesen-test` and the CLI tests in `test/cli` on the SDK's `retroplug-cli`. It needs
  CMake 3.27+, Ninja and a C++20 compiler (on Windows, in the MSVC environment, with Git Bash). The local archive is a
  RetroPlug build's `build/sdk/retroplug-sdk-<platform>.tar.gz` (its `retroplug-sdk` target). On macOS, CI signs and
  notarizes the module (`tools/sign-pack.sh`) when the repo holds the six `MACOS_*` secrets; without them it builds an
  unsigned pack and says so in a notice.
- `package.json` names the `@retroplug/*` contracts the pack imports in `retroplug.requires` (`devRequires` for the
  tests); no package manager runs over them: the SDK's declarations stand in. After the fetch, `npm run typecheck`
  checks `ts/`, `examples/` and `tools/pgo` against them with the SDK's TypeScript (`tsconfig.json` extends
  `.retroplug-sdk/types/tsconfig.json`), as `tools/ci.sh` does, and an editor reads the same config.
- `tools/build-all-consoles.sh <sdk dir>` is the per-console compile-out proof: every console ON (Release, the pack's
  module must hold all four), and with `--off` every console OFF at -O0 (the archive must reference nothing it does not
  define). CI's linux-x64 leg runs `--off`; an upstream merge runs both (`AGENTS.md`).

## PGO

`RETROPLUG_PGO` (`off`, the default, `gen` or `use`; `native/CMakeLists.txt`, GCC only) profiles the Mesen core and
the pack's wrapper. `tools/pgo-build.sh <sdk dir> <build dir> [--roms <dir>]` runs every phase in one build
directory: a plain build timed, a `gen` build trained, a `use` build, and the `use` build timed again. The training is
`tools/pgo/train.ts`, a session on the SDK's `retroplug-cli` with the built pack as its one pack: the six BlipToaster
builds (`test/roms`) driven by MIDI under the handheld's knob set (`video: fast`, `triangle: hold`, twice the
weight) and the exact one, smsggdj on the Master System and the Game Gear playing a song, and every `.nes`, `.sms` and
`.gg` under `--roms` (local ROMs). A ROM there with its battery beside it (the same name with `.sav`, else `.srm`)
boots from that battery, is played with START, edited while it plays (cursor moves and A+Up) and edited with nothing
playing, and fails the run if START leaves it silent; one without a battery plays from power-on with no input. A
tracker the handheld runs belongs there with a song in its save, or the profile never sees its playback. The script
proves the switch (no profile counter left in the `use` module, and a hot object that recompiles differently with its
profile than without, under a fixed `-frandom-seed` so LTO's section names agree, the two profile-less compiles first
matching), then prints a
before/after speed table per scenario (`tools/pgo/report.mjs`) and fails on a scenario more than 3% slower or on any
scenario whose PCM moved: a profile changes speed only.

Only `ci.yml`'s linux-arm64 leg is profiled, on a tag or a dry run: it runs `tools/pgo-build.sh .retroplug-sdk build-ci`
and then `tools/ci.sh`, which tests and packs that `use` build. linux-x64 holds the exact-byte parity goldens and stays
unprofiled, as do macOS (Clang) and Windows (MSVC).

## The local cross path

The device dev loop builds the handheld's pack here, on an x86_64 Linux host, instead of waiting for CI:
`tools/cross-build.sh <linux-arm64 sdk dir> <build dir>` builds against a linux-arm64 SDK
(`tools/fetch-sdk.sh <dir> linux-arm64`, or `RETROPLUG_SDK_ARCHIVE` naming a RetroPlug cross build's archive) with
`cmake/toolchains/aarch64-cortex-a53.cmake` (Ubuntu's `g++-13-aarch64-linux-gnu` and `libc6-dev-arm64-cross`,
`-mcpu=cortex-a53`) and LTO on, and fails if the module needs a glibc above muOS's 2.38
(`tools/check-glibc-floor.sh`, which CI's linux-arm64 leg runs too). The pack is
`<build dir>/packs/mesen/<version>/`.

`tools/cross-build.sh ... --pgo [--roms <dir>]` runs `tools/pgo-build.sh`'s phases with the cross toolchain and LTO,
training the `gen` build on the SDK's aarch64 `retroplug-cli` under `qemu-aarch64-static` (`qemu-user-static`).
Emulated time is not the device's, so it skips the timed phases and holds the `use` build's PCM to the `gen` build's;
the device measures the speed. The CLI needs its shared libraries as arm64 builds (`readelf -d <sdk>/bin/retroplug-cli`
lists them): `QEMU_LD_PREFIX` names a root folder that holds them, assembled without adding arm64 to dpkg. On Ubuntu
24.04 the cross packages above already hold glibc, its loader, `libstdc++` and `libgcc_s` in
`/usr/aarch64-linux-gnu/lib`; the other two are the arm64 builds of `libffi8` and `libasound2t64`, at the versions
`apt-cache policy libffi8 libasound2t64` names. In a new empty folder, fetch both from the ports mirror and unpack
them into the root, then link the root's `lib` to the cross libc (last, so the unpacking writes nothing into it):
```
curl -fO http://ports.ubuntu.com/ubuntu-ports/pool/main/libf/libffi/libffi8_<version>_arm64.deb
curl -fO http://ports.ubuntu.com/ubuntu-ports/pool/main/a/alsa-lib/libasound2t64_<version>_arm64.deb
for d in *.deb; do dpkg-deb -x "$d" <root>; done
ln -s /usr/aarch64-linux-gnu/lib <root>/lib
```
`QEMU_LD_PREFIX=<root> qemu-aarch64-static <sdk>/bin/retroplug-cli --help` proves the root (it prints the CLI's
usage). `binfmt_misc` is not needed: the scripts name `qemu-aarch64-static` themselves.

## Known gaps

What RetroPlug tested of this pack until Mesen left it, with nothing here in its place yet. Each is work, not a rule:

- **The Reaper leg `n8-midi-timing`.** A NES's MIDI timing through the real VST3 in Reaper (BlipToaster on Mesen,
  with the author of its project), which RetroPlug ran until Mesen left it. This repo has no DAW harness, and the SDK
  ships no plugin binary or Reaper harness yet: RetroPlug's spec/07 entry "A DAW harness in the SDK" is that work, and
  once it lands the leg returns here (its scripts and fixtures are in RetroPlug's history at `e337fdcac`). RetroPlug's
  `reaper:mgb-midi-timing` and its LSDj legs still hold the shell's own DAW timing.
- **`nes-bench`.** The per-block cost and JS allocation of a NES core with its `rp.n8.midi-to-fifo` node under a MIDI
  workload. It means something only on a `RETROPLUG_PROFILE` host, which the SDK does not ship; RetroPlug still holds
  the node's own cost (`ScriptBench.test.cpp`).
- **Storages and boot settings.** A CLI session cannot read a system's storages or a node's boot settings, so "a
  non-string `sdRoot` boots at the scratch card" and the Game Gear's `gameGear` node setting (and its absence on every
  other node) are asserted only indirectly, through the picture a core publishes.
- **A hung core.** The test harness has no per-test timeout, so it cannot interrupt a hung core: a regression of the
  NTSC-J hang would stall CI rather than fail it.

## Where it came from

Cut from RetroPlug's `feature/modularize`, with its history. Each commit carries a `RetroPlug-commit:` trailer naming
the RetroPlug commit it was cut from. See `AGENTS.md` for the rules that apply to changes here.
