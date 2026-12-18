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
if (slower.length) {
  console.log(`${slower.length} scenario(s) more than ${REGRESSION * 100}% slower: widen the corpus there`);
}
if (changed.length) console.log(`PGO changed the audio in ${changed.length} scenario(s); it must change speed only`);
process.exit(slower.length || changed.length ? 1 : 0);
