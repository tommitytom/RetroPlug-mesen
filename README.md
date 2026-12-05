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
with `-- --resources <dir>` (`test/cli/resources.ts`) and skips without it.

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
from the copy, since a rebuild flushes into the sibling. The roles of RetroPlug's part 6 packages (`sms-sync`,
`bliptoaster`, `nes-n8-midi`) come from the SDK's CLI, not from this repo.

## Layout

- `package.json`, `pack.json`: the package and the pack manifest.
- `native/`: the `retroplug-mesen` library, its roles, the `rp.mesen.*` nodes, and `retroplug-mesen-test`.
- `ts/`: the app, UI and consoles halves.
- `examples/`: example scripts.
- `test/cli/`: the CLI tests (see The CLI tests); `test/roms/`: the ROMs they boot, with their licences.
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
