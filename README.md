# RetroPlug Mesen pack

RetroPlug's Mesen pack: the NES, GBA, SMS and Game Gear consoles, emulated by a vendored copy of
[SourMesen/Mesen2](https://github.com/SourMesen/Mesen2) (currently at upstream `b9fa69d`, with RetroPlug's marked
edits). It is one package of [RetroPlug](https://github.com/tommitytom/RetroPlug), loaded at run time as a downloadable
pack.

## Licence

`GPL-3.0-only` (see `LICENSE`). `deps/mesen/LICENSE` is the core's own, upstream's.

## Test ROMs

`test/roms/` holds the ROMs the CLI tests boot, each under its own licence, not this repo's `GPL-3.0-only`:

- `bliptoaster*.nes` and `bliptoaster.dbg` (the hand-written label file the pinned addresses come from) are
  BlipToaster's, MIT: `test/roms/LICENSE-bliptoaster`.
- `smsggdj_v0_45.sms`, `.gg` and `.sav` are smsggdj's, MIT: `test/roms/LICENSE-smsggdj`.

Each is byte-identical to RetroPlug's `resources/roms/` copy.

A case that needs a ROM no public repo may carry (nanoloop, risa builds) reads it from the folder a by-hand run names
with `-- --resources <dir>` (`test/cli/resources.ts`) and skips without it; `tools/ci.sh` allows exactly those skips.

## Layout

- `package.json`, `pack.json`: the package and the pack manifest.
- `native/`: the `retroplug-mesen` library, its roles, the `rp.mesen.*` nodes, and `retroplug-mesen-test`.
- `ts/`: the app, UI and consoles halves.
- `examples/`: example scripts.
- `deps/mesen/`: the core, at upstream `b9fa69d` with RetroPlug's marked edits (`RetroPlug:` comments).

## How it builds

- **On its own**, against RetroPlug's pack SDK: `tools/fetch-sdk.sh .retroplug-sdk` fetches the SDK `sdk.json` pins
  (a RetroPlug CI run's artifact; needs `gh`, signed in, and Node; until `sdk.json` exists, or to use a local RetroPlug
  build's SDK, set `RETROPLUG_SDK_ARCHIVE=<file>`), then `tools/ci.sh .retroplug-sdk build` builds the
  pack at `build/packs/mesen/<version>/` with its `.rppack`, and runs `retroplug-mesen-test` and the CLI tests in
  `test/cli` on the SDK's `retroplug-cli`. It needs CMake 3.27+, Ninja and a C++20 compiler (on Windows, in the MSVC
  environment, with Git Bash). The local archive is a RetroPlug build's `build/sdk/retroplug-sdk-<platform>.tar.gz` (its
  `retroplug-sdk` target).
- **Inside a RetroPlug checkout**, which mounts this repo at `packages/mesen`: RetroPlug's own build makes the pack at
  `build/packs/mesen/<version>/` and stages it beside the dev binaries; follow the
  [Building section of RetroPlug's README](https://github.com/tommitytom/RetroPlug#building). This repo's `workspace:*`
  dependencies resolve only there; the build on its own runs no package manager over them.

## Where it came from

Cut from RetroPlug's `feature/modularize`, with its history. Each commit carries a `RetroPlug-commit:` trailer naming
the RetroPlug commit it was cut from. See `AGENTS.md` for the rules that apply to changes here.
