# Agent guide: RetroPlug's Mesen pack

Rules only. How the pack loads, the hosts and the test tiers are RetroPlug's docs
(https://github.com/tommitytom/RetroPlug, `spec/`). This repo builds and tests against RetroPlug's pack SDK alone
(README, How it builds): RetroPlug's tree names no pack, and the one tie between the two is this pack's entry in
retroplug-packs (`packs/mesen.json`).

## Workflow

- **Don't push or open PRs without an explicit ask**, and commits carry no `Co-Authored-By` trailer and no attribution.
- **RetroPlug builds and tests no pack**: a change lands on a branch here and merges to `main` once `tools/ci.sh` is
  green against the SDK `sdk.json` pins; retroplug-packs' `packs-ci` runs `tools/ci.sh` against the SDK of a chosen
  RetroPlug commit, which is how a RetroPlug change that breaks this pack is caught.
- **A commit that breaks the pack contract is RetroPlug's to version** (`RP_API_LEVEL`); the pack follows it.
- **`sdk.json` pins the RetroPlug commit whose CI built the SDK this repo builds against**: bump it deliberately, as a
  submodule pointer is, and only to a commit with a green `build.yml` run (its artifacts last 90 days; an expired pin is
  re-run there or bumped). `tools/ci.sh` is what CI runs; run it before pushing.

## The core (`deps/mesen`)

- **It is SourMesen/Mesen2 at `b9fa69d`, trimmed to Core, Lua, SevenZip and Utilities, with no `.git` of its own.**
  `deps/mesen/CMakeLists.txt` is ours; everything else is upstream's.
- **Every edit to an upstream file carries a `RetroPlug:` comment** (`//`, or `/* */` where the file is C-style);
  `grep -rl RetroPlug: deps/mesen` lists them, plus `deps/mesen/CMakeLists.txt`, which is ours; the edits to upstream
  files are the rest.
- **An upstream merge re-applies the marked edits over the new snapshot, then runs both modes of
  `tools/build-all-consoles.sh`**: the default ON mode builds every console, and
  `--off` catches a `#if MESEN_ENABLE_*` guard the merge dropped, which a Release link would otherwise fold away.
- **The consoles RetroPlug never runs are compiled out** (`MESEN_ENABLE_SNES` (with the Game Boy), `-PCE`, `-WS`, OFF
  by default in `native/CMakeLists.txt`). A call site into a dropped console is guarded `#if MESEN_ENABLE_*` with a
  `// RetroPlug:` marker.
- **LTO (`RETROPLUG_MESEN_LTO`) stays off in the dev loop and on in a release's pack build**: it makes every link of
  the static library re-run codegen over its objects.

## The package

- **The native half is the pack's alone**: RetroPlug links Mesen into no binary and loads the pack at run time.
- **No heap ownership crosses the pack's boundary**: a virtual the pack implements returns no owning type and takes one
  only by const reference (RetroPlug's `[packs-boundary]` tests hold it).
- **The six `MACOS_*` signing secrets are the user's, set in this repo's settings, and never echoed**: the macOS CI
  leg signs and notarizes the module through `tools/sign-pack.sh` only when they are present, and builds an unsigned
  pack (with a notice) when they are not.
- **Comments never say "step N" or "Task N"**, wrap at 120 columns, and never use the em dash character.

## The tests

- **`test/cli` is flat and holds the helpers beside the tests** (`fixtures.ts`, `resources.ts`, `rig.ts`,
  `console-cases.ts`): `retroplug-cli test` strips only the folder's own files, so a relative import is `./name.js` and
  a helper never lives in a subfolder.
- **A test imports only the SDK** (`retroplug-cli`, `pack:mesen/*`): no `@retroplug/*`, no path into RetroPlug's tree.
- **A battery cart is booted from a copy in `configDir()`** with its `.sav`, and every system a case builds is removed
  once its state is read.
- **A record in `test/cli` (`recorded-*.json`) moves only through its test's update variable, and the diff is read**:
  a row that moves is a change in what the shell does with this pack, never noise (README, The CLI tests).
- **A skip fails CI** (`--fail-on-skip`): a case gated on a ROM no public repo carries calls `skip()` through
  `resourcesDir()`, and `tools/ci.sh` names its file in `--allow-skip <file>=<n>` (README, The CLI tests).
- **A parity mismatch is a real change to the audio, never noise.** `test/parity` runs as its own invocation,
  `RETROPLUG_DETERMINISTIC=1 retroplug-cli --pack <pack> test test/parity` (`tools/ci.sh`'s second `cli_test`; the
  variable is the whole invocation's, because the CLI hands every file its parent's environment). The goldens are
  `linux-x64-gnu13`'s bytes (gcc 13): elsewhere a case must agree with itself. Under `RP_PARITY_REQUIRE_TARGET=1` (this
  repo's linux-x64 CI leg, and retroplug-packs' `packs-ci`) or `RP_PARITY_UPDATE=1`, `tools/ci.sh` first refuses
  a pack whose compiler (`compiler.txt`) differs from the SDK's (`retroplug-sdk.json`'s `compiler`) by ID or major
  version, and under the first every case must then match its baseline on target.
- **A change of this repo's own that moves a golden re-records the groups it moves in the same commit**, through
  `tools/ci.sh` (`RP_PARITY_UPDATE=1`, `RP_PARITY_ONLY=<case>` for one case; README, The parity tests).
- **A RetroPlug change that moves a golden here** is re-recorded on a branch of this repo against the SDK built from
  that RetroPlug change (`RETROPLUG_SDK_ARCHIVE` names a local build's archive); once that RetroPlug commit's
  `build.yml` run is green, the branch bumps `sdk.json` to it, retroplug-packs' `packs-ci` run against it is green, and
  the branch merges to `main`. `main` never holds a golden no green RetroPlug run has proved.
- **The goldens ride Mesen alone**: the SDK's CLI links no cart (RetroPlug's part 6). A cart repo's goldens ride this
  pack, so a change here that moves audio is re-recorded there too.
