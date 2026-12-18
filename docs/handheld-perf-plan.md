# Mesen handheld performance (0.4.0) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Re-land the NES half of RetroPlug's unmerged `feature/handheld-perf-modular` here, as Mesen 0.4.0 at RetroPlug
API level 7: the exact speed-ups (lazy MMC5 audio, sparse mixer clear, fast savestate zlib), the fast NES PPU and the
triangle hold behind two `auto` speed knobs (`video`, `triangle`), PGO on the linux-arm64 release leg, and a local
cross path (PGO + LTO) for the Anbernic handheld, as `docs/handheld-perf-design.md` specifies.

**Architecture:** Core edits land in `deps/mesen` (every one marked `RetroPlug:`), ported hunk by hunk from the old
branch's final state, whose core files were byte-identical to this repo's before the edits; wrapper edits land in
`native/src/system/mesen`; the knobs are `mesen` role fields declared as API 7 `speedKnobs` in the NES descriptor, so
the host resolves `auto`. B runs on the pinned API 6 SDK, then the repo switches to a local API 7 SDK archive built in
`/workspaces/handheld-port`; C and E need it. PGO is a `RETROPLUG_PGO` cache option on the `mesen` and
`retroplug-mesen` targets, driven by `tools/pgo-build.sh`, whose training is a bundled session on the SDK's
`retroplug-cli`.

**Tech Stack:** C++ (Mesen2 core, GCC 13), CMake + Ninja against the RetroPlug pack SDK, Catch2
(`retroplug-mesen-test`), TypeScript tests on the SDK's `retroplug-cli` (`test/cli`, `test/parity`), zod, bash, node
(esbuild from the SDK), qemu-user for the aarch64 training run.

---

## Conventions (hand this section to the implementer with every task)

Repo: `/workspaces/RetroPlug-mesen`, branch `feature/handheld-perf`. Old branch to port from: worktree
`/workspaces/handheld-perf` (read it with `git -C /workspaces/handheld-perf show <sha>:<path>` and
`git -C /workspaces/handheld-perf diff <a> <b> -- <path>`; never write to it). Old paths map to this repo as:
`deps/mesen/...` -> `deps/mesen/...` (same), `packages/mesen/native/...` -> `native/...`, `packages/mesen/ts/...` ->
`ts/...`, `packages/mesen/ts/test/ui.test.ts` -> `test/cli/ui.test.ts`, `resources/roms/...` -> `test/roms/...`.

Standing rules (from `/workspaces/handheld-port/.superpowers/handheld-port/constraints.md` and this repo's
`AGENTS.md`; they bind every task):

- Every edit to a tracked file uses the Edit or Write tool. Never `sed -i`, `awk`, `perl -pi`, `tee`, `git apply`,
  `patch` or a shell redirect into a tracked file. Shell tools only READ (diffs, greps, the checks below).
- Never Python. Shell, node and `retroplug-cli` only.
- No em dash character anywhere (code, comments, docs, commit messages). Comments say what the code does, never
  "step N", "Task N", "phase N of the plan", and never name this plan. Wrap at 120 columns.
- Every edit to an upstream file under `deps/mesen` carries a comment with the literal text `RetroPlug:` (`//`, or
  `/* */` in a C-style file). The old branch's markers are often spelled `//RetroPlug (fast video): text` or
  `// RetroPlug (lazy MMC5)`; rewrite each as `//RetroPlug: fast video: text` / `// RetroPlug: lazy MMC5` (drop the
  parentheses, keep the words). An added line with no comment of its own gets a trailing `//RetroPlug: <topic>`.
- Commits: plain message as given, no `Co-Authored-By` and no attribution of any kind. Stage files by name (never
  `git add -A` or `git add .`). Never bare `git stash`, never `git reset --hard`, never push. Do not touch `sdk.json`
  (the controller bumps it), and never bump a submodule pointer.
- Never `rm -rf build` (or any build dir): investigate a CMake problem instead. Always build with `-j$(nproc)`.
- Scratch files go under `/workspaces/RetroPlug-mesen/.superpowers/handheld-perf/` (create it). `.superpowers/` is NOT
  in this repo's `.gitignore`: never stage anything under it.
- A "passes" claim needs an exit-zero run you saw. Long runs (`tools/ci.sh`, builds) go through Bash with
  `run_in_background` and a notification, never `nohup ... &`.
- Comments that cite the design cite this repo's `docs/handheld-perf-design.md` and its sections: 2 (B), 3.1 (the
  knobs), 3.2 (plumbing, allowlist), 3.3 (the fast PPU), 3.4 (triangle hold), 4 (PGO), 5 (cross path). The old
  branch's "section 4.x" references map to these.

Commands (run from `/workspaces/RetroPlug-mesen`; each is one self-contained Bash call):

- Full gate, as CI's linux-x64 leg runs it (about 10 to 20 minutes, run in the background):
  `CC=gcc-13 CXX=g++-13 RP_PARITY_REQUIRE_TARGET=1 tools/ci.sh .retroplug-sdk build`
  Expected last line: `ci: passed (linux-x64)`. It also (re)configures `build/`; run it once if
  `build/CMakeCache.txt` is missing.
- Rebuild the pack and the test binary: `cmake --build build --target retroplug-mesen-pack retroplug-mesen-test -j$(nproc)`
- One Catch2 tag or case: `build/bin/retroplug-mesen-test "[speed-knobs]"` (a case name in quotes works too; tags
  joined with `,` are OR).
- One `test/cli` file (name filter = part of the file name, e.g. `ui`, `menu-recorded`):
  `H=$PWD/build/cli-one; RETROPLUG_NO_BUNDLED_PACKS=1 RETROPLUG_PACKS_DIR=$H/packs RETROPLUG_PACKS_CACHE_DIR=$H/packs-cache RETROPLUG_USER_CONFIG_DIR=$H/config .retroplug-sdk/bin/retroplug-cli --pack build/packs/mesen/$(node -p 'require("./pack.json").version') test test/cli <filter> --out $H/out --fail-on-skip`
- One `test/parity` file: the same with `RETROPLUG_DETERMINISTIC=1 RP_PARITY_REQUIRE_TARGET=1` in front and
  `test test/parity <filter> --out $H/parity`.
- Records (`test/cli/recorded-*.json`) move only through their test's update variable, and the diff is read:
  `RP_MESEN_MENU_UPDATE=1` + filter `menu-recorded`; `RP_MESEN_KNOBS_UPDATE=1` + filter `console-knobs`;
  `RP_MESEN_CONSOLES_UPDATE=1` + filter `console-tables`.
- Marker check (prints every hunk of this branch's core edits that carries no `RetroPlug:`; expected: no output; a
  pure deletion right after a marked hunk passes):
  ```
  git diff -U0 c6ea66f -- deps/mesen/Core | awk 'function chk(){if(h=="")return;ok=m||(hd==0&&pm&&hc-pe<=3);if(!ok)print hf" "h;pm=ok;pe=hc+hd;h=""} /^\+\+\+ /{chk();f=$2;pe=-100;pm=0;next} /^@@/{chk();split($3,n,",");hc=substr(n[1],2)+0;hd=(n[2]==""?1:n[2]+0);h=$0;hf=f;m=0;next} /^\+.*RetroPlug:/{m=1} END{chk()}'
  ```
- Code-equivalence check against the old branch (comments and trailing blanks stripped, blank lines ignored; prints
  `same` or `DIFFERS` per file):
  ```
  s(){ sed -e 's://.*$::' -e 's/[[:space:]]*$//' "$@"; }; for f in <files>; do if diff -B <(git -C /workspaces/handheld-perf show <sha>:$f | s) <(s $f) >/dev/null; then echo "same $f"; else echo "DIFFERS $f"; fi; done
  ```

---

## Task 0: Preflight (no commit)

**Files:** none.

- [ ] **Step 1: Check the branch and the SDK.**
  Run: `cd /workspaces/RetroPlug-mesen && git log --oneline -1 && git status --short && node -p 'const a=require("./.retroplug-sdk/retroplug-sdk.json"),b=require("./sdk.json"); (a.commit===b.commit?"pinned":"MISMATCH")+" api "+a.apiLevel+" "+a.compiler'`
  Expected: HEAD at `dc58a49` or a later commit of this plan, nothing but `.superpowers/` untracked, and
  `pinned api 6 GNU 13.3.0`. If the SDK folder is missing or says MISMATCH, fetch the pinned one:
  `tools/fetch-sdk.sh .retroplug-sdk` (needs `gh` signed in and Node; it prints `fetch-sdk: retroplug-sdk-linux-x64 at RetroPlug 6659c72...`).
- [ ] **Step 2: Baseline gate.** Run the full gate (Conventions) in the background. Expected: `ci: passed (linux-x64)`
  and `cat build/compiler.txt` prints `GNU 13.3.0`. If it fails before any change, stop and report: the plan assumes a
  green start.

---

## Section B: the exact speed-ups (pinned API 6 SDK)

### Task B1: The MMC5 golden

Design 2.1 asks for the golden before any core change. It lives in `test/parity`, not `test/cli`: only the parity
invocation powers cores on in a fixed state (`RETROPLUG_DETERMINISTIC`), and a Mesen NES powers on with random RAM
otherwise. It is a parity group, so its baseline is recorded and checked by the rig's own machinery (`group.ts`).

**Files:**
- Create: `test/parity/mmc5-golden.test.ts`
- Create (recorded): `test/parity/baseline/mmc5-golden.json`

- [ ] **Step 1: Write the group.** Create `test/parity/mmc5-golden.test.ts` with exactly:

```ts
// The MMC5 golden: BlipToaster's MMC5 build, both MMC5 pulses beside the 2A03, under a MIDI pattern built to exercise
// what a lazily clocked MMC5 replays (both pulses, a stretch where the chip is silent and the 2A03 plays alone, notes
// landing at odd milliseconds so they start mid-stretch, overlaps, short and long notes) and a savestate round trip
// taken with both pulses sounding. Its baseline was recorded on Mesen 0.3.2's per-cycle MMC5, so it holds any later
// MMC5 clocking to the cycle-by-cycle chip sample for sample. Reading the chip's state before the round trip is part
// of the case: an observation that catches a lazy chip up must change nothing.
//
// Among the parity files because the renders compared must start from cores in the same state: tools/ci.sh powers
// cores on in a fixed one for this folder (RETROPLUG_DETERMINISTIC).
import { runGroup, type ParityCase } from "./group.js";
import { even, type Rig } from "./rig.js";
import { BOOT_MS, frames, ROMS } from "./scenes.js";

const SR = 48000;
const BLOCK = 512;
const PLAY_MS = 2200;

// BlipToaster's MIDI channels, zero-based: 1 is the 2A03's first pulse, 6 and 7 the MMC5's two pulses.
const PULSE_2A03 = 0;
const MMC5_PULSE1 = 5;
const MMC5_PULSE2 = 6;

type Midi = { at: number; bytes: number[] };
const at = (ms: number): number => frames(SR, ms);
const noteOn = (ms: number, ch: number, key: number, velocity: number): Midi => ({
  at: at(ms),
  bytes: [0x90 | ch, key, velocity],
});
const noteOff = (ms: number, ch: number, key: number): Midi => ({ at: at(ms), bytes: [0x80 | ch, key, 0] });
const note = (ms: number, ch: number, key: number, velocity: number, durationMs: number): Midi[] => [
  noteOn(ms, ch, key, velocity),
  noteOff(ms + durationMs, ch, key),
];

// The two notes still held when a segment ends, so the savestate after the first segment is taken mid-note.
const HELD: [number, number][] = [
  [MMC5_PULSE1, 36],
  [MMC5_PULSE2, 43],
];

/** About two seconds: full volume on the three channels, then overlaps, a 250 ms stretch with the MMC5 silent
 *  (380..630 ms, the 2A03 note alone), notes at odd milliseconds, and the two HELD notes from 1990 ms on, which the
 *  segment ends inside. `release` first lets go of the notes the previous segment left held. */
function pattern(release: boolean): Midi[] {
  const events: Midi[] = [];
  if (release) for (const [ch, key] of HELD) events.push(noteOff(0, ch, key));
  for (const ch of [PULSE_2A03, MMC5_PULSE1, MMC5_PULSE2]) events.push({ at: 0, bytes: [0xb0 | ch, 7, 127] });
  events.push(...note(50, MMC5_PULSE1, 60, 100, 300));
  events.push(...note(200, MMC5_PULSE2, 67, 80, 180));
  events.push(...note(420, PULSE_2A03, 48, 110, 200));
  events.push(...note(631, MMC5_PULSE1, 72, 60, 120));
  events.push(...note(1037, MMC5_PULSE2, 55, 127, 333));
  events.push(...note(1101, MMC5_PULSE1, 79, 100, 90));
  events.push(...note(1500, MMC5_PULSE1, 41, 90, 400));
  events.push(...note(1513, MMC5_PULSE2, 46, 90, 380));
  events.push(noteOn(1990, HELD[0][0], HELD[0][1], 90), noteOn(2003, HELD[1][0], HELD[1][1], 90));
  return events;
}

/** Before the round trip: read the chip (a lazy one catches up here), require both pulses sounding, then boot a copy
 *  from the savestate the core published and remove the original, so the next segment plays the restored chip. */
function roundTrip(rig: Rig): void {
  const id = rig.id(0);
  const chip = rig.session.backend.getExpansionAudioState(id);
  if (chip.chip !== "mmc5") throw new Error(`expected the MMC5's chip, got "${chip.chip}"`);
  if (!(chip.channels[0].volume > 0 && chip.channels[1].volume > 0))
    throw new Error(`both MMC5 pulses should sound at the savestate (volumes ${chip.channels.map((c) => c.volume).join(", ")})`);
  const copy = rig.project.systems.duplicateSystem(id);
  if (copy == null) throw new Error("duplicateSystem refused: the core published no savestate");
  if (!rig.project.systems.removeSystem(id)) throw new Error("removeSystem refused the original");
}

const blocks = (ms: number): number[] => even(frames(SR, ms), BLOCK);

const cases: ParityCase[] = [
  {
    name: "mmc5-midi-savestate",
    sampleRate: SR,
    outputs: 2,
    audible: [0, 1],
    setup: (rig) => void rig.add(ROMS.mmc5),
    segments: [
      { blocks: blocks(BOOT_MS) },
      { blocks: blocks(PLAY_MS), midi: pattern(false), after: roundTrip },
      { blocks: blocks(PLAY_MS), midi: pattern(true) },
    ],
  },
];

runGroup("mmc5-golden", cases, import.meta.url);
```

- [ ] **Step 2: Run it with no baseline; it must fail.** Rebuild (Conventions), then run the one-parity-file command
  with filter `mmc5-golden`. Expected: FAIL, `no baseline entry: record it with RP_PARITY_UPDATE=1`.
- [ ] **Step 3: Record it on the per-cycle MMC5, through `tools/ci.sh`** (so the pack's compiler is held to the
  SDK's): `CC=gcc-13 CXX=g++-13 RP_PARITY_UPDATE=1 RP_PARITY_ONLY=mmc5-midi-savestate tools/ci.sh .retroplug-sdk build`
  in the background. Expected: `ci: passed (linux-x64)`; `git status --short test/` shows only
  `?? test/parity/mmc5-golden.test.ts` and `?? test/parity/baseline/mmc5-golden.json`. Read the JSON: `"target":
  "linux-x64-gnu13"`, one case, three segments, and the second and third segments' lane rms values are not `"0"`.
- [ ] **Step 4: It passes, twice.** Run the one-parity-file command with filter `mmc5-golden` two times. Expected:
  both PASS (a deterministic case agrees with itself and its baseline).
- [ ] **Step 5: Commit.**
  `git add test/parity/mmc5-golden.test.ts test/parity/baseline/mmc5-golden.json && git commit -m "test(parity): pin MMC5 + 2A03 PCM under MIDI and a savestate round trip"`

### Task B2: The NES mixer clears only the slots it wrote

Behaviour-preserving (design 2.2): no new test. The guards are the MMC5 golden, every parity group and the CLI tests.

**Files:**
- Modify: `deps/mesen/Core/NES/NesSoundMixer.cpp` (`NesSoundMixer::EndFrame`)

- [ ] **Step 1: Clear each slot as the stamp loop consumes it.** In `NesSoundMixer::EndFrame`, Edit:

old:
```cpp
		for(uint32_t j = 0; j < MaxChannelCount; j++) {
			_currentOutput[j] += _channelOutput[j][stamp];
		}
```
new:
```cpp
		for(uint32_t j = 0; j < MaxChannelCount; j++) {
			_currentOutput[j] += _channelOutput[j][stamp];
			//RetroPlug: clear the slot as it is consumed. Every write goes through AddDelta, which stamps its cycle,
			//so the de-duplicated stamps name every slot written this window and nothing else needs clearing.
			_channelOutput[j][stamp] = 0;
		}
```
- [ ] **Step 2: Drop the window memset.** At the end of the same function, replace the three-line comment that
  starts `//Reset everything. Only the dirtied columns [0, time] were written` (it holds a non-ASCII dash: select it
  by reading the file, lines just above `_timestamps.clear();` in `EndFrame`), the `_timestamps.clear();` line, the
  `uint32_t clearLen = ...` line and the three-line `for` loop that memsets `_channelOutput[j]`, with:
```cpp
	//RetroPlug: the stamp loop above already zeroed every slot written this window, so only the stamps reset.
	_timestamps.clear();
```
  so the function ends `_timestamps.clear();` then `}`.
- [ ] **Step 3: Check the port.** Code-equivalence check (Conventions) with sha `fb8c13c34` and file
  `deps/mesen/Core/NES/NesSoundMixer.cpp`. Expected: `same`. Marker check: no output.
- [ ] **Step 4: Gate.** Full gate (Conventions). Expected: `ci: passed (linux-x64)`, `git status --short test/`
  clean (no baseline moved).
- [ ] **Step 5: Commit.**
  `git add deps/mesen/Core/NES/NesSoundMixer.cpp && git commit -m "perf(mesen): the NES mixer clears only the slots it wrote"`

### Task B3: The savestate screenshot at zlib's fastest level

Behaviour-preserving: every level decodes the same, so old states still load (`app-mesen-persistence`,
`construct-edit` and the MMC5 golden's round trip load states). No new test.

**Files:**
- Modify: `deps/mesen/Core/Shared/SaveStateManager.cpp` (`SaveStateManager::SaveVideoData`)

- [ ] **Step 1: Edit.**

old:
```cpp
	compress2(compressedData.data(), &compressedSize, (const unsigned char*)frame.FrameBuffer, frame.FrameBufferSize, MZ_DEFAULT_LEVEL);
```
new:
```cpp
	//RetroPlug: fastest level. A state is captured on the audio thread every half second (the snapshot the
	//UI saves from), and this screenshot is the one part of it that is not a plain copy: default-level zlib
	//on the 122 KB PPU buffer was a multi-millisecond stall on a Cortex-A53. Every level decodes the same way.
	compress2(compressedData.data(), &compressedSize, (const unsigned char*)frame.FrameBuffer, frame.FrameBufferSize, MZ_BEST_SPEED);
```
- [ ] **Step 2: Check.** Code-equivalence check with sha `bc24a697e`, file `deps/mesen/Core/Shared/SaveStateManager.cpp`:
  `same`. Marker check: no output.
- [ ] **Step 3: Gate.** Full gate. Expected: `ci: passed (linux-x64)`, `git status --short test/` clean.
- [ ] **Step 4: Commit.**
  `git add deps/mesen/Core/Shared/SaveStateManager.cpp && git commit -m "perf(mesen): compress the savestate screenshot at zlib's fastest level"`

### Task B4: Lazy MMC5 audio

Design 2.2. The MMC5 pulses stop running every CPU cycle: the chip remembers the first APU cycle it has not replayed
and replays `[_nextStamp, now)` on any observation (register access, `GetState`, the debugger's state entries,
`Serialize`, the APU's frame end and reset), skipping event-free stretches and advancing silent pulses in closed form.
This is the old branch's 44752b0ae plus its review fix bd9bb6f35, with the markers made `RetroPlug:`.

**Files:**
- Modify: `deps/mesen/Core/NES/APU/NesApu.cpp`, `deps/mesen/Core/NES/APU/NesApu.h`, `deps/mesen/Core/NES/BaseMapper.h`,
  `deps/mesen/Core/NES/Mappers/Audio/Mmc5Audio.h`, `deps/mesen/Core/NES/Mappers/Nintendo/MMC5.h`,
  `deps/mesen/Core/NES/NesConsole.cpp`

- [ ] **Step 1: The guard is already red-capable.** The MMC5 golden (B1) pins the per-cycle chip's output and reads
  its state mid-song; any replay error moves it. Confirm it passes now (one-parity-file command, filter `mmc5-golden`).
- [ ] **Step 2: `NesApu.h`.** After `void SetApuStatus(bool enabled);` add:
```cpp
	// RetroPlug: stamp an expansion-audio delta at an earlier cycle of the current APU frame (a lazily clocked chip
	// replaying), and the frame-relative cycle the next CPU cycle will be stamped at.
	void AddExpansionAudioDeltaAt(AudioChannel channel, uint32_t time, int16_t delta);
	uint32_t GetCurrentCycle() { return _currentCycle; }
```
- [ ] **Step 3: `NesApu.cpp`.** Five Edits:
  1. After `#include "NES/APU/NesApu.h"` add `#include "NES/BaseMapper.h" //RetroPlug: lazy MMC5, the APU catches the cartridge's expansion chip up`.
  2. In `NesApu::SetRegion`, after the line `//Finish the current apu frame before switching model` add:
```cpp
	//RetroPlug: a lazily clocked expansion chip finishes its pending cycles at the old region's clock rate too.
	if(BaseMapper* mapper = _console->GetMapper()) mapper->FlushExpansionAudio();
```
  3. In `NesApu::EndFrame`, before `_dmc->ProcessClock();` add:
```cpp
	// RetroPlug: a lazily clocked expansion chip lands its pending deltas before the mixer takes the frame.
	_console->GetMapper()->FlushExpansionAudio();
```
     and at its end, after `_previousCycle = 0;` (the one in `EndFrame`, just before `void NesApu::ProcessCpuClock()`),
     add `_console->GetMapper()->ExpansionAudioFrameEnd(); //RetroPlug: lazy MMC5, its stamps restart with the APU frame`.
  4. In `NesApu::Reset`, make the start of the body:
```cpp
	// RetroPlug: the cycles a lazily clocked expansion chip has not replayed yet happened before this reset; the
	// per-cycle path would have run them already.
	BaseMapper* mapper = _console->GetMapper();
	if(mapper) mapper->FlushExpansionAudio();
	_apuEnabled = true;
	_currentCycle = 0;
	_previousCycle = 0;
	if(mapper) mapper->ExpansionAudioFrameEnd(); //RetroPlug: lazy MMC5, its stamps restart at cycle 0
```
     (the three middle lines are the existing ones; keep the rest of `Reset` as it is).
  5. After the closing `}` of `NesApu::AddExpansionAudioDelta` (its body is `_mixer->AddDelta(channel, _currentCycle, delta);`) add:
```cpp

//RetroPlug: lazy MMC5, a delta stamped at an earlier cycle of the current APU frame.
void NesApu::AddExpansionAudioDeltaAt(AudioChannel channel, uint32_t time, int16_t delta)
{
	_mixer->AddDelta(channel, time, delta);
}
```
- [ ] **Step 4: `BaseMapper.h`.** After `virtual void ProcessCpuClock();` (under `HasCpuClockHook`) add:
```cpp
	// RetroPlug: an expansion audio chip clocked lazily (MMC5) replays its pending CPU cycles on FlushExpansionAudio,
	// and restarts its stamps when the APU starts a new frame (ExpansionAudioFrameEnd). No-ops for every other mapper.
	virtual void FlushExpansionAudio() {}
	virtual void ExpansionAudioFrameEnd() {}
```
- [ ] **Step 5: `Mmc5Audio.h`, the square.** In `class Mmc5Square`, before `void RunChannel()` add:
```cpp
	//RetroPlug: lazy MMC5: cycles until RunChannel's next expiry, and a bulk countdown that stops short of it.
	uint16_t CyclesToExpiry() { return _timer.GetTimer(); }
	void SkipCycles(uint16_t n) { _timer.SetTimer(_timer.GetTimer() - n); }

	//A channel whose level is 0 and stays 0 (volume 0) still walks its duty sequencer on every expiry, but no expiry
	//can change its output, so n cycles of it are computed rather than stepped.
	bool IsSilent() { return _currentOutput == 0 && _envelope.GetVolume() == 0; }
	void AdvanceSilent(uint32_t n)
	{
		const uint32_t timer = _timer.GetTimer();
		const uint32_t period = _timer.GetPeriod();
		if(n <= timer) {
			_timer.SetTimer((uint16_t)(timer - n));
			return;
		}
		const uint32_t m = n - (timer + 1);  //cycles left after the first expiry
		const uint32_t expiries = 1 + m / (period + 1);
		_dutyPos = (_dutyPos - expiries) & 0x07;
		_timer.SetTimer((uint16_t)(period - m % (period + 1)));
	}

```
- [ ] **Step 6: `Mmc5Audio.h`, the chip.** In `class Mmc5Audio`:
  1. After `uint8_t _pcmOutput = 0;` (in `private:`) add:
```cpp

	//RetroPlug: lazy MMC5: the first APU cycle of the current frame not yet replayed.
	uint32_t _nextStamp = 0;
```
  2. Replace the text from `void Serialize(Serializer& s) override` down to and including the first statement of
     `ClockAudio`'s body (`_audioCounter--;`) with the following; the rest of the old `ClockAudio` body (from
     `_square1.RunChannel();` on) becomes `ClockOne`'s body, unchanged but for the delta call in item 3:
```cpp
	void Serialize(Serializer& s) override
	{
		//RetroPlug: the chip catches up first, saving or loading: a saved state holds the chip as of now, and on a
		//load the old chip's pending cycles still happened (the per-cycle chip had already sent their deltas). After
		//a load the console has already restored the APU (NesConsole::Serialize restores it before the mapper), so
		//the replay point re-anchors to the APU's cycle: nothing before it is pending for the loaded chip.
		Flush();
		BaseExpansionAudio::Serialize(s);

		SV(_square1);
		SV(_square2);
		SV(_audioCounter); SV(_lastOutput); SV(_pcmReadMode); SV(_pcmIrqEnabled); SV(_pcmOutput);

		if(!s.IsSaving()) { //RetroPlug: lazy MMC5, a load re-anchors the replay point
			_nextStamp = _console->GetApu()->GetCurrentCycle();
		}
	}

	//RetroPlug: lazy MMC5. The per-cycle path the base class's Clock() drives; the mapper no longer calls it (see
	//Flush), but the base class requires it, and it is the same body at the cycle the APU is on.
	void ClockAudio() override
	{
		//A caller that still clocks per cycle (the NSF mapper) keeps the replay point in step, so a register access's
		//Flush finds nothing pending rather than running these cycles a second time.
		const uint32_t cycle = _console->GetApu()->GetCurrentCycle();
		ClockOne(cycle);
		_nextStamp = cycle + 1;
	}

	//One CPU cycle of the chip, its output change stamped at `stamp`: the original ClockAudio body.
	void ClockOne(uint32_t stamp)
	{
		_audioCounter--;
```
     (the next existing line, `_square1.RunChannel();`, continues `ClockOne`).
  3. In `ClockOne`, replace
     `_console->GetApu()->AddExpansionAudioDelta(AudioChannel::MMC5, summedOutput - _lastOutput);` with
     `_console->GetApu()->AddExpansionAudioDeltaAt(AudioChannel::MMC5, stamp, summedOutput - _lastOutput); //RetroPlug: lazy MMC5, stamped at its own cycle`.
  4. After the constructor's closing `}` (the one whose body ends `_pcmOutput = 0;`), before `uint8_t ReadRegister`,
     add:
```cpp

	//RetroPlug: lazy MMC5: the APU just zeroed its frame-relative counter; stamps start over at 0.
	void OnApuFrameEnd() { _nextStamp = 0; }

	//Replay the cycles since _nextStamp, up to the APU's current cycle. The chip runs on exactly the cycles the APU
	//counts (both are clocked only while the APU is enabled, and the mapper is clocked first each cycle), so the
	//APU's counter IS the pending count. Between events (a timer expiry on either pulse, the 240 Hz tick) a cycle
	//changes nothing but three countdowns, so those stretches are skipped in one step; every other cycle runs
	//ClockOne, stamped at the cycle it belongs to.
	void Flush()
	{
		const uint32_t now = _console->GetApu()->GetCurrentCycle();
		if(now <= _nextStamp) {
			_nextStamp = now;  //nothing pending
			return;
		}
		uint32_t k = now - _nextStamp;
		uint32_t t = _nextStamp;
		_nextStamp = now;

		//The first cycle always runs exactly: it is where a register write's output change and the length
		//counter's deferred reload land.
		ClockOne(t++);
		k--;
		while(k > 0) {
			const bool silent1 = _square1.IsSilent();
			const bool silent2 = _square2.IsSilent();
			uint32_t n = k;
			if(!silent1) n = std::min<uint32_t>(n, _square1.CyclesToExpiry());
			if(!silent2) n = std::min<uint32_t>(n, _square2.CyclesToExpiry());
			n = std::min<uint32_t>(n, _audioCounter > 1 ? (uint32_t)(_audioCounter - 1) : 0);
			if(n > 0) {
				if(silent1) _square1.AdvanceSilent(n); else _square1.SkipCycles((uint16_t)n);
				if(silent2) _square2.AdvanceSilent(n); else _square2.SkipCycles((uint16_t)n);
				_audioCounter -= (int16_t)n;
				t += n;
				k -= n;
			} else {
				ClockOne(t++);
				k--;
			}
		}
	}
```
  5. Make `Flush();` the first statement of `ReadRegister`, `WriteRegister`, `GetState` and `GetMapperStateEntries`,
     each as `Flush(); //RetroPlug: lazy MMC5, the chip catches up before it is observed`.
- [ ] **Step 7: `MMC5.h`.** Two Edits:
  1. In `ProcessCpuClock()`, replace the line `_audio->Clock();` with:
```cpp
		//RetroPlug: the audio chip is clocked lazily: it replays these cycles when something observes it
		//(Mmc5Audio::Flush), so nothing runs per CPU cycle here.
```
  2. After `bool EnableCpuClockHook() override { return true; }` add:
```cpp
	//RetroPlug: lazy MMC5. _audio does not exist yet while the console constructs the APU (NesApu::Reset runs before
	//InitSpecificMapper).
	void FlushExpansionAudio() override { if(_audio) _audio->Flush(); }
	void ExpansionAudioFrameEnd() override { if(_audio) _audio->OnApuFrameEnd(); }
```
- [ ] **Step 8: `NesConsole.cpp`.** In `NesConsole::Reset`, between `_controlManager->Reset(true);` and
  `_mixer->Reset();` add:
```cpp
	//RetroPlug: the CPU's reset runs a few cycles; a lazily clocked expansion chip replays them now, so their deltas
	//reach the mixer before it is cleared, as the per-cycle chip's did.
	_mapper->FlushExpansionAudio();
```
- [ ] **Step 9: Check the port.** Code-equivalence check with sha `bd9bb6f35` and files
  `deps/mesen/Core/NES/APU/NesApu.cpp deps/mesen/Core/NES/APU/NesApu.h deps/mesen/Core/NES/BaseMapper.h deps/mesen/Core/NES/Mappers/Audio/Mmc5Audio.h deps/mesen/Core/NES/Mappers/Nintendo/MMC5.h deps/mesen/Core/NES/NesConsole.cpp deps/mesen/Core/NES/NesSoundMixer.cpp deps/mesen/Core/Shared/SaveStateManager.cpp`.
  Expected: `same` for all eight. A `DIFFERS` is a porting slip: compare against
  `git -C /workspaces/handheld-perf diff 959aa31ba bd9bb6f35 -- <file>` and fix. Marker check: no output.
- [ ] **Step 10: Gate.** Rebuild; run `build/bin/retroplug-mesen-test` (all of it), then the full gate. Expected: the
  test binary exits 0 (its 9 GBA skips are the known ones), `ci: passed (linux-x64)`, and `git status --short test/`
  clean: the MMC5 golden and every other baseline unmoved.
- [ ] **Step 11: Commit.**
  `git add deps/mesen/Core/NES/APU/NesApu.cpp deps/mesen/Core/NES/APU/NesApu.h deps/mesen/Core/NES/BaseMapper.h deps/mesen/Core/NES/Mappers/Audio/Mmc5Audio.h deps/mesen/Core/NES/Mappers/Nintendo/MMC5.h deps/mesen/Core/NES/NesConsole.cpp && git commit -m "perf(mesen): clock MMC5 audio lazily, replaying only the cycles that change something"`

---

## Section S: the switch to the local API 7 SDK

### Task S1: Build against RetroPlug's API 7 SDK, as Mesen 0.4.0

The API level is recorded nowhere in this repo's sources: the SDK stamps `apiLevel` into the built `pack.json`
(`build/packs/mesen/<version>/pack.json`), and the release notes read it from there. So "apiLevel 7" is building
against the API 7 SDK, and the version lives in `pack.json` and `package.json` only (`tools/ci.sh` and `ci.yml` read
`pack.json`). `sdk.json` stays at its pin: the controller moves it to RetroPlug's pushed commit later, and until then
this branch's CI fails on purpose.

**Files:**
- Modify: `pack.json` (`"version"`), `package.json` (`"version"`)
- Replaced, untracked: `.retroplug-sdk/` (gitignored)

- [ ] **Step 1: The port branch has API 7.** Run:
  `grep -n "define RP_API_LEVEL" /workspaces/handheld-port/packages/node-sdk/native/src/graph/rp_pack.h; git -C /workspaces/handheld-port log --oneline -1`
  Expected: `#define RP_API_LEVEL 7u`. If it still says `6u`, stop: report BLOCKED (RetroPlug's contract task has not
  landed on `feature/handheld-perf-port`).
- [ ] **Step 2: The archive.** The SDK target is `retroplug-sdk` (`/workspaces/handheld-port/cmake/sdk.cmake`), which
  writes `/workspaces/handheld-port/build/sdk/retroplug-sdk-linux-x64.tar.gz`. Check an existing one:
  `A=/workspaces/handheld-port/build/sdk/retroplug-sdk-linux-x64.tar.gz; ls -l $A && tar -xzOf $A --wildcards '*/retroplug-sdk.json'`
  Expected: `"apiLevel": 7`, `"compiler": "GNU 13.3.0"`, and a `commit` equal to the port branch's HEAD from Step 1.
  If the archive is missing or stale: another agent works in `/workspaces/handheld-port`, so build there only when the
  controller has said that branch is idle, with `cmake --build /workspaces/handheld-port/build --target retroplug-sdk -j$(nproc)`
  in the background; otherwise stop and report BLOCKED (the controller provides the archive). Never edit, stash or
  reset anything in that worktree.
- [ ] **Step 3: Install it as this repo's SDK.**
  `RETROPLUG_SDK_ARCHIVE=/workspaces/handheld-port/build/sdk/retroplug-sdk-linux-x64.tar.gz tools/fetch-sdk.sh .retroplug-sdk`
  Expected last line: `fetch-sdk: retroplug-sdk-linux-x64 at RetroPlug <port HEAD>, in .../.retroplug-sdk`. Then
  `node -p 'require("./.retroplug-sdk/retroplug-sdk.json").apiLevel'` prints `7`, and
  `grep -n "speedKnobs\|SpeedKnob" .retroplug-sdk/types/packages/core/ts/consoles.d.ts` and
  `grep -n "fastLite" .retroplug-sdk/types/retroplug-cli.d.ts .retroplug-sdk/packages/system/native/src/system/DebugTarget.hpp`
  and `grep -n "version()" .retroplug-sdk/packages/system/native/src/transport/FrameBufferTriple.hpp` each find the
  API 7 additions. Note `SpeedKnob`'s field names for Task C2.
- [ ] **Step 4: The pack still builds and passes unchanged on API 7, and stamps 7.** Full gate. Expected:
  `ci: passed (linux-x64)`, `git status --short test/` clean (no record or baseline moved: with no knob in the
  document the host writes nothing new), and
  `node -p 'require("./build/packs/mesen/0.3.2/pack.json").apiLevel'` prints `7`. A compile error here is an API 7
  contract change this plan did not foresee: stop and report it with the error.
- [ ] **Step 5: The version.** Edit `pack.json` `"version": "0.3.2"` to `"version": "0.4.0"`, and the same in
  `package.json`. Then `git grep -n "0\.3\.2" -- . ':!deps' ':!docs'` finds nothing.
- [ ] **Step 6: Gate.** Full gate. Expected: `ci: passed (linux-x64)`, the pack at `build/packs/mesen/0.4.0/` with
  `node -p 'const p=require("./build/packs/mesen/0.4.0/pack.json"); p.version+" api "+p.apiLevel'` printing
  `0.4.0 api 7`, and `build/packs/mesen-0.4.0.rppack` present.
- [ ] **Step 7: Commit.**
  `git add pack.json package.json && git commit -m "chore: Mesen 0.4.0, built against RetroPlug's API level 7 SDK"`

---

## Section C: the fast NES PPU, triangle hold and the two knobs (API 7 SDK)

### Task C1: The NES node takes `video` and `triangle`

Native plumbing only (design 3.1, 3.2): two `NesConfig` fields, the node's two settings, the live setters, the
mapper allowlist. What each knob does to the core comes in C3 (triangle) and C4 (video).

**Files:**
- Modify: `deps/mesen/Core/Shared/SettingTypes.h`, `deps/mesen/Core/NES/NesControlManager.cpp`
- Modify: `native/src/system/mesen/MesenNesConfig.hpp`, `native/src/system/mesen/MesenNesSystem.hpp`,
  `native/src/system/mesen/MesenNesSystem.cpp`, `native/src/system/mesen/MesenNode.cpp`
- Create: `native/test/NesSpeedKnobs.test.cpp`
- Modify: `native/test/MesenNodes.test.cpp`, `native/test/MesenDescriptors.test.cpp`, `native/CMakeLists.txt`

- [ ] **Step 1: The tests.** Create `native/test/NesSpeedKnobs.test.cpp`:

```cpp
// The NES core's two speed knobs (docs/handheld-perf-design.md section 3.1): video Fast holds only on a mapper the
// fast-video allowlist names, any other cart runs exact whatever the knob says, and both knobs are live. What each knob
// does to the picture and the sound is NesFastVideo.test.cpp's and NesTriangleHold.test.cpp's.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "system/SystemTypes.hpp"
#include "system/mesen/MesenNesConfig.hpp"
#include "system/mesen/MesenNesSystem.hpp"

#ifndef RP_BLIPTOASTER_ROM_PATH
#error "RP_BLIPTOASTER_ROM_PATH must be defined (test/roms/bliptoaster.nes)"
#endif

namespace {

std::vector<std::uint8_t> readRom(const char* path) {
    std::FILE* f = std::fopen(path, "rb");
    REQUIRE(f != nullptr);
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    REQUIRE(n > 0);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(n));
    REQUIRE(std::fread(bytes.data(), 1, bytes.size(), f) == bytes.size());
    std::fclose(f);
    return bytes;
}

std::unique_ptr<MesenNesSystem> build(std::vector<std::uint8_t> rom, NesVideo video, NesTriangle triangle) {
    MesenNesConfig cfg;
    cfg.video = static_cast<std::uint32_t>(video);
    cfg.triangle = static_cast<std::uint32_t>(triangle);
    auto sys = std::make_unique<MesenNesSystem>(1, cfg, std::move(rom));
    sys->onActivate(48000.0);
    REQUIRE(sys->activated());
    return sys;
}

void runBlocks(MesenNesSystem& s, int blocks) {
    std::vector<float> l(512), r(512);
    float* lanes[2] = {l.data(), r.data()};
    AudioBlockInfo info{};
    info.frames = 512;
    info.sampleRate = 48000.0;
    for (int b = 0; b < blocks; ++b) {
        s.setBlockLanes(2);
        s.prepareForBlock(info);
        while (s.stepIfBelowTarget(info.frames)) {
        }
        s.finishBlock(info, lanes, 2);
    }
}

constexpr std::uint32_t kExact = 0;
constexpr std::uint32_t kHold = static_cast<std::uint32_t>(NesTriangle::Hold);

}  // namespace

TEST_CASE("the fast-video allowlist is the mappers whose IRQ does not count PPU fetches, and MMC5", "[nes][speed-knobs]") {
    for (int id : {0, 2, 3, 5, 7, 19, 24, 26, 30, 69, 85}) {
        INFO("mapper " << id);
        CHECK(MesenNesSystem::fastVideoMapperAllowed(static_cast<std::uint16_t>(id)));
    }
    for (int id : {1, 4, 9, 10, 64, 118, 119, 206}) {
        INFO("mapper " << id);
        CHECK_FALSE(MesenNesSystem::fastVideoMapperAllowed(static_cast<std::uint16_t>(id)));
    }
}

TEST_CASE("the triangle knob is live and value-guarded", "[nes][speed-knobs]") {
    auto sys = build(readRom(RP_BLIPTOASTER_ROM_PATH), NesVideo::Exact, NesTriangle::Hold);
    CHECK(sys->config().triangle == kHold);
    CHECK(sys->triangleHoldActive());
    sys->setTriangle(kExact);
    CHECK(sys->config().triangle == kExact);
    CHECK_FALSE(sys->triangleHoldActive());
    sys->setTriangle(kHold);
    CHECK(sys->triangleHoldActive());
    sys->setTriangle(kExact);
    CHECK(sys->config().triangle == kExact);
    CHECK_FALSE(sys->triangleHoldActive());
    runBlocks(*sys, 2);
}
```

  Register it in `native/CMakeLists.txt`'s `retroplug_add_test_binary` SOURCES, after
  `test/MesenRenderThreads.test.cpp ...` line, as
  `test/NesSpeedKnobs.test.cpp         # the speed knobs reach the core, live; the fast-video mapper allowlist`
  (align the `#` with the lines above).

  In `native/test/MesenDescriptors.test.cpp`, after the `mmc5PhaseReset` labels CHECK add:
```cpp
    // The speed knobs take concrete values only: the role's "auto" is resolved by the host before a document reaches a
    // node, so a document carrying it is refused (MesenNodes.test.cpp).
    CHECK(labelsOf(knobSchema(nesSchema, "video")) == std::vector<std::string>{"exact", "fast"});
    CHECK(labelsOf(knobSchema(nesSchema, "triangle")) == std::vector<std::string>{"exact", "hold"});
```
  In `native/test/MesenNodes.test.cpp`:
  1. The refused-documents loop becomes
```cpp
    for (const char* refused : {R"("apuLatencyMs":0.2)", R"("apuLatencyMs":7)", R"("region":"PAL")", R"("s5bNoise":1)",
                                R"("video":"auto")", R"("triangle":"auto")"}) {
```
  2. In "each knob reaches its core at the start of the next block...": after
     `REQUIRE(core->config().mmc5PhaseReset == 1);` add `REQUIRE(core->config().video == 0);` and
     `REQUIRE(core->config().triangle == 0);`; the document string's last part becomes
     `R"("s5bNoise":"chip","mmc5PhaseReset":"chip","video":"fast","triangle":"hold")"`; after the
     `mmc5PhaseReset == ...Chip` CHECK add
```cpp
    CHECK(core->config().video == static_cast<std::uint32_t>(NesVideo::Fast));
    CHECK(core->config().triangle == static_cast<std::uint32_t>(NesTriangle::Hold));
```
  3. In "a node's build carries every knob...", the NES section's document ends
     `R"("n8LinkRttUs":3000,"channelExportMode":"individualMono","video":"fast","triangle":"hold")"`, and after
     `CHECK(cfg.channelExportMode == 3);` add
```cpp
        CHECK(cfg.video == static_cast<std::uint32_t>(NesVideo::Fast));
        CHECK(cfg.triangle == static_cast<std::uint32_t>(NesTriangle::Hold));
```
- [ ] **Step 2: They fail.** Rebuild. Expected: the build fails (`NesVideo` / `fastVideoMapperAllowed` not declared).
- [ ] **Step 3: The core's two fields.** `deps/mesen/Core/Shared/SettingTypes.h`, after
  `bool Mmc5PulsePhaseReset = true;     //false: ...` add:
```cpp

	//RetroPlug: speed knobs (the Mesen pack's docs/handheld-perf-design.md, section 3); both off is the stock core.
	//RpFastVideo: the PPU plans each frame (lite / partial / full) and draws only what can have changed (NesPpu's
	//RpPlanFrame); MesenNesSystem sets it only for a mapper on its allowlist. RpTriangleHold: a period-0/1 triangle
	//outputs its mean instead of stepping every CPU cycle (TriangleChannel::Run).
	bool RpFastVideo = false;
	bool RpTriangleHold = false;
```
  `deps/mesen/Core/NES/NesControlManager.cpp`, in `UpdateControlDevices`, after
  `NesConfig& cfg = _emu->GetSettings()->GetNesConfig();` add:
```cpp
	//RetroPlug: speed knobs. Any change to NesConfig rebuilds the devices below, which releases every held button (a
	//press queued for this frame included). The speed knobs are live settings that configure no input device, so they
	//are left out of the comparison: switching video or triangle mid-run must not drop a press.
	_prevConfig.RpFastVideo = cfg.RpFastVideo;
	_prevConfig.RpTriangleHold = cfg.RpTriangleHold;
```
- [ ] **Step 4: The config.** `native/src/system/mesen/MesenNesConfig.hpp`: after the `CartridgeAccuracy` enum add:
```cpp

// The two speed knobs (docs/handheld-perf-design.md section 3.1). The role's own values put "auto" in front
// (ts/enums.ts VIDEO_VALUES / TRIANGLE_VALUES); the host resolves it before a document reaches a node, so a node takes
// these labels alone ("exact" / "fast", "exact" / "hold").
enum class NesVideo : std::uint32_t {
    Exact = 0,
    Fast  = 1,
};
enum class NesTriangle : std::uint32_t {
    Exact = 0,
    Hold  = 1,
};
```
  and after `std::uint32_t mmc5PhaseReset    = 1;` add:
```cpp
    // The speed knobs, as NesVideo / NesTriangle ordinals: 0 is exact, the stock core. Live knobs. video Fast holds
    // only on a mapper MesenNesSystem::fastVideoMapperAllowed names; on any other the PPU runs exact and this only
    // records it.
    std::uint32_t video             = 0;
    std::uint32_t triangle          = 0;
```
- [ ] **Step 5: The node.** `native/src/system/mesen/MesenNode.cpp`, in `struct NesSettings`:
  after `std::optional<knobs::Label<CartridgeAccuracy>> mmc5PhaseReset;` (the first, the settings field) add
```cpp
    // The speed knobs: concrete values, the role's `auto` resolved by the host.
    std::optional<knobs::Label<NesVideo>>          video;
    std::optional<knobs::Label<NesTriangle>>       triangle;
```
  in `struct Applied` add `std::optional<knobs::Label<NesVideo>> video;` and
  `std::optional<knobs::Label<NesTriangle>> triangle;` (aligned like its siblings), and `liveKnobs()` becomes
```cpp
    Applied liveKnobs() const {
        return {region, removeSpriteLimit, apuLatencyMs, s5bNoise, mmc5PhaseReset, video, triangle};
    }
```
  In `Nes::config`, after the `mmc5PhaseReset` lines add
```cpp
        if (s.video) c.video = static_cast<std::uint32_t>(knobs::valueOf<NesVideo>(*s.video));
        if (s.triangle) c.triangle = static_cast<std::uint32_t>(knobs::valueOf<NesTriangle>(*s.triangle));
```
  and change its comment's "the APU latency and the cartridge-accuracy pair" to "the APU latency, the
  cartridge-accuracy pair and the two speed knobs" (rewrap at 120). In the live-knob apply function, after the
  `setMmc5PhaseReset` lines add
```cpp
        if (knobs::moved(to.video, from.video))
            core->setVideo(static_cast<std::uint32_t>(knobs::valueOf<NesVideo>(*to.video)));
        if (knobs::moved(to.triangle, from.triangle))
            core->setTriangle(static_cast<std::uint32_t>(knobs::valueOf<NesTriangle>(*to.triangle)));
```
- [ ] **Step 6: The system.** `native/src/system/mesen/MesenNesSystem.hpp`, after `void setExpansionVolume(std::uint32_t percent);`:
```cpp
    // The speed knobs (docs/handheld-perf-design.md section 3.1), concrete values only: the host resolved the role's
    // `auto` before the document reached the node. Live and value-guarded; NesVideo / NesTriangle ordinals.
    void setVideo(std::uint32_t mode);
    void setTriangle(std::uint32_t mode);
    // Whether the triangle channel is told to hold its output (triangle Hold). For tests / introspection.
    bool triangleHoldActive() const;
    // The iNES mappers fast video may run on: those whose IRQ, if they have one, is not derived from PPU fetches
    // (NROM 0, UxROM 2, CNROM 3, AxROM 7, N163 19, VRC6 24/26, UNROM-512 30, FME-7 69, VRC7 85), and MMC5 (5), whose
    // fetch-derived scanline IRQ the PPU keeps on its dot through BaseMapper::SetPpuLiteBusy. Not the MMC3 family,
    // which counts A12.
    static bool fastVideoMapperAllowed(std::uint16_t mapperId);
```
  in `private:` after `bool loadStateBytes(...) override;`:
```cpp

    // Push the speed knobs onto Mesen's NesConfig, where the PPU and the triangle read them.
    void applySpeedKnobs();
```
  and after `bool                              activated_      = false;`:
```cpp
    std::uint16_t                     mapperId_ = 0;               // the loaded cart's iNES mapper, read at activation
    bool                              fastVideoMapperOk_ = false;  // fastVideoMapperAllowed(mapperId_)
```
  `native/src/system/mesen/MesenNesSystem.cpp`: after `#include "Core/NES/BaseNesPpu.h"` add
  `#include "Core/NES/BaseMapper.h"`. In `onActivate`, after `nesMixer_->SetLatencyMs(config_.apuLatencyMs);` add:
```cpp

        // The speed knobs. Fast video only on a mapper the allowlist names; a core built asking for it on any other
        // says so once, here on the build thread. A later live switch to Fast on such a cart is held exact silently:
        // the setters run on the block thread, which does not log.
        mapperId_ = nesConsole->GetMapper()->GetRomInfo().MapperID;
        fastVideoMapperOk_ = fastVideoMapperAllowed(mapperId_);
        if (config_.video == static_cast<std::uint32_t>(NesVideo::Fast) && !fastVideoMapperOk_) {
            std::fprintf(stderr, "[MesenNesSystem] mapper %u is not on the fast-video allowlist: video runs exact\n",
                         static_cast<unsigned>(mapperId_));
        }
        applySpeedKnobs();
```
  and after the closing `}` of `MesenNesSystem::setExpansionVolume`:
```cpp

// The speed knobs are live: the PPU reads RpFastVideo at the start of each frame and the triangle reads RpTriangleHold
// each time the APU runs it, so a change lands at the next frame, with no reset.
void MesenNesSystem::setVideo(std::uint32_t mode) {
    if (config_.video == mode) return;
    config_.video = mode;
    applySpeedKnobs();
}

void MesenNesSystem::setTriangle(std::uint32_t mode) {
    if (config_.triangle == mode) return;
    config_.triangle = mode;
    applySpeedKnobs();
}

void MesenNesSystem::applySpeedKnobs() {
    if (!emu_) return;
    NesConfig& cfg = emu_->GetSettings()->GetNesConfig();
    cfg.RpFastVideo = config_.video == static_cast<std::uint32_t>(NesVideo::Fast) && fastVideoMapperOk_;
    cfg.RpTriangleHold = config_.triangle == static_cast<std::uint32_t>(NesTriangle::Hold);
}

bool MesenNesSystem::triangleHoldActive() const {
    return emu_ && emu_->GetSettings()->GetNesConfig().RpTriangleHold;
}

bool MesenNesSystem::fastVideoMapperAllowed(std::uint16_t mapperId) {
    switch (mapperId) {
        case 0: case 2: case 3: case 5: case 7: case 19: case 24: case 26: case 30: case 69: case 85: return true;
        default: return false;
    }
}
```
- [ ] **Step 7: They pass.** Rebuild, then `build/bin/retroplug-mesen-test "[speed-knobs],[settings]"`. Expected: all
  pass. Then the whole `build/bin/retroplug-mesen-test`: exit 0.
- [ ] **Step 8: Check the core port.** Code-equivalence check with sha `041a9b072`, files
  `deps/mesen/Core/Shared/SettingTypes.h deps/mesen/Core/NES/NesControlManager.cpp`: `same`. Marker check: no output.
- [ ] **Step 9: Gate.** Full gate. Expected: `ci: passed (linux-x64)`,
  `git status --short test/` clean. If a `test/cli` case fails only because the TS descriptor does not declare
  `video`/`triangle` yet (a shell check that every node setting is a descriptor field), note the case's name and
  message in the commit body; Task C2 must make it pass. Any other failure is a bug here.
- [ ] **Step 10: Commit.**
  `git add deps/mesen/Core/Shared/SettingTypes.h deps/mesen/Core/NES/NesControlManager.cpp native/src/system/mesen/MesenNesConfig.hpp native/src/system/mesen/MesenNesSystem.hpp native/src/system/mesen/MesenNesSystem.cpp native/src/system/mesen/MesenNode.cpp native/test/NesSpeedKnobs.test.cpp native/test/MesenNodes.test.cpp native/test/MesenDescriptors.test.cpp native/CMakeLists.txt && git commit -m "feat(mesen): the NES node takes video and triangle knobs"`

### Task C2: The `video` and `triangle` role fields, speed knobs and menu rows

Design 3.1: additive role fields (zod `.default()` fills them), declared as API 7 `speedKnobs`, two plain menu rows
(`Video`, `Triangle`, `Auto` first, no description: RetroPlug's `RoleRow` has no `help` and no `infoRow`, and neither
may be used).

**Files:**
- Modify: `ts/enums.ts`, `ts/app.ts`, `ts/consoles.ts`, `ts/ui/index.ts`
- Modify: `test/cli/ui.test.ts`, `test/cli/console-cases.ts`
- Modify (re-recorded): `test/cli/recorded-menu.json`, `test/cli/recorded-knobs.json`

- [ ] **Step 1: The tests.** In `test/cli/ui.test.ts`, the expected `nesRows` list becomes
  `"sys-nes-region", "sys-nes-spritelimit", "sys-nes-apu-latency", "sys-nes-exp-volume", "sys-nes-video", "sys-nes-triangle", "sys-nes-drive-cart"`
  (one per line, as now), and append:
```ts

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

test("the NES descriptor declares video and triangle as speed knobs, exact on an exact host, fast and hold on a perf one", async () => {
  const consoles = (await import("pack:mesen/consoles")).default;
  const nes = consoles.consoles.find((d) => d.platforms.some((p) => p.id === "nes"));
  expect(nes !== undefined).toBe(true);
  expect(JSON.stringify(nes!.speedKnobs)).toBe(
    JSON.stringify({ video: { exact: "exact", perf: "fast" }, triangle: { exact: "exact", perf: "hold" } }),
  );
});
```
  (If Task S1 Step 3 found `SpeedKnob` spelled with other field names than `exact` / `perf`, use those here and in
  Step 4.) In `test/cli/console-cases.ts`, `OWN_FIELDS["rp.mesen.nes"]` gains `"video",` and `"triangle",` right after
  `"mmc5PhaseReset",`.
- [ ] **Step 2: They fail.** Rebuild the pack; run the one-`test/cli`-file command with filter `ui`, then
  `console-tables`. Expected: `ui` fails (no such rows, no `speedKnobs`), `console-tables` fails (the knob cases name
  fields the descriptor does not carry).
- [ ] **Step 3: The enums and the role.** `ts/enums.ts`, append:
```ts

// The NES picture: "fast" redraws only what changed since the last drawn frame (README, Settings); "exact" is the stock
// PPU. "auto" is the role's default and is never sent to a core: the host resolves it (RetroPlug's speed knobs: "fast"
// under `retroplug-sdl --perf-defaults`, "exact" on every other host and in every offline render), and an explicit
// value wins everywhere. So, unlike the tuples above, a position here is NOT the native ordinal: the native enum
// (MesenNesConfig.hpp NesVideo) is this tuple without "auto", in order.
export const VIDEO_VALUES = ["auto", "exact", "fast"] as const;
export type NesVideo = (typeof VIDEO_VALUES)[number];

// The triangle at timer period 0 or 1 (ultrasonic, where a tracker parks it to silence it): "hold" outputs the
// sequencer's mean instead of stepping it every CPU cycle, cheaper and not sample-exact (one soft step per park and
// unpark). "auto" as VIDEO_VALUES; the native enum is NesTriangle.
export const TRIANGLE_VALUES = ["auto", "exact", "hold"] as const;
export type NesTriangle = (typeof TRIANGLE_VALUES)[number];
```
  `ts/app.ts`: add `TRIANGLE_VALUES,` and `VIDEO_VALUES,` to the `./enums` import list; after
  `mmc5PhaseReset: enumField(CARTRIDGE_ACCURACY_VALUES, "n8"),` add:
```ts
    // NES-only speed knobs (README, Settings). "auto" is what a project saves, so the choice stays with the host:
    // RetroPlug resolves it as it builds the graph ("fast" / "hold" under `retroplug-sdl --perf-defaults`, "exact" on
    // every other host and in every offline render), and an explicit value wins everywhere. Live. Additive: a project
    // saved before them has neither, which reads as "auto" too.
    video: enumField(VIDEO_VALUES, "auto"),
    triangle: enumField(TRIANGLE_VALUES, "auto"),
```
- [ ] **Step 4: The descriptor.** `ts/consoles.ts`: add `TRIANGLE_VALUES,` and `VIDEO_VALUES,` to the `./enums`
  import; in the NES descriptor's `settingFields` add after `mmc5PhaseReset: label(CARTRIDGE_ACCURACY_VALUES),`:
```ts
    video: label(VIDEO_VALUES),
    triangle: label(TRIANGLE_VALUES),
```
  and after `configParams: ["expansionVolume"],`:
```ts
  // The two setting fields whose `auto` the host resolves (RetroPlug's speed knobs, API level 7): the value each takes
  // on an exact host and on a perf one.
  speedKnobs: { video: { exact: "exact", perf: "fast" }, triangle: { exact: "exact", perf: "hold" } },
```
- [ ] **Step 5: The rows.** `ts/ui/index.ts`: the header comment's "the expansion chip's volume and driving a real
  cart are NES knobs" becomes "the expansion chip's volume, the two speed knobs and driving a real cart are NES knobs"
  (rewrap at 120); the import becomes `import { REGION_VALUES, TRIANGLE_VALUES, VIDEO_VALUES } from "../enums";`;
  after the `EXP_VOLUME_NAMES` line add:
```ts
/** The speed knobs' choices: Auto is the host's pick, and what a project saves. */
const VIDEO_NAMES = ["Auto", "Exact", "Fast"];
const TRIANGLE_NAMES = ["Auto", "Exact", "Hold"];
```
  and between the `sys-nes-exp-volume` row and the `sys-nes-drive-cart` row add:
```ts
  {
    id: "sys-nes-video",
    label: "Video",
    role: "mesen",
    key: "video",
    platforms: ["nes"],
    choices: VIDEO_VALUES.map((value, i) => ({ value, label: VIDEO_NAMES[i] })),
  },
  {
    id: "sys-nes-triangle",
    label: "Triangle",
    role: "mesen",
    key: "triangle",
    platforms: ["nes"],
    choices: TRIANGLE_VALUES.map((value, i) => ({ value, label: TRIANGLE_NAMES[i] })),
  },
```
- [ ] **Step 6: Typecheck, then the tests pass.** `npm run typecheck` (exit 0), rebuild the pack, run the
  one-`test/cli`-file command with filters `ui` and `console-tables`. Expected: both pass.
- [ ] **Step 7: Re-record the knob table and the menu, and read the diffs.**
  Run the one-`test/cli`-file command with `RP_MESEN_KNOBS_UPDATE=1` in front and filter `console-knobs`, then with
  `RP_MESEN_MENU_UPDATE=1` and filter `menu-recorded`. Then `git diff --stat test/cli/` and `git diff test/cli/recorded-menu.json`.
  Expected: `recorded-knobs.json` gains only rows whose field is `"video"` or `"triangle"` (`git diff
  test/cli/recorded-knobs.json | grep '^[-+] \[' | grep -v '"video"\|"triangle"'` prints nothing), and
  `recorded-menu.json` gains, in the `nes` and `hand-nes` records only, the nodes `sys-nes-video` ("Video: Auto") and
  `sys-nes-triangle` ("Triangle: Auto") between `sys-nes-exp-volume` and `sys-nes-drive-cart`, and their two cyclers
  (steps "Exact", "Fast"/"Hold", "Auto", each storing `{video|triangle: <value>}` and staging nothing); no other line
  moves. `recorded-consoles.json` must not change. Any other movement is a change in what the shell does with this
  pack: stop and report it.
- [ ] **Step 8: Gate.** Then run the same two filters without the variables (they pass), and the full gate:
  `ci: passed (linux-x64)`; `git status --short test/parity` clean.
- [ ] **Step 9: Commit.**
  `git add ts/enums.ts ts/app.ts ts/consoles.ts ts/ui/index.ts test/cli/ui.test.ts test/cli/console-cases.ts test/cli/recorded-menu.json test/cli/recorded-knobs.json && git commit -m "feat(mesen): video and triangle speed knobs on the mesen role, with their NES menu rows"`

### Task C3: Triangle hold

Design 3.4: at timer period 0 or 1 the triangle outputs the sequencer mean (8) instead of stepping every CPU cycle.
Not sample-exact for a park; identical for period 2 or more. The twin helper (two cores in lockstep, one exact) comes
here and serves C5 too.

**Files:**
- Modify: `deps/mesen/Core/NES/APU/TriangleChannel.h`
- Modify: `native/src/system/mesen/MesenNesSystem.hpp`, `native/src/system/mesen/MesenNesSystem.cpp` (bus read and
  write for tests)
- Create: `native/test/NesTwin.hpp`, `native/test/NesTriangleHold.test.cpp`
- Modify: `native/CMakeLists.txt`

- [ ] **Step 1: The twin helper.** Create `native/test/NesTwin.hpp` with the Write tool: its text is
  `git -C /workspaces/handheld-perf show 041a9b072:packages/mesen/native/test/NesTwin.hpp` with these changes only:
  1. The header comment's last sentence becomes: "Their binary powers every core on in one fixed state
     (retroplug-testing-deterministic, native/CMakeLists.txt), without which two cores built from one ROM start from
     different RAM." (rewrap at 120).
  2. `#error "RP_ROMS_DIR must be defined (the repo's resources/roms)"` becomes
     `#error "RP_ROMS_DIR must be defined (the repo's test/roms)"`.
  3. Add `#include "system/DebugTarget.hpp"` and `#include "system/Sink.hpp"` to the includes (sorted with the other
     `system/` ones), and, inside `namespace nestwin` after `midi(...)`, add:
```cpp
// The PPU snapshot of a core, through the SDK's sink (IDebugTarget::ppuStateInto).
inline rp::PpuState ppuOf(MesenNesSystem& s) {
    rp::PpuState p;
    s.debugTarget()->ppuStateInto(rp::assignTo(p));
    return p;
}
```
  The rest (the `Core` and `Twin` structs, `expectSame`, `differingRows`, `readRom` reading `RP_ROMS_DIR`) is the old
  file's text.
- [ ] **Step 2: The test.** Create `native/test/NesTriangleHold.test.cpp` with the Write tool: the text of
  `git -C /workspaces/handheld-perf show 041a9b072:packages/mesen/native/test/NesTriangleHold.test.cpp` with its first
  comment line's `docs/handheld-perf-design.md section 4.3` changed to `docs/handheld-perf-design.md section 3.4`.
  It drives the twins over the bus with `writeCpuBus` and reads `debugTarget()->getApuState()`. Register both in
  `native/CMakeLists.txt`: SOURCES gains
  `test/NesTriangleHold.test.cpp       # the triangle hold: exact while it plays notes, bounded when parked` after
  `test/NesSpeedKnobs.test.cpp`, and DEFS gains, first,
  `RP_ROMS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../test/roms"            # NesTwin.hpp reads every BlipToaster build there`.
- [ ] **Step 3: It fails.** Rebuild. Expected: compile error, `writeCpuBus` is not a member of `MesenNesSystem`.
- [ ] **Step 4: The bus access.** `MesenNesSystem.hpp`, after `bool writeCpuByte(...) override;`:
```cpp
    // A CPU write on the bus, side effects and all (a mapper register, an APU register, a PPU register): what the 6502
    // does, where writeCpuByte is a debugger's side-effect-free poke. For tests: the speed-knob twins switch CHR banks
    // and park the triangle through it.
    bool writeCpuBus(std::uint16_t addr, std::uint8_t value);
    // A CPU read on the bus, side effects and all (MMC5's $5204 acknowledges its IRQ), where readCpuByte is a
    // debugger's side-effect-free peek, which cannot see a register a read changes. For tests: the fast-video twins
    // sample $5204.
    std::optional<std::uint8_t> readCpuBus(std::uint16_t addr);
```
  `MesenNesSystem.cpp`: add `#include "Core/Shared/MemoryOperationType.h"` after `#include "Core/Shared/EventType.h"`,
  and after the closing `}` of `MesenNesSystem::writeCpuByte`:
```cpp

bool MesenNesSystem::writeCpuBus(std::uint16_t addr, std::uint8_t value) {
    if (!emu_) return false;
    auto* console = dynamic_cast<NesConsole*>(emu_->GetConsole().get());
    if (!console) return false;
    if (!emu_->IsEmulationThread()) emu_->SetEmulationThreadId(std::this_thread::get_id());
    console->GetMemoryManager()->Write(addr, value, MemoryOperationType::Write);
    return true;
}

std::optional<std::uint8_t> MesenNesSystem::readCpuBus(std::uint16_t addr) {
    if (!emu_) return std::nullopt;
    auto* console = dynamic_cast<NesConsole*>(emu_->GetConsole().get());
    if (!console) return std::nullopt;
    if (!emu_->IsEmulationThread()) emu_->SetEmulationThreadId(std::this_thread::get_id());
    return console->GetMemoryManager()->Read(addr, MemoryOperationType::Read);
}
```
- [ ] **Step 5: It fails for the right reason.** Rebuild, run `build/bin/retroplug-mesen-test "[triangle-hold]"`.
  Expected: FAIL at `CHECK(differs)` (the hold does not engage yet: the parked twins render the same).
- [ ] **Step 6: The hold.** `deps/mesen/Core/NES/APU/TriangleChannel.h`, `Run` becomes (only the marked lines are new):
```cpp
	void Run(uint32_t targetCycle)
	{
		//RetroPlug: triangle hold (NesConfig::RpTriangleHold), read once per run, not per timer expiry, which at period 0
		//is every CPU cycle.
		const bool hold = _console->GetNesConfig().RpTriangleHold;
		while(_timer.Run(targetCycle)) {
			//The sequencer is clocked by the timer as long as both the linear counter and the length counter are nonzero. 
			if(_lengthCounter.GetStatus() && _linearCounter > 0) {
				_sequencePosition = (_sequencePosition + 1) & 0x1F;

				if(hold && _timer.GetPeriod() < 2) {
					//RetroPlug: triangle hold. A period-0/1 triangle steps every CPU cycle (~56 kHz), above the 48 kHz
					//Nyquist of the 96 kHz mixer, so its band-limited content is its mean (7.5), which is also what the
					//console's analog output filters it down to. Holding the level at 8 costs one delta per park instead of
					//one per CPU cycle, and unlike SilenceTriangleHighFreq it does not freeze the level wherever the
					//sequencer happened to stop. The sequencer keeps stepping, so the phase is right when the period comes
					//back down. Not sample-exact: a park and an unpark each leave one small low-frequency step.
					_timer.AddOutput(8);
				} else if(_timer.GetPeriod() >= 2 || !_console->GetNesConfig().SilenceTriangleHighFreq) {
```
  (the upstream line `//The sequencer is clocked ...` keeps its trailing space; the rest of `Run` is unchanged).
- [ ] **Step 7: It passes.** Rebuild, `build/bin/retroplug-mesen-test "[triangle-hold],[speed-knobs]"`. Expected:
  pass, printing `[triangle-hold] parked residue <x> dBFS RMS` with x below -45 (the old branch measured about -52).
- [ ] **Step 8: Check.** Code-equivalence check with sha `041a9b072`, file `deps/mesen/Core/NES/APU/TriangleChannel.h`:
  `same`. Marker check: no output. Full gate: `ci: passed (linux-x64)`, `git status --short test/` clean (the knob
  defaults to exact, so nothing moves).
- [ ] **Step 9: Commit.**
  `git add deps/mesen/Core/NES/APU/TriangleChannel.h native/src/system/mesen/MesenNesSystem.hpp native/src/system/mesen/MesenNesSystem.cpp native/test/NesTwin.hpp native/test/NesTriangleHold.test.cpp native/CMakeLists.txt && git commit -m "perf(mesen): hold a period-0/1 triangle at its mean under triangle: hold"`

### Task C4: The fast NES PPU

Design 3.2 and 3.3: the per-frame plan (lite / partial / full), the dirty sources, `RpMidFrame`, the MMC5 busy hook,
the mapping-change hook and the nametable alias, a full frame every 60; the wrapper's dirty marks (CHR-RAM DMA, the
sprite limit, writable PPU memory views), the PPU's own test for whether fast video runs, and `PpuState`'s fast counts.
The core is ported from the old branch's FINAL state (its eight fast-video commits, review fixes included).

**Files:**
- Modify (core): `deps/mesen/Core/NES/BaseNesPpu.h`, `deps/mesen/Core/NES/NesPpu.h`, `deps/mesen/Core/NES/NesPpu.cpp`,
  `deps/mesen/Core/NES/BaseMapper.h`, `deps/mesen/Core/NES/BaseMapper.cpp`, `deps/mesen/Core/NES/Mappers/Nintendo/MMC5.h`
- Modify (wrapper): `native/src/system/mesen/MesenNesSystem.hpp`, `native/src/system/mesen/MesenNesSystem.cpp`,
  `native/src/system/mesen/MesenNesDebugSession.cpp`
- Modify: `native/test/NesSpeedKnobs.test.cpp`
- Create: `test/cli/speed-knobs.test.ts`

- [ ] **Step 1: The tests.** In `native/test/NesSpeedKnobs.test.cpp`: add `#include "system/DebugTarget.hpp"` before
  `#include "system/SystemTypes.hpp"`; in the anonymous namespace, before `build(...)`, add the `mmc3Rom()` helper and
  after `kExact` the `kFast` constant, both verbatim from
  `git -C /workspaces/handheld-perf show 041a9b072:packages/mesen/native/test/NesSpeedKnobs.test.cpp`; and between the
  allowlist case and the triangle case add that file's three cases verbatim: "video Fast reaches the PPU's config on an
  allowlisted cart, live both ways", "fastVideoActive reports what the PPU runs: exact while the Mesen debugger is
  attached", "a cart on a mapper off the allowlist runs exact under video Fast, built so or switched live".
  Create `test/cli/speed-knobs.test.ts`:
```ts
// The NES's speed knobs end to end on the SDK's CLI: a role edit reaches the core as its node's settings, live, and
// the core's fast-video counts (getPpuState's fastLite / fastPartial / fastConverted) say what the PPU planned. With no
// edit the host resolves `auto` to exact (a CLI is no perf host), so no frame is planned fast; "fast" then plans fast
// frames, and "exact" stops them again.
import { test, expect, bootSession, type PpuState } from "retroplug-cli";

const NES = "test/roms/bliptoaster.nes";

/** The frames fast video planned lite or partial, a converted one included. */
const fastFrames = (p: PpuState): number => p.fastLite + p.fastPartial + p.fastConverted;

test("video: auto runs exact on the CLI, fast plans fast frames, and exact stops them, all live", () => {
  const s = bootSession();
  const id = s.project.systems.addSystem(NES);
  expect(id != null).toBe(true);
  s.audio.renderAudio(1500);
  expect(fastFrames(s.backend.getPpuState(id!))).toBe(0);
  expect(s.project.systems.setRoleConfig(id!, "mesen", { video: "fast" })).toBe(true);
  s.audio.renderAudio(1000);
  expect(fastFrames(s.backend.getPpuState(id!)) > 0).toBe(true);
  expect(s.project.systems.setRoleConfig(id!, "mesen", { video: "exact" })).toBe(true);
  s.audio.renderAudio(100); // the frame in progress was planned fast
  const settled = fastFrames(s.backend.getPpuState(id!));
  s.audio.renderAudio(1000);
  expect(fastFrames(s.backend.getPpuState(id!))).toBe(settled);
  s.project.systems.removeSystem(id!);
});
```
- [ ] **Step 2: They fail.** Rebuild. Expected: compile error (`fastVideoActive`, `videoFrameCounts` not members).
- [ ] **Step 3: Port the core.** For each of the six core files, read
  `git -C /workspaces/handheld-perf diff bd9bb6f35 041a9b072 -- <file>` and apply every hunk with the Edit tool (no
  `git apply`, no `patch`). This repo's copies equal the old branch's at `bd9bb6f35` but for B's marker wording, so
  each hunk's context is found as shown, except where B4 reworded a marker (MMC5.h's comment above
  `FlushExpansionAudio`, the `Mmc5Audio.h` markers): match on the code lines there.
  Do NOT apply the diff's `deps/mesen/CMakeLists.txt`, `NesControlManager.cpp`, `SettingTypes.h` or
  `TriangleChannel.h` parts (C1 and C3 did them; PGO is E). While applying, rewrite every marker per the Conventions
  (`//RetroPlug (fast video): x` -> `//RetroPlug: fast video: x`, `//RetroPlug (fast video)` -> `//RetroPlug: fast
  video`), and give any changed line without a marker a trailing `//RetroPlug: fast video`.
- [ ] **Step 4: Check the core port.** Code-equivalence check with sha `041a9b072` and files
  `deps/mesen/Core/NES/BaseNesPpu.h deps/mesen/Core/NES/NesPpu.h deps/mesen/Core/NES/NesPpu.cpp deps/mesen/Core/NES/BaseMapper.h deps/mesen/Core/NES/BaseMapper.cpp deps/mesen/Core/NES/Mappers/Nintendo/MMC5.h`.
  Expected: `same` for all six (BaseMapper.h and MMC5.h carry B's lazy MMC5 too, which equals the old final state).
  Marker check: no output.
- [ ] **Step 5: The wrapper.** `MesenNesSystem.hpp`: add `#include <atomic>` after `#include <array>`; after
  `bool triangleHoldActive() const;`'s declaration block (C1), before `fastVideoMapperAllowed`, add:
```cpp
    // Whether the PPU plans its frames fast from its next frame on: video Fast, the loaded mapper on the allowlist, and
    // a PPU that runs it (the default one: not an HD pack's, which records per-pixel tile data a lite frame would not
    // produce, nor the NSF player's) with the Mesen debugger detached. For tests / introspection.
    bool fastVideoActive() const;
```
  and after `static bool fastVideoMapperAllowed(std::uint16_t mapperId);`:
```cpp
    // Fast video's frames since power-on: {lite, full, partial, lite frames a mid-frame change turned partial}, and the
    // kind of the frame in progress (0 lite, 1 full, 2 partial). For tests / introspection.
    std::array<std::uint32_t, 4> videoFrameCounts() const;
    std::uint8_t                 videoFrameKind() const;
```
  and after `std::uint64_t                     pressesAccepted_ = 0;` (the class's last member):
```cpp
    // A writable view of PPU memory was handed out through getMemory (a test or a debug tool, on any thread): a write
    // through it bypasses the PPU's own change tracking, so prepareForBlock hands it to fast video on the block thread.
    // Every caller takes the view for the write it makes (SystemCapabilities' writeMemory), so the write lands before
    // the next block.
    std::atomic<bool>                 pictureTouched_{false};
```
  `MesenNesSystem.cpp`, six Edits:
  1. In the anonymous namespace, after `nesGain`'s closing `}`:
```cpp

// The console's PPU, where fast video's bookkeeping lives; null before activation.
BaseNesPpu* nesPpuOf(Emulator* emu) {
    auto* console = emu ? dynamic_cast<NesConsole*>(emu->GetConsole().get()) : nullptr;
    return console ? console->GetPpu() : nullptr;
}
```
  2. In the cart writer lambda, after `std::memcpy(static_cast<std::uint8_t*>(info.Memory) + offset, data, len);`:
```cpp
            // CHR-RAM written behind the PPU's back is picture fast video did not see change. The FIFO command runs
            // inside the CPU's write, on the emulation thread.
            if (BaseNesPpu* ppu = nesPpuOf(emu)) ppu->RpMarkDirty();
```
  3. `setRemoveSpriteLimit`'s line `if (emu_) emu_->GetSettings()->GetNesConfig().RemoveSpriteLimit = on;` becomes:
```cpp
    if (!emu_) return;
    bool& limit = emu_->GetSettings()->GetNesConfig().RemoveSpriteLimit;
    if (limit == on) return;
    limit = on;
    // It changes which sprites a line draws: fast video draws from here on (apply() runs on the block thread, the
    // emulation's).
    if (BaseNesPpu* ppu = nesPpuOf(emu_.get())) ppu->RpMarkDirty();
```
  4. After `MesenNesSystem::triangleHoldActive`'s definition:
```cpp

bool MesenNesSystem::fastVideoActive() const {
    // The PPU's own test, the one each frame's plan makes (NesPpu::RpPlanFrame), not the knob alone.
    BaseNesPpu* ppu = nesPpuOf(emu_.get());
    return ppu && ppu->RpFastVideoOn();
}

std::array<std::uint32_t, 4> MesenNesSystem::videoFrameCounts() const {
    const BaseNesPpu* ppu = nesPpuOf(emu_.get());
    if (!ppu) return {0, 0, 0, 0};
    const std::uint32_t* c = ppu->RpFrameCounts();
    return {c[0], c[1], c[2], ppu->RpConversions()};
}

std::uint8_t MesenNesSystem::videoFrameKind() const {
    const BaseNesPpu* ppu = nesPpuOf(emu_.get());
    return ppu ? ppu->RpCurrentFrameKind() : 1;
}
```
  5. In `prepareForBlock`, after `if (!console) return;` and before `// Apply pending button transitions ...`:
```cpp

    if (pictureTouched_.exchange(false, std::memory_order_acq_rel)) {
        if (BaseNesPpu* ppu = console->GetPpu()) ppu->RpMarkDirty();
    }
```
  6. In `getMemory`, after `if (!emu_) return rp::MemoryAccessor{};`:
```cpp
    // Fast video tracks picture changes at the PPU's own doors; a writable view of PPU memory is another door.
    if (access != rp::AccessType::Read &&
        (type == rp::MemoryType::OAM || type == rp::MemoryType::NametableRam || type == rp::MemoryType::Vram)) {
        pictureTouched_.store(true, std::memory_order_release);
    }
```
  `MesenNesDebugSession.cpp`, in `getPpuState()` after `out.spriteRamAddr   = s.SpriteRamAddr;`:
```cpp

    // Fast video's frame-kind counts, from the PPU itself: {lite, full, partial} plus the lite frames a mid-frame
    // change converted. While video runs exact every frame counts as full.
    const std::uint32_t* frames = ppu->RpFrameCounts();
    out.fastLite      = frames[0];
    out.fastFull      = frames[1];
    out.fastPartial   = frames[2];
    out.fastConverted = ppu->RpConversions();
```
  (If `rp::PpuState`'s fields are spelled otherwise in `.retroplug-sdk/packages/system/native/src/system/DebugTarget.hpp`,
  use the SDK's spelling.)
- [ ] **Step 6: They pass.** Rebuild; `build/bin/retroplug-mesen-test "[speed-knobs],[triangle-hold]"` passes; the
  whole binary exits 0; the one-`test/cli`-file command with filter `speed-knobs` passes.
- [ ] **Step 7: Gate.** Full gate. Expected: `ci: passed (linux-x64)` and `git status --short test/` clean: with the
  knobs at their defaults every parity golden, the MMC5 golden and every record are unmoved.
- [ ] **Step 8: Commit.**
  `git add deps/mesen/Core/NES/BaseNesPpu.h deps/mesen/Core/NES/NesPpu.h deps/mesen/Core/NES/NesPpu.cpp deps/mesen/Core/NES/BaseMapper.h deps/mesen/Core/NES/BaseMapper.cpp deps/mesen/Core/NES/Mappers/Nintendo/MMC5.h native/src/system/mesen/MesenNesSystem.hpp native/src/system/mesen/MesenNesSystem.cpp native/src/system/mesen/MesenNesDebugSession.cpp native/test/NesSpeedKnobs.test.cpp test/cli/speed-knobs.test.ts && git commit -m "perf(mesen): fast video draws only the frames, lines and sprites that changed"`

### Task C5: Fast video held to the stock PPU, frame for frame

Design 6's `NesFastVideo` gate: every BlipToaster variant exact against fast, picture and PCM, with the old branch's
cases for resets, savestates, mid-frame changes, MMC5's in-frame flag and split, VRC6 CHR switches, the N163 /
UNROM-512 nametable alias, CHR-RAM DMA, `getMemory` writes and the sprite limit.

**Files:**
- Create: `native/test/NesFastVideo.test.cpp`
- Modify: `native/CMakeLists.txt`

- [ ] **Step 1: The test.** Create `native/test/NesFastVideo.test.cpp` with the Write tool: the text of
  `git -C /workspaces/handheld-perf show 041a9b072:packages/mesen/native/test/NesFastVideo.test.cpp` with these changes
  only:
  1. Line 1's `docs/handheld-perf-design.md section 4.2` becomes `docs/handheld-perf-design.md section 3.3`; lines 6-7
     ("risa, the case that proves ... is the local test-native/risa-fast-video.test.ts: BlipToaster never enables that
     IRQ.") become "risa, the case that proves MMC5's scanline IRQ stays on its dot under lite frames, is the risa
     repo's full run: BlipToaster never enables that IRQ."; the comment near old line 1410 that cites "the bound
     docs/handheld-perf-design.md states" cites "the bound docs/handheld-perf-design.md section 3.3 states".
  2. Every `<x>->debugTarget()->getPpuState()` and `<x>.debugTarget()->getPpuState()` becomes `ppuOf(<the system>)`
     (NesTwin.hpp's helper): `c.sys->debugTarget()->getPpuState()` -> `ppuOf(*c.sys)`,
     `t.b.sys->debugTarget()->getPpuState()` -> `ppuOf(*t.b.sys)`, `t.a.sys->...` -> `ppuOf(*t.a.sys)`; 19 places.
  Check: `diff <(git -C /workspaces/handheld-perf show 041a9b072:packages/mesen/native/test/NesFastVideo.test.cpp) native/test/NesFastVideo.test.cpp`
  shows only those lines. Register it in `native/CMakeLists.txt` SOURCES after `test/NesTriangleHold.test.cpp`:
  `test/NesFastVideo.test.cpp          # fast video against the stock PPU, picture and PCM, every BlipToaster build`,
  and extend the binary's header comment's second paragraph with "the speed knobs, and fast video and triangle hold
  held to the stock core by twin cores (NesTwin.hpp)" (rewrap at 120).
- [ ] **Step 2: It passes.** Rebuild; `build/bin/retroplug-mesen-test "[fast-video]"`. Expected: all pass (the old
  branch's numbers: every variant plans lite frames; VRC7 also converts some).
- [ ] **Step 3: It can fail.** Prove a mark is load-bearing: in `MesenNesSystem::setRemoveSpriteLimit` comment out
  (Edit) the `ppu->RpMarkDirty();` line, rebuild, run
  `build/bin/retroplug-mesen-test "the sprite-limit knob switched on a still screen reaches the fast picture"`: it
  must FAIL. Restore the line with Edit, rebuild, run it again: PASS. `git diff native/src` must then be empty.
- [ ] **Step 4: Gate.** `build/bin/retroplug-mesen-test` exits 0; full gate `ci: passed (linux-x64)`.
- [ ] **Step 5: Commit.**
  `git add native/test/NesFastVideo.test.cpp native/CMakeLists.txt && git commit -m "test(mesen): fast video publishes every picture the stock PPU does, and changes no sample"`

### Task C6: The knobs documented, and C's gate

**Files:**
- Modify: `README.md`

- [ ] **Step 1: The settings section.** In `README.md`, before `## The CLI tests`, add:
```markdown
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
  click when it parks or unparks. A triangle playing notes (period 2 or more) is sample-exact either way.
```
- [ ] **Step 2: C's gate.** Marker check: no output. Code-equivalence check with sha `041a9b072` over every core
  file this branch touched:
  `git diff --name-only c6ea66f -- deps/mesen/Core` as `<files>`: `same` for each. Full gate:
  `ci: passed (linux-x64)`; `git status --short test/` clean; `git diff c6ea66f -- test/cli/recorded-menu.json | grep '^+' | grep -c '"id"'`
  prints 4 (two rows in each of the two NES records).
- [ ] **Step 3: Commit.**
  `git add README.md && git commit -m "docs: the video and triangle speed knobs, and what each trades"`

**Hand-off to the risa repo (not a task here).** The old branch's 8a44e84f3 test (risa plays, is edited while playing,
stops and is edited stopped under `video` exact and fast: pictures identical but for design 3.3's torn lines, PCM
identical with `triangle: exact`) boots risa, which this repo does not carry and whose fixtures live in the risa
repo's local resources tree. It belongs in `/workspaces/RetroPlug-risa`'s `test/cli` as a resources-gated case run by
its full run (`RISA_RESOURCES=<dir> tools/ci.sh ...`, README there), against this branch's built pack with
`--pack <mesen folder>`. Its only needs from here are `getPpuState`'s fast counts and the `video` / `triangle` role
fields, both landed in C2 and C4. Its source is
`git -C /workspaces/handheld-perf show 8a44e84f3:packages/retroplug/test-native/risa-fast-video.test.ts`, which reads
`__RESOURCES_DIR__` and RetroPlug's internal helpers: the risa repo ports it to its SDK-only rules.

---

## Section E: PGO (linux-arm64 release leg)

### Task E1: `RETROPLUG_PGO` on the core and the wrapper

**Files:**
- Modify: `native/CMakeLists.txt`, `.gitignore`

- [ ] **Step 1: It does not exist yet.** Configure a scratch PGO dir and look for counters:
  `cmake -S . -B build-pgo -G Ninja -DCMAKE_BUILD_TYPE=Release -DRetroPlugSDK_DIR=$PWD/.retroplug-sdk/cmake -DRETROPLUG_PGO=gen && cmake --build build-pgo --target retroplug-mesen-pack -j$(nproc) && nm build-pgo/packs/mesen/0.4.0/native/linux-x64/rp-mesen.so | grep -c __gcov`
  (in the background). Expected: CMake warns `RETROPLUG_PGO` was not used, and the count is `0`: FAIL.
- [ ] **Step 2: The option.** In `native/CMakeLists.txt`, after the `option(RETROPLUG_MESEN_LTO ...)` line and before
  `add_subdirectory(...deps/mesen...)`, add:
```cmake

# --- PGO for the core and this package's wrapper (RETROPLUG_PGO; README, PGO), GCC only, off by default. One build
# directory, two phases, which tools/pgo-build.sh drives:
#   gen: compile mesen and retroplug-mesen with profile counters; tools/pgo/train.ts runs the pack on the SDK's
#        retroplug-cli, and each object's .gcda is written beside it when the CLI exits.
#   use: recompile them with that profile. -fprofile-partial-training keeps code the training never ran (other mappers,
#        other regions) at its normal optimisation instead of optimising it for size on a zero count.
# The flags also go on the link line of every binary that links the two archives (the pack's module, the test binary):
# in gen that is where libgcov comes from, and under RETROPLUG_MESEN_LTO the codegen and the profile read happen in
# lto1 at link time, so the two compose. Only ci.yml's linux-arm64 release leg and tools/cross-build.sh turn it on.
set(RETROPLUG_PGO "off" CACHE STRING "PGO for the Mesen core and the pack's wrapper: off | gen | use (GCC only)")
set_property(CACHE RETROPLUG_PGO PROPERTY STRINGS off gen use)
string(TOLOWER "${RETROPLUG_PGO}" _rp_mesen_pgo)
set(_rp_mesen_pgo_flags "")
if(NOT _rp_mesen_pgo STREQUAL "off")
    if(NOT CMAKE_C_COMPILER_ID STREQUAL "GNU" OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        message(FATAL_ERROR "RETROPLUG_PGO=${RETROPLUG_PGO} needs GCC, but this configure uses C "
                            "'${CMAKE_C_COMPILER_ID}' and C++ '${CMAKE_CXX_COMPILER_ID}': configure with GCC, or leave "
                            "RETROPLUG_PGO off")
    endif()
    if(_rp_mesen_pgo STREQUAL "gen")
        # single: plain counters. The training session steps one core on one thread, so none is lost, and they are
        # cheaper than atomic ones.
        set(_rp_mesen_pgo_flags -fprofile-generate -fprofile-update=single)
    elseif(_rp_mesen_pgo STREQUAL "use")
        # correction: tolerate the counters' lossy sums. missing-profile: every other object on a consumer's link line
        # has no profile, which is expected.
        set(_rp_mesen_pgo_flags -fprofile-use -fprofile-correction -fprofile-partial-training -Wno-missing-profile)
    else()
        message(FATAL_ERROR "RETROPLUG_PGO must be off, gen or use (got '${RETROPLUG_PGO}')")
    endif()
    message(STATUS "RETROPLUG_PGO ${_rp_mesen_pgo}: ${_rp_mesen_pgo_flags}")
endif()
# The phase on one target: PRIVATE compile options carry the counters (gen) or the profile read (use); INTERFACE link
# options put the same flags on every binary that links it.
function(rp_mesen_pgo_target target)
    if(_rp_mesen_pgo_flags)
        target_compile_options(${target} PRIVATE ${_rp_mesen_pgo_flags})
        target_link_options(${target} INTERFACE ${_rp_mesen_pgo_flags})
    endif()
endfunction()
```
  after `add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../deps/mesen ${CMAKE_BINARY_DIR}/deps/mesen)` add
  `rp_mesen_pgo_target(mesen)`, and after the `target_link_libraries(retroplug-mesen ...)` block add
  `rp_mesen_pgo_target(retroplug-mesen)` (a target defined in another directory takes `target_compile_options` and
  `target_link_options` too). In `.gitignore`, after `build-all-off/` add the comment line
  `# tools/pgo-build.sh's build dir, and the local cross path's (tools/cross-build.sh, plain and with --pgo)` and then
  `build-pgo/`, `build-cross/` and `build-cross-pgo/`, one per line.
- [ ] **Step 3: It works.** Re-run Step 1's command: count above 0. Then
  `cmake -S . -B build-pgo -DRETROPLUG_PGO=bogus` fails with `RETROPLUG_PGO must be off, gen or use`;
  `cmake -S . -B build-pgo -DRETROPLUG_PGO=off && cmake --build build-pgo --target retroplug-mesen-pack -j$(nproc) && nm build-pgo/packs/mesen/0.4.0/native/linux-x64/rp-mesen.so | grep -c __gcov`
  prints `0`. `grep RETROPLUG_PGO build/CMakeCache.txt` after a full gate says `off` (CI's legs are unprofiled).
- [ ] **Step 4: Gate.** Full gate: `ci: passed (linux-x64)`.
- [ ] **Step 5: Commit.**
  `git add native/CMakeLists.txt .gitignore && git commit -m "build(pgo): RETROPLUG_PGO, gen and use on the Mesen core and its wrapper"`

### Task E2: The training workload

**Files:**
- Create: `tools/pgo/train.ts`, `tools/pgo/bundle.mjs`
- Modify: `tools/ci.sh` (typecheck include), `tsconfig.json` (include)

- [ ] **Step 1: The bundler.** Create `tools/pgo/bundle.mjs`:
```js
// Bundles a session script (tools/pgo/train.ts and what it imports) into one ES module that the SDK's retroplug-cli
// runs by path, with the esbuild the SDK installed (tools/fetch-sdk.sh). `retroplug-cli` stays an import the CLI
// serves. By path rather than `retroplug-cli run`: that spawns a second copy of the CLI, which an aarch64 CLI under
// qemu-user cannot do without binfmt.
//
//   node tools/pgo/bundle.mjs <sdk dir> <entry .ts> <out .js>
import { createRequire } from "node:module";
import path from "node:path";

const [sdk, entry, out] = process.argv.slice(2);
if (!sdk || !entry || !out) {
  console.error("usage: node tools/pgo/bundle.mjs <sdk dir> <entry .ts> <out .js>");
  process.exit(2);
}
const esbuild = createRequire(path.resolve(sdk, "package.json"))("esbuild");
await esbuild.build({
  entryPoints: [entry],
  outfile: out,
  bundle: true,
  format: "esm",
  platform: "neutral",
  target: "es2022",
  external: ["retroplug-cli"],
  logLevel: "warning",
});
```
- [ ] **Step 2: The workload.** Create `tools/pgo/train.ts`:
```ts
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
//   RP_PGO_ROMS=<dir> a local folder whose .nes, .sms and .gg files (at any depth) join the workload, played from
//                     power-on with no input
// Every scenario also prints `PGO-HASH {json}`: its PCM's FNV-1a 64, which a profile must never move.
import { runSession, type Session } from "retroplug-cli";
import { buildSmsMetronomeSav, pokeMetronomeIntoWram, SMS_SYNC_OFF, WRAM_BASE } from "../../test/parity/smsSyncSong.js";

declare const tjs: { env: Record<string, string> };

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
  advance(s: Session, chunk: number): void;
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

/** `path` copied under the config folder as `name`, with its sibling .sav when `withSav` and it has one: a battery cart
 *  is never booted where it lives, since a rebuild flushes into the sibling. */
function copyRom(s: Session, path: string, name: string, withSav: boolean): string {
  const bytes = s.backend.readFile(path);
  if (!bytes) throw new Error(`cannot read ${path} (run from the repo's root)`);
  const dst = `${s.backend.configDir()}/pgo-roms/${name}`;
  if (!s.backend.writeFile(dst, bytes)) throw new Error(`cannot write ${dst}`);
  const sav = withSav ? s.backend.readFile(`${stem(path)}.sav`) : null;
  if (sav && !s.backend.writeFile(`${stem(dst)}.sav`, sav)) throw new Error(`cannot write ${stem(dst)}.sav`);
  return dst;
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
        advance: (s, chunk) => {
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
        const rom = copyRom(s, `test/roms/smsggdj_v0_45.${machine}`, `${machine}-smsggdj_v0_45.${machine}`, false);
        if (!s.backend.writeFile(`${stem(rom)}.sav`, buildSmsMetronomeSav(SMS_SYNC_OFF)))
          throw new Error(`${name}: cannot write its battery`);
        return add(s, rom, NO_KNOBS, name);
      },
      prepare: (s, id) => {
        renderMs(s, SMS_BOOT_MS);
        const caps = {
          writeCpu: (_: number, addr: number, v: number) => s.project.systems.writeRam(id, addr - WRAM_BASE, Uint8Array.of(v)),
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

/** Every .nes, .sms and .gg under RP_PGO_ROMS, played from power-on: a NES under both knob sets, the others as they
 *  are. Local only: no ROM is named here. */
function romScenarios(s: Session): Scenario[] {
  if (!ROMS) return [];
  const files: string[] = [];
  const walk = (dir: string): void => {
    for (const entry of s.backend.listDir(dir)) {
      if (entry.endsWith("/")) walk(`${dir}/${entry.slice(0, -1)}`);
      else if (/\.(nes|sms|gg)$/i.test(entry)) files.push(`${dir}/${entry}`);
    }
  };
  walk(ROMS.replace(/\/+$/, ""));
  const out: Scenario[] = [];
  files.sort().forEach((path, i) => {
    const relative = path.slice(ROMS.replace(/\/+$/, "").length + 1);
    const isNes = /\.nes$/i.test(path);
    for (const k of isNes ? [NES_FAST, NES_EXACT] : [NO_KNOBS]) {
      const name = `roms/${relative}/${k.name}`;
      out.push({
        name,
        knobs: k,
        expectAudio: false,
        checkFastVideo: false,
        open: (sess) => add(sess, copyRom(sess, path, `rom${i}-${path.slice(path.lastIndexOf("/") + 1)}`, true), k, name),
        prepare: (sess) => renderMs(sess, NES_BOOT_MS),
        advance: () => {},
      });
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
      const live = s.project.systems.adopt({ core: view.core, romPath: view.romPath, roles: view.roles }, { stateBytes: state });
      if (live == null) throw new Error(`${sc.name}: the savestate did not boot for pass ${pass}`);
      const chunks: Float32Array[] = [];
      const t0 = Date.now();
      for (let chunk = 0; chunk < CHUNKS; chunk++) {
        sc.advance(s, chunk);
        const pcm = s.audio.renderAudio(CHUNK_MS);
        chunks.push(pcm);
        peak = Math.max(peak, peakOf(pcm));
      }
      best = Math.min(best, Date.now() - t0);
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
      // xrt: emulated ms per wall ms (load is 100 / xrt). weight is the corpus weight, not the repeat count.
      const xrt = audioMs / Math.max(best, 1);
      console.log(`PGO ${JSON.stringify({ scenario: sc.name, weight: sc.knobs.weight, audioMs, wallMs: best, xrt, hash })}`);
    } else {
      console.log(`PGO-TRAINED ${sc.name}`);
    }
    console.log(`PGO-HASH ${JSON.stringify({ scenario: sc.name, hash })}`);
  }
  console.log(`PGO-DONE ${ran} scenarios`);
});
```
- [ ] **Step 3: Typecheck it with the rest.** `tools/ci.sh`: in the `node -e` that writes `$build/tsconfig.json`, the
  include becomes `include: [p.join(h, "ts"), p.join(h, "examples"), p.join(h, "tools", "pgo")]`; `tsconfig.json`'s
  include becomes `["ts", "examples", "tools/pgo"]`. Run `npm run typecheck`. Expected: exit 0 (fix type errors in
  train.ts; `PpuState.fastLite` is API 7's).
- [ ] **Step 4: It runs on a plain build, and agrees with itself.** With the pack built by the last full gate:
```
mkdir -p .superpowers/handheld-perf && node tools/pgo/bundle.mjs .retroplug-sdk tools/pgo/train.ts .superpowers/handheld-perf/train.js && for n in 1 2; do H=$PWD/.superpowers/handheld-perf/home$n; RETROPLUG_NO_BUNDLED_PACKS=1 RETROPLUG_PACKS_DIR=$H/packs RETROPLUG_PACKS_CACHE_DIR=$H/packs-cache RETROPLUG_USER_CONFIG_DIR=$H/config RETROPLUG_DETERMINISTIC=1 RP_PGO_MEASURE=1 RP_PGO_MS=500 .retroplug-sdk/bin/retroplug-cli --pack build/packs/mesen/0.4.0 .superpowers/handheld-perf/train.js > .superpowers/handheld-perf/run$n.log 2>&1; echo "exit $?"; done; grep -c '^PGO {' .superpowers/handheld-perf/run1.log; tail -1 .superpowers/handheld-perf/run1.log; diff <(grep '^PGO-HASH' .superpowers/handheld-perf/run1.log) <(grep '^PGO-HASH' .superpowers/handheld-perf/run2.log) && echo HASHES-SAME
```
  Expected: `exit 0` twice, `14` measured scenarios, the last line `PGO-DONE 14 scenarios`, and `HASHES-SAME`. Then
  the `RP_PGO_ROMS` walk: copy `test/roms/bliptoaster.nes` to `.superpowers/handheld-perf/roms/a/x.nes` (`cp`, an
  untracked scratch file), run once more with `RP_PGO_ROMS=$PWD/.superpowers/handheld-perf/roms RP_PGO_ONLY=roms/` in
  front: two scenarios, `roms/a/x.nes/fast` and `roms/a/x.nes/exact`, `PGO-DONE 2 scenarios`.
- [ ] **Step 5: Gate.** Full gate (`ci.sh` now typechecks tools/pgo): `ci: passed (linux-x64)`.
- [ ] **Step 6: Commit.**
  `git add tools/pgo/train.ts tools/pgo/bundle.mjs tools/ci.sh tsconfig.json && git commit -m "tools(pgo): the training workload, BlipToaster's six builds and smsggdj on both machines"`

### Task E3: The speed table

**Files:**
- Create: `tools/pgo/report.mjs`

- [ ] **Step 1: Fixtures that must fail.** Write three scratch logs under `.superpowers/handheld-perf/report/` (Write
  tool): `off.log` with lines
  `PGO {"scenario":"a","weight":2,"audioMs":1500,"wallMs":1000,"xrt":1.5,"hash":"h1"}` and
  `PGO {"scenario":"b","weight":1,"audioMs":1500,"wallMs":1000,"xrt":1.5,"hash":"h2"}`; `slow.log` the same with `b`'s
  `xrt` 1.3; `moved.log` the same as `off.log` with `a`'s hash `h9`. Also `gen.log` with
  `PGO-HASH {"scenario":"a","hash":"h1"}` and `use.log` with `PGO-HASH {"scenario":"a","hash":"h1"}`.
- [ ] **Step 2: Create `tools/pgo/report.mjs`:**
```js
// The PGO speed table (tools/pgo-build.sh): tools/pgo/train.ts's measured scenarios on the plain build (off) and on the
// profiled one (use), side by side, with the audio-weighted total. It exits 1 when any scenario's PCM moved (a profile
// changes speed only, never output) or when one got more than REGRESSION slower (a profile that does not cover that
// scenario's code: widen the corpus there). Below REGRESSION a difference is scheduler noise.
//
//   node tools/pgo/report.mjs <off.log> <use.log>
//   node tools/pgo/report.mjs --hashes <a.log> <b.log>    the PCM hashes only (a cross build, run under emulation)
import fs from "node:fs";

const REGRESSION = 0.03;

/** Each `<tag> {json}` line of `path`, by scenario. */
function rows(path, tag) {
  const out = new Map();
  for (const line of fs.readFileSync(path, "utf8").split("\n")) {
    if (!line.startsWith(`${tag} {`)) continue;
    const row = JSON.parse(line.slice(tag.length + 1));
    out.set(row.scenario, row);
  }
  if (out.size === 0) throw new Error(`${path} holds no '${tag} {' line`);
  return out;
}

/** The scenarios whose hash differs or that only one side ran. */
function moved(a, b) {
  const out = [];
  for (const name of new Set([...a.keys(), ...b.keys()])) {
    const x = a.get(name);
    const y = b.get(name);
    if (!x || !y) out.push(`${name}: only in ${x ? "the first" : "the second"} log`);
    else if (x.hash !== y.hash) out.push(`${name}: ${x.hash} != ${y.hash}`);
  }
  return out;
}

/** The audio-weighted xRT of a set of rows: the configuration's own total, not a mean of means. */
function weighted(list) {
  let audio = 0;
  let wall = 0;
  for (const r of list) {
    audio += r.audioMs * Math.max(1, r.weight);
    wall += (r.audioMs / r.xrt) * Math.max(1, r.weight);
  }
  return wall > 0 ? audio / wall : 0;
}

const args = process.argv.slice(2);
if (args[0] === "--hashes") {
  if (args.length !== 3) throw new Error("usage: node tools/pgo/report.mjs --hashes <a.log> <b.log>");
  const changed = moved(rows(args[1], "PGO-HASH"), rows(args[2], "PGO-HASH"));
  for (const line of changed) console.log(`CHANGED ${line}`);
  console.log(changed.length ? `PGO changed the audio in ${changed.length} scenario(s)` : "PCM identical");
  process.exit(changed.length ? 1 : 0);
}
if (args.length !== 2) throw new Error("usage: node tools/pgo/report.mjs <off.log> <use.log>");
const off = rows(args[0], "PGO");
const use = rows(args[1], "PGO");
const names = [...new Set([...off.keys(), ...use.keys()])].sort();
const width = names.reduce((w, n) => Math.max(w, n.length), "weighted total".length);
const num = (x) => (x === undefined ? "    n/a" : x.toFixed(2).padStart(7));
const pct = (d) => `${d >= 0 ? "+" : ""}${(d * 100).toFixed(1)}%`.padStart(8);
console.log(`${"scenario".padEnd(width)}      off      use    change`);
const slower = [];
for (const name of names) {
  const a = off.get(name);
  const b = use.get(name);
  if (!a || !b) {
    console.log(`${name.padEnd(width)}  ${num(a?.xrt)}  ${num(b?.xrt)}         -`);
    continue;
  }
  const delta = b.xrt / a.xrt - 1;
  console.log(`${name.padEnd(width)}  ${num(a.xrt)}  ${num(b.xrt)}  ${pct(delta)}`);
  if (delta < -REGRESSION) slower.push(`${name} (${pct(delta).trim()})`);
}
const a = weighted([...off.values()]);
const b = weighted([...use.values()]);
console.log(`${"weighted total".padEnd(width)}  ${num(a)}  ${num(b)}  ${a > 0 ? pct(b / a - 1) : "        -"}`);
const changed = moved(off, use);
for (const line of slower) console.log(`SLOWER ${line}`);
for (const line of changed) console.log(`CHANGED ${line}`);
if (slower.length) console.log(`${slower.length} scenario(s) more than ${REGRESSION * 100}% slower: widen the corpus there`);
if (changed.length) console.log(`PGO changed the audio in ${changed.length} scenario(s); it must change speed only`);
process.exit(slower.length || changed.length ? 1 : 0);
```
- [ ] **Step 3: It judges the fixtures.** With `R=.superpowers/handheld-perf/report`:
  `node tools/pgo/report.mjs $R/off.log $R/off.log; echo $?` -> table, `0`;
  `node tools/pgo/report.mjs $R/off.log $R/slow.log; echo $?` -> `SLOWER b (-13.3%)`, `1`;
  `node tools/pgo/report.mjs $R/off.log $R/moved.log; echo $?` -> `CHANGED a: h1 != h9`, `1`;
  `node tools/pgo/report.mjs --hashes $R/gen.log $R/use.log; echo $?` -> `PCM identical`, `0`.
- [ ] **Step 4: Commit.**
  `git add tools/pgo/report.mjs && git commit -m "tools(pgo): the off-against-use speed table, failing on a slower scenario or moved PCM"`

### Task E4: `tools/pgo-build.sh`

**Files:**
- Create: `tools/pgo-build.sh` (executable: after Write, `git add --chmod=+x` at commit time)
- Modify: `README.md`

- [ ] **Step 1: Create `tools/pgo-build.sh`:**
```bash
#!/usr/bin/env bash
# PGO for the Mesen core and the pack's wrapper (RETROPLUG_PGO, native/CMakeLists.txt; README, PGO): every phase in ONE
# build directory, so each object's .gcda lands beside it and the use build reads what the gen build's training wrote.
# The training is tools/pgo/train.ts, a session on the SDK's retroplug-cli with the built pack as its one pack.
#
#   tools/pgo-build.sh <sdk dir> <build dir> [--roms <dir>] [--toolchain <file>]
#
#   1. off  configure, build, train timed: the baseline (same directory and flags, no profile)
#   2. gen  configure, build, train: the profile (an instrumented build's timing means nothing)
#   3. use  configure, build, then prove the switch: no __gcov symbol left in the module, and a hot object that differs
#           from the same compile with its profile out of reach
#   4. use  train timed again: tools/pgo/report.mjs's table, which fails when a scenario got slower or any scenario's
#           PCM moved
#
# --roms adds every .nes, .sms and .gg under <dir> to the training (local ROMs; this repo names none). The build dir is
# left configured for use, so tools/ci.sh run on it next tests and packs the profiled pack (ci.yml's linux-arm64
# release leg). RETROPLUG_MESEN_LTO=1 builds every phase with LTO, as tools/ci.sh does.
#
# --toolchain names a cross toolchain file (tools/cross-build.sh passes cmake/toolchains/aarch64-cortex-a53.cmake): the
# build dir must be new or already that cross build's, and the training runs the SDK's aarch64 retroplug-cli under
# qemu-aarch64-static, with QEMU_LD_PREFIX naming an arm64 root that holds the CLI's shared libraries (README, The local
# cross path). Emulated time is not device time, so a cross run skips phase 1 and the table, and holds the use build's
# PCM to the gen build's instead.
#
# Env: RP_PGO_MS (the measured window per pass), RP_PGO_ONLY (a scenario-name filter, for iterating).
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
usage="usage: tools/pgo-build.sh <sdk dir> <build dir> [--roms <dir>] [--toolchain <file>]"
sdk="$(cd "${1:?$usage}" && pwd)"
mkdir -p "${2:?$usage}"
build="$(cd "$2" && pwd)"
shift 2
roms=""
toolchain=""
while [ $# -gt 0 ]; do
	case "$1" in
		--roms) roms="$(cd "${2:?$usage}" && pwd)"; shift 2 ;;
		--toolchain) toolchain="$(cd "$(dirname "${2:?$usage}")" && pwd)/$(basename "$2")"; shift 2 ;;
		*) echo "$usage" >&2; exit 2 ;;
	esac
done
# json <file> <member>: one member of a JSON file.
json() {
	node -e 'console.log(require(require("path").resolve(process.argv[1]))[process.argv[2]])' "$1" "$2"
}

[ -f "$sdk/retroplug-sdk.json" ] || { echo "pgo: $sdk is not a RetroPlug SDK (no retroplug-sdk.json)" >&2; exit 2; }
platform="$(json "$sdk/retroplug-sdk.json" platform)"
case "$platform" in
	linux-*) ;;
	*) echo "pgo: RETROPLUG_PGO is GCC's, and $sdk is a $platform SDK" >&2; exit 2 ;;
esac
version="$(json "$here/pack.json" version)"
pack="$build/packs/mesen/$version"
module="$pack/native/$platform/rp-mesen.so"
jobs="$(getconf _NPROCESSORS_ONLN)"

runner=()
if [ -n "$toolchain" ]; then
	command -v qemu-aarch64-static >/dev/null || {
		echo "pgo: qemu-aarch64-static not found (apt-get install qemu-user-static)" >&2
		exit 2
	}
	if [ -z "${QEMU_LD_PREFIX:-}" ] || [ ! -d "$QEMU_LD_PREFIX" ]; then
		echo "pgo: set QEMU_LD_PREFIX to an arm64 root holding retroplug-cli's shared libraries" \
			"(README, The local cross path)" >&2
		exit 2
	fi
	runner=(qemu-aarch64-static)
elif [ "$platform" = linux-arm64 ] && [ "$(uname -m)" != aarch64 ]; then
	echo "pgo: a linux-arm64 SDK on a $(uname -m) host is a cross build: use tools/cross-build.sh --pgo" >&2
	exit 2
fi

configure() { # configure <off|gen|use>
	local args=(-S "$here" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release "-DRetroPlugSDK_DIR=$sdk/cmake"
		"-DRETROPLUG_PGO=$1" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON)
	if [ -n "$toolchain" ]; then args+=("-DCMAKE_TOOLCHAIN_FILE=$toolchain"); fi
	if [ "${RETROPLUG_MESEN_LTO:-0}" = 1 ]; then args+=(-DRETROPLUG_MESEN_LTO=ON); fi
	cmake "${args[@]}"
}

build() {
	cmake --build "$build" --target retroplug-mesen-pack -j "$jobs"
}

# The profile counters in the module: more than 0 in gen, 0 in use. -Wno-missing-profile keeps a use build silent
# either way, so this is what says the phase really switched.
gcov_symbols() { nm "$module" 2>/dev/null | grep -c __gcov || true; }

# One training run from the repo's root (the ROM paths are relative to it), with the built version folder as the one
# pack and nothing of the user's, and the cores powered on in a fixed state so two builds' runs compare.
home="$build/pgo-home"
train() { # train <0|1: measure> <log>
	rm -rf "$home"
	mkdir -p "$home"
	(cd "$here" && env RETROPLUG_NO_BUNDLED_PACKS=1 RETROPLUG_PACKS_DIR="$home/packs" \
		RETROPLUG_PACKS_CACHE_DIR="$home/packs-cache" RETROPLUG_USER_CONFIG_DIR="$home/config" \
		RETROPLUG_DETERMINISTIC=1 RP_PGO_MEASURE="$1" RP_PGO_ROMS="$roms" \
		${runner[@]+"${runner[@]}"} "$sdk/bin/retroplug-cli" --pack "$pack" "$build/pgo/train.js") | tee "$2"
}

# Recompile one profiled object with its OWN recorded command, -o (and -MF) moved to a scratch path. GCC names the
# profile after the object it writes, so this compile finds no .gcda: same compiler, flags and source, and the only
# difference from the build's object is whether the profile reached it.
control_object() { # control_object <absolute object path> <scratch .o>
	node -e '
		const fs = require("fs"), path = require("path"), cp = require("child_process");
		const [db, obj, out] = process.argv.slice(1);
		const entry = JSON.parse(fs.readFileSync(db, "utf8")).find((c) => {
			const o = c.output || (/ -o ([^ ]+)/.exec(c.command) || [])[1];
			return o !== undefined && path.resolve(c.directory, o) === obj;
		});
		if (!entry) { console.error("no compile command for " + obj + " in " + db); process.exit(2); }
		const cmd = entry.command.replace(/ -o [^ ]+/, " -o " + out).replace(/-MF [^ ]+/, "-MF " + out + ".d");
		const r = cp.spawnSync("bash", ["-c", cmd], { cwd: entry.directory, stdio: ["ignore", "ignore", "inherit"] });
		process.exit(r.status === null ? 1 : r.status);
	' "$build/compile_commands.json" "$1" "$2"
}

# At least one of the five most-counted objects (the largest .gcda files) compiles differently from the same compile
# with its profile out of reach.
profile_read() {
	local obj
	while read -r obj; do
		obj="${obj%.gcda}.o"
		control_object "$obj" "$build/pgo-control.o" || { echo "pgo: the control compile of $obj failed" >&2; return 1; }
		if ! cmp -s "$obj" "$build/pgo-control.o"; then
			echo "    ${obj#"$build"/}: differs from the same compile without its profile"
			rm -f "$build/pgo-control.o" "$build/pgo-control.o.d"
			return 0
		fi
		echo "    ${obj#"$build"/}: identical with and without its profile"
	done < <(find "$build" -name '*.gcda' -printf '%s\t%p\n' | sort -rn | head -5 | cut -f2)
	echo "pgo: no profiled object changed: the use build read no profile" >&2
	return 1
}

mkdir -p "$build/pgo"
node "$here/tools/pgo/bundle.mjs" "$sdk" "$here/tools/pgo/train.ts" "$build/pgo/train.js"

if [ -z "$toolchain" ]; then
	echo "==> 1/4 off: the baseline"
	configure off
	build
	train 1 "$build/pgo/off.log"
else
	echo "==> 1/4 off: skipped (a cross build is timed on the device)"
fi

echo "==> 2/4 gen: instrument and train"
# A profile left from an older tree would be a mismatch, not data: every gen starts from no counters.
find "$build" -name '*.gcda' -delete
configure gen
build
n="$(gcov_symbols)"
echo "    __gcov symbols in the module: $n"
[ "$n" -gt 0 ] || { echo "pgo: the gen module carries no profile counters" >&2; exit 1; }
train 0 "$build/pgo/gen.log"
n="$(find "$build" -name '*.gcda' | wc -l)"
echo "    $n .gcda files written"
[ "$n" -gt 0 ] || { echo "pgo: the training wrote no profile (did the CLI exit normally?)" >&2; exit 1; }

echo "==> 3/4 use: build with the profile"
configure use
build
n="$(gcov_symbols)"
echo "    __gcov symbols in the module: $n"
[ "$n" -eq 0 ] || { echo "pgo: the use module still carries profile counters" >&2; exit 1; }
profile_read

if [ -z "$toolchain" ]; then
	echo "==> 4/4 use: measure against off"
	train 1 "$build/pgo/use.log"
	node "$here/tools/pgo/report.mjs" "$build/pgo/off.log" "$build/pgo/use.log"
else
	echo "==> 4/4 use: the PCM against gen's (no timing under emulation)"
	train 0 "$build/pgo/use-hash.log"
	node "$here/tools/pgo/report.mjs" --hashes "$build/pgo/gen.log" "$build/pgo/use-hash.log"
fi
echo "pgo: built $pack"
```
- [ ] **Step 2: Its refusals.** `bash -n tools/pgo-build.sh` (exit 0); `tools/pgo-build.sh; echo $?` prints the usage
  and `2`; `tools/pgo-build.sh .retroplug-sdk build-pgo --bogus; echo $?` prints the usage and `2`.
- [ ] **Step 3: It completes on this host.** `tools/pgo-build.sh .retroplug-sdk build-pgo` in the background (three
  builds and three training runs; LTO off). Expected: the four phase headers; gen with `__gcov` above 0 and `.gcda`
  files written; use with `__gcov symbols in the module: 0` and a `differs from the same compile without its
  profile` line; the table with no `SLOWER` and no `CHANGED` line; last line `pgo: built .../build-pgo/packs/mesen/0.4.0`;
  exit 0. A `SLOWER` line on a quiet machine is a real finding: rerun once; if it persists, report it with the table
  (do not loosen REGRESSION).
- [ ] **Step 4: The README.** In `README.md`, after the `## How it builds` section, add:
```markdown
## PGO

`RETROPLUG_PGO` (`off`, the default, `gen` or `use`; `native/CMakeLists.txt`, GCC only) profiles the Mesen core and
the pack's wrapper. `tools/pgo-build.sh <sdk dir> <build dir> [--roms <dir>]` runs every phase in one build
directory: a plain build timed, a `gen` build trained, a `use` build, and the `use` build timed again. The training is
`tools/pgo/train.ts`, a session on the SDK's `retroplug-cli` with the built pack as its one pack: the six BlipToaster
builds (`test/roms`) driven by MIDI under the handheld's knob set (`video: fast`, `triangle: hold`, twice the
weight) and the exact one, smsggdj on the Master System and the Game Gear playing a song, and every `.nes`, `.sms` and
`.gg` under `--roms` (local ROMs) played from power-on. The script proves the switch (no profile counter left in the
`use` module, and a hot object that compiles differently without its profile), then prints a before/after speed table
per scenario (`tools/pgo/report.mjs`) and fails on a scenario more than 3% slower or on any scenario whose PCM moved: a
profile changes speed only.

Only `ci.yml`'s linux-arm64 leg is profiled, on a tag or a dry run: it runs `tools/pgo-build.sh .retroplug-sdk build-ci`
and then `tools/ci.sh`, which tests and packs that `use` build. linux-x64 holds the exact-byte parity goldens and stays
unprofiled, as do macOS (Clang) and Windows (MSVC).
```
- [ ] **Step 5: Commit.**
  `git add --chmod=+x tools/pgo-build.sh && git add README.md && git commit -m "tools(pgo): tools/pgo-build.sh, four phases in one build dir"`
  (`git add --chmod=+x` sets the mode in the index; then `git ls-files -s tools/pgo-build.sh` shows `100755`.)

### Task E5: The linux-arm64 release leg is profiled, and held to muOS's glibc

**Files:**
- Create: `tools/check-glibc-floor.sh` (executable)
- Modify: `.github/workflows/ci.yml`, `README.md`

- [ ] **Step 1: The floor check.** Create `tools/check-glibc-floor.sh`:
```bash
#!/usr/bin/env bash
# Holds a built Linux pack's native module to a glibc floor: `readelf -V` on it must name no GLIBC_ version above <max>,
# 2.38 by default (muOS's glibc on the Anbernic handheld), or the module would not load there. ci.yml's linux-arm64 leg
# and tools/cross-build.sh run it.
#
#   tools/check-glibc-floor.sh <pack version folder> [<max glibc>]     e.g. build-ci/packs/mesen/0.4.0
set -euo pipefail

dir="${1:?usage: tools/check-glibc-floor.sh <pack version folder> [<max glibc>]}"
max="${2:-2.38}"
shopt -s nullglob
modules=("$dir"/native/linux-*/*.so)
[ ${#modules[@]} -gt 0 ] || { echo "glibc-floor: no Linux module under $dir/native" >&2; exit 2; }
status=0
for m in "${modules[@]}"; do
	top="$(readelf -V "$m" | grep -oE 'GLIBC_[0-9]+(\.[0-9]+)+' | cut -d_ -f2 | sort -uV | tail -1)"
	if [ -n "$top" ] && [ "$(printf '%s\n%s\n' "$top" "$max" | sort -V | tail -1)" != "$max" ]; then
		echo "glibc-floor: $m needs GLIBC_$top, above $max" >&2
		status=1
	else
		echo "glibc-floor: $m needs at most GLIBC_${top:-none} (floor $max)"
	fi
done
exit $status
```
- [ ] **Step 2: It judges.** `bash tools/check-glibc-floor.sh build/packs/mesen/0.4.0; echo $?` -> `needs at most
  GLIBC_2.38`, `0`; with `2.33` as the second argument -> `needs GLIBC_2.38, above 2.33`, `1`; on an empty dir under
  `.superpowers/handheld-perf/` -> `2`.
- [ ] **Step 3: `ci.yml`.** Three Edits:
  1. Before `- name: Set up the signing keychain (macOS)` (right after `Fetch the pinned SDK`), add:
```yaml
      # The handheld and Raspberry Pi target is the one profiled leg (README, PGO): on a tag or a dry run this runner
      # trains the pack with tools/pgo-build.sh, which leaves build-ci configured for the profile, so the next build step's
      # tools/ci.sh tests and packs the profiled build. It fails the release if the profile moved any scenario's PCM.
      - name: Profile the pack (linux-arm64 release)
        if: matrix.platform == 'linux-arm64' && (startsWith(github.ref, 'refs/tags/v') || inputs.dry_run)
        run: tools/pgo-build.sh .retroplug-sdk build-ci
```
  2. After the `Compile-out proof (consoles OFF, -O0)` step, add:
```yaml
      # muOS ships glibc 2.38: a module that needs a newer symbol would not load on the handheld.
      - name: Hold the module to muOS's glibc (linux-arm64)
        if: matrix.platform == 'linux-arm64'
        shell: bash
        run: tools/check-glibc-floor.sh "build-ci/packs/mesen/$(node -p 'require("./pack.json").version')"
```
  3. In the release job's notes, after the `echo "- Built against the RetroPlug SDK at commit \`$sdk\`"` line, add
     `echo "- Profile-guided (PGO): linux-arm64 only; linux-x64, macOS and Windows are not profiled"`.
  Also extend the file's header comment: after "every leg checks the tag against pack.json's version, builds with LTO
  and the macOS leg must sign;" insert " the linux-arm64 leg is trained and built with PGO (tools/pgo-build.sh);" and
  add a sentence "The linux-arm64 leg also holds its module to muOS's glibc 2.38 (tools/check-glibc-floor.sh)." (rewrap).
  No YAML parser is installed here, so check by eye: `grep -n "pgo-build\|check-glibc-floor\|Profile-guided" .github/workflows/ci.yml`
  shows the three additions, each new step indented as its neighbours (6 spaces before `- name`, 8 before `if:` and
  `run:`), and `git diff .github/workflows/ci.yml` contains no tab character (`git diff .github/workflows/ci.yml | grep -cP '\t'` prints 0).
- [ ] **Step 4: The README.** In `## Cutting a release`, after "builds with LTO and the macOS leg must sign;" insert
  " the linux-arm64 leg is profiled (see PGO) and held to muOS's glibc 2.38 (`tools/check-glibc-floor.sh`);".
- [ ] **Step 5: Commit.**
  `git add --chmod=+x tools/check-glibc-floor.sh && git add .github/workflows/ci.yml README.md && git commit -m "ci: PGO on the linux-arm64 release leg, and its module held to muOS's glibc"`
- [ ] **Step 6 (controller, after push):** a `ci.yml` `workflow_dispatch` with `dry_run` builds, tests and packs the
  PGO'd linux-arm64 leg with the PCM hashes identical (design 6, E's gate). Not the implementer's: it needs a push.

---

## Section X: the local cross path (the device dev loop)

### Task X1: The cross toolchain and qemu on this machine (no commit)

Findings when this plan was written: `gcc-13`/`g++-13` 13.3.0 are installed (and are the default `cc`/`c++`);
`aarch64-linux-gnu-gcc-13`, `aarch64-linux-gnu-g++-13`, `libc6-dev-arm64-cross` and `qemu-aarch64-static` are not;
apt's package lists are empty (`apt-cache policy` knows no candidate until `apt-get update`); the sources include
`universe`; `sudo -n` works; `binfmt_misc` is not mounted in the container, so an aarch64 binary runs only through
`qemu-aarch64-static` named explicitly, never by `execve` (hence the training session runs by path, never through
`retroplug-cli run` or `test`, which spawn children).

**Files:** none (system packages, and an untracked arm64 root under `.superpowers/`).

- [ ] **Step 1: Install.**
  `sudo apt-get update && sudo apt-get install -y --no-install-recommends g++-13-aarch64-linux-gnu libc6-dev-arm64-cross qemu-user-static`
  Then `aarch64-linux-gnu-g++-13 --version | head -1` (13.x) and `qemu-aarch64-static --version | head -1`. A
  postinst warning about binfmt is expected in a container and harmless.
- [ ] **Step 2: An arm64 root for the CLI's libraries** (`libffi.so.8`, `libasound.so.2`, `libstdc++`, `libgcc_s`,
  glibc and its loader). Add arm64 to apt through Ubuntu's ports mirror, then download and unpack the five packages
  (not installed: extracted into a folder):
```
sudo dpkg --add-architecture arm64
sudo cp /etc/apt/sources.list.d/ubuntu.sources /etc/apt/sources.list.d/ubuntu.sources.orig
```
  Edit `/etc/apt/sources.list.d/ubuntu.sources` (a system file; `sudo` with the Edit tool is not possible, so write the
  new content with `sudo tee`): add the line `Architectures: amd64` to each of its two stanzas. Create
  `/etc/apt/sources.list.d/ubuntu-ports-arm64.sources` with:
```
Types: deb
URIs: http://ports.ubuntu.com/ubuntu-ports/
Suites: noble noble-updates noble-security
Components: main universe
Architectures: arm64
Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg
```
  Then:
```
sudo apt-get update
R=/workspaces/RetroPlug-mesen/.superpowers/arm64-root; mkdir -p $R/debs && cd $R/debs && apt-get download libc6:arm64 libgcc-s1:arm64 libstdc++6:arm64 libasound2t64:arm64 libffi8:arm64 && for d in *.deb; do dpkg-deb -x "$d" "$R"; done; [ -e "$R/lib" ] || ln -s usr/lib "$R/lib"; ls $R/lib/ld-linux-aarch64.so.1
```
  Expected: the loader path prints. This root is `QEMU_LD_PREFIX` for X3.

### Task X2: The toolchain file and `tools/cross-build.sh`

**Files:**
- Create: `cmake/toolchains/aarch64-cortex-a53.cmake`, `tools/cross-build.sh` (executable)
- Modify: `README.md`

- [ ] **Step 1: An API 7 linux-arm64 SDK.** The pack needs API 7 (C's `PpuState` and `FrameBufferTriple::version()`),
  so the pinned arm64 SDK will not do. In order of preference:
  1. RetroPlug's `feature/handheld-perf-port` pushed with a green `build.yml` run (the controller says so):
     `gh run list -R tommitytom/RetroPlug --workflow build.yml --branch feature/handheld-perf-port --status success --limit 1 --json databaseId,headSha`,
     then `gh run download <databaseId> -R tommitytom/RetroPlug -n retroplug-sdk-linux-arm64 -D .superpowers/handheld-perf/sdk-arm64-dl`
     and `RETROPLUG_SDK_ARCHIVE=$PWD/.superpowers/handheld-perf/sdk-arm64-dl/retroplug-sdk-linux-arm64.tar.gz tools/fetch-sdk.sh .superpowers/handheld-perf/sdk-arm64 linux-arm64`.
  2. A local RetroPlug cross build's archive, only when the controller has built or provided one.
  If neither exists, stop and report BLOCKED (this task and X3 wait for RetroPlug's push). Check:
  `node -p 'const j=require("./.superpowers/handheld-perf/sdk-arm64/retroplug-sdk.json"); j.platform+" api "+j.apiLevel'`
  prints `linux-arm64 api 7`.
- [ ] **Step 2: The toolchain.** Create `cmake/toolchains/aarch64-cortex-a53.cmake`:
```cmake
# Cross toolchain: an x86_64 Linux host building the pack for the aarch64 handheld (Cortex-A53, muOS) with Ubuntu's
# cross gcc-13 (g++-13-aarch64-linux-gnu) and its arm64 libc (libc6-dev-arm64-cross), as CI's linux-arm64 leg builds
# with gcc 13. No sysroot beyond that: the pack's module links nothing but libc, libm, libgcc_s and libstdc++. The cross
# libc's headers are the host distro's (glibc 2.39 on Ubuntu 24.04), so tools/cross-build.sh holds the module to muOS's
# glibc 2.38 (tools/check-glibc-floor.sh). tools/cross-build.sh passes this file; README, The local cross path.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc-13)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++-13)

# Libraries and headers from the cross root only; programs (node, the host's tools) from the host. The SDK's package
# config is named by RetroPlugSDK_DIR, so packages are searched both ways.
set(CMAKE_FIND_ROOT_PATH /usr/aarch64-linux-gnu)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)

# The A53's in-order pipeline, at ARMv8.0-A: no LSE atomics, which the A53 lacks.
string(APPEND CMAKE_C_FLAGS_INIT " -mcpu=cortex-a53")
string(APPEND CMAKE_CXX_FLAGS_INIT " -mcpu=cortex-a53")
```
- [ ] **Step 3: The script.** Create `tools/cross-build.sh`:
```bash
#!/usr/bin/env bash
# Builds the pack for the aarch64 handheld (Cortex-A53, muOS) on an x86_64 Linux host: against a linux-arm64 SDK
# (tools/fetch-sdk.sh <dir> linux-arm64, or RETROPLUG_SDK_ARCHIVE naming a RetroPlug cross build's archive), with
# cmake/toolchains/aarch64-cortex-a53.cmake and LTO on, and holds the module to muOS's glibc 2.38
# (tools/check-glibc-floor.sh). With --pgo it runs tools/pgo-build.sh's phases instead, training under
# qemu-aarch64-static (QEMU_LD_PREFIX; README, The local cross path). It builds the pack only: the tests run on a
# linux-arm64 machine (CI's leg) or the device.
#
#   tools/cross-build.sh <linux-arm64 sdk dir> <build dir> [--pgo [--roms <dir>]]
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
usage="usage: tools/cross-build.sh <linux-arm64 sdk dir> <build dir> [--pgo [--roms <dir>]]"
sdk="$(cd "${1:?$usage}" && pwd)"
mkdir -p "${2:?$usage}"
build="$(cd "$2" && pwd)"
shift 2
pgo=0
pgo_args=()
while [ $# -gt 0 ]; do
	case "$1" in
		--pgo) pgo=1; shift ;;
		--roms) pgo_args+=(--roms "${2:?$usage}"); shift 2 ;;
		*) echo "$usage" >&2; exit 2 ;;
	esac
done
[ "$pgo" = 1 ] || [ ${#pgo_args[@]} -eq 0 ] || { echo "cross-build: --roms goes with --pgo" >&2; exit 2; }
json() {
	node -e 'console.log(require(require("path").resolve(process.argv[1]))[process.argv[2]])' "$1" "$2"
}
[ -f "$sdk/retroplug-sdk.json" ] || { echo "cross-build: $sdk is not a RetroPlug SDK" >&2; exit 2; }
platform="$(json "$sdk/retroplug-sdk.json" platform)"
[ "$platform" = linux-arm64 ] || { echo "cross-build: $sdk is a $platform SDK, not linux-arm64" >&2; exit 2; }
command -v aarch64-linux-gnu-g++-13 >/dev/null || {
	echo "cross-build: aarch64-linux-gnu-g++-13 not found (apt-get install g++-13-aarch64-linux-gnu libc6-dev-arm64-cross)" >&2
	exit 2
}
toolchain="$here/cmake/toolchains/aarch64-cortex-a53.cmake"
version="$(json "$here/pack.json" version)"

if [ "$pgo" = 1 ]; then
	RETROPLUG_MESEN_LTO=1 "$here/tools/pgo-build.sh" "$sdk" "$build" --toolchain "$toolchain" ${pgo_args[@]+"${pgo_args[@]}"}
else
	cmake -S "$here" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release "-DRetroPlugSDK_DIR=$sdk/cmake" \
		"-DCMAKE_TOOLCHAIN_FILE=$toolchain" -DRETROPLUG_MESEN_LTO=ON
	cmake --build "$build" --target retroplug-mesen-pack -j "$(getconf _NPROCESSORS_ONLN)"
fi
"$here/tools/check-glibc-floor.sh" "$build/packs/mesen/$version"
echo "cross-build: $build/packs/mesen/$version (linux-arm64)"
```
- [ ] **Step 4: It refuses what it should.** `bash -n tools/cross-build.sh`; `tools/cross-build.sh .retroplug-sdk build-cross; echo $?`
  -> `is a linux-x64 SDK, not linux-arm64`, `2`.
- [ ] **Step 5: It builds.** `tools/cross-build.sh .superpowers/handheld-perf/sdk-arm64 build-cross` in the background.
  Expected: last lines `glibc-floor: ... needs at most GLIBC_2.3x (floor 2.38)` and
  `cross-build: .../build-cross/packs/mesen/0.4.0 (linux-arm64)`; `file build-cross/packs/mesen/0.4.0/native/linux-arm64/rp-mesen.so`
  says `ARM aarch64`. If the floor check fails (a symbol above 2.38 from the host's 2.39 headers), report the symbol:
  that needs a glibc-2.38 sysroot, which the design ruled out, so it is the controller's call.
- [ ] **Step 6: The README.** After the `## PGO` section add:
```markdown
## The local cross path

The device dev loop builds the handheld's pack here, on an x86_64 Linux host, instead of waiting for CI:
`tools/cross-build.sh <linux-arm64 sdk dir> <build dir>` builds against a linux-arm64 SDK
(`tools/fetch-sdk.sh <dir> linux-arm64`, or `RETROPLUG_SDK_ARCHIVE` naming a RetroPlug cross build's archive) with
`cmake/toolchains/aarch64-cortex-a53.cmake` (Ubuntu's `g++-13-aarch64-linux-gnu` and `libc6-dev-arm64-cross`,
`-mcpu=cortex-a53`) and LTO on, and fails if the module needs a glibc above muOS's 2.38
(`tools/check-glibc-floor.sh`, which CI's linux-arm64 leg runs too). The pack is
`<build dir>/packs/mesen/<version>/`.
```
- [ ] **Step 7: Commit.**
  `git add --chmod=+x tools/cross-build.sh && git add cmake/toolchains/aarch64-cortex-a53.cmake README.md && git commit -m "build: the local cross path, the pack for the Cortex-A53 handheld"`

### Task X3: The cross build with PGO, trained under qemu

**Files:**
- Modify: `README.md` (and `tools/pgo-build.sh` only if its cross mode needs a fix found here)

- [ ] **Step 1: The SDK's CLI runs under qemu.**
  `QEMU_LD_PREFIX=$PWD/.superpowers/arm64-root qemu-aarch64-static .superpowers/handheld-perf/sdk-arm64/bin/retroplug-cli --help | head -3`
  Expected: `RetroPlug v...` and the usage. A missing library names itself: add its arm64 package to X1 Step 2's
  download list and unpack it into the root.
- [ ] **Step 2: The PGO cross build.** In the background:
  `QEMU_LD_PREFIX=$PWD/.superpowers/arm64-root tools/cross-build.sh .superpowers/handheld-perf/sdk-arm64 build-cross-pgo --pgo`
  Expected: `1/4 off: skipped`, gen with counters and `.gcda` files written, use with `__gcov symbols in the module: 0`
  and a `differs from the same compile without its profile` line, `PCM identical` (gen against use, under qemu), the
  floor check passing, and `cross-build: .../build-cross-pgo/packs/mesen/0.4.0 (linux-arm64)`. This run is slow
  (emulated); `RP_PGO_MS=500` in front shortens the training window if needed, but the final run uses the default.
  If no `.gcda` is written, the CLI under qemu did not exit through libgcov's exit path: report it.
- [ ] **Step 3: The README.** Append to `## The local cross path`:
```markdown
`tools/cross-build.sh ... --pgo [--roms <dir>]` runs `tools/pgo-build.sh`'s phases with the cross toolchain and LTO,
training the `gen` build on the SDK's aarch64 `retroplug-cli` under `qemu-aarch64-static` (`qemu-user-static`).
Emulated time is not the device's, so it skips the timed phases and holds the `use` build's PCM to the `gen` build's;
the device measures the speed. The CLI needs its shared libraries as arm64 builds: `QEMU_LD_PREFIX` names a folder
that holds them. On Ubuntu 24.04: `dpkg --add-architecture arm64`, give the stock apt sources
`Architectures: amd64` and add `http://ports.ubuntu.com/ubuntu-ports/` for `arm64` (noble, noble-updates,
noble-security; main, universe), `apt-get update`, then in an empty folder
`apt-get download libc6:arm64 libgcc-s1:arm64 libstdc++6:arm64 libasound2t64:arm64 libffi8:arm64`, unpack each with
`dpkg-deb -x <deb> <root>`, and link `<root>/lib` to `usr/lib`. `QEMU_LD_PREFIX=<root> qemu-aarch64-static
<sdk>/bin/retroplug-cli --help` proves the root.
```
- [ ] **Step 4: Commit.**
  `git add README.md && git commit -m "docs: the cross build's PGO, trained under qemu, and its arm64 library root"`
  (add `tools/pgo-build.sh` to the `git add` only if Step 2 needed a fix; say what in the commit body).
