// The shell's knob answers for this pack's node types, held to ./recorded-knobs.json: each field a node type owns and
// three it does not (console-cases.ts), probed with every value of the battery there, and what the shell's systemKnobs
// carries for it (the node's live setting, its construct-time field and its param, each "-" where it carries none) and
// whether droppedKnobs reports it as a value the node would refuse. The Mesen rows of RetroPlug's
// test/consoles/recorded.ts (RECORDED_KNOBS at RetroPlug e337fdcac), in its spelling and order; the first recording was
// held equal to them. Moved from RetroPlug's test/consoles/registry.test.ts when Mesen left RetroPlug.
//
// A re-record is one run with the variable set, from the repo's root:
// `RP_MESEN_KNOBS_UPDATE=1 retroplug-cli --pack <the pack> test test/cli console-knobs`; read the diff.
import { test, expect, bootSession, droppedKnobs, systemKnobs } from "retroplug-cli";
import { FOREIGN_FIELDS, KNOB_TYPES, KNOB_VALUES, OWN_FIELDS } from "./console-cases.js";
import { envVar, readRepoJson, writeRepoText } from "./rig.js";

const RECORD = "test/cli/recorded-knobs.json";
// The session loads this pack, whose descriptors the shell's answers read.
const s = bootSession();

type Row = [
  type: string,
  field: string,
  value: string,
  settings: string,
  construct: string,
  params: string,
  dropped: boolean,
];

const ABSENT = "-";
const spell = (v: unknown): string => (v === undefined ? "undefined" : JSON.stringify(v));

function rows(): Row[] {
  const out: Row[] = [];
  for (const type of KNOB_TYPES) {
    for (const field of [...OWN_FIELDS[type], ...FOREIGN_FIELDS[type]]) {
      for (const value of KNOB_VALUES) {
        const config = { [field]: value };
        const knobs = systemKnobs({ type, coreConfig: config });
        const has = (o: Record<string, unknown>): boolean => Object.prototype.hasOwnProperty.call(o, field);
        out.push([
          type,
          field,
          spell(value),
          has(knobs.settings) ? spell(knobs.settings[field]) : ABSENT,
          has(knobs.construct) ? spell(knobs.construct[field]) : ABSENT,
          has(knobs.params) ? spell(knobs.params[field]) : ABSENT,
          droppedKnobs(type, config).length > 0,
        ]);
      }
    }
  }
  return out;
}

let current: Row[] | undefined;
const now = (): Row[] => (current ??= rows());
const recorded = (): Row[] => readRepoJson(s, RECORD);

if (envVar("RP_MESEN_KNOBS_UPDATE") === "1") {
  test("re-record the knob table", () => {
    writeRepoText(s, RECORD, `[\n${now().map((row) => ` ${JSON.stringify(row)}`).join(",\n")}\n]\n`);
  });
}

test("the record holds exactly the probed fields and values", () => {
  expect(recorded().map((r) => `${r[0]} ${r[1]} ${r[2]}`)).toEqual(now().map((r) => `${r[0]} ${r[1]} ${r[2]}`));
});

test("every probed knob is answered as recorded", () => {
  const want = recorded();
  const wrong = now().flatMap((row, i) =>
    JSON.stringify(row) === JSON.stringify(want[i]) ? [] : [`${row.slice(0, 3).join(" ")}: ${JSON.stringify(row)}`],
  );
  if (wrong.length) console.log(`# knobs differ:\n#   ${wrong.slice(0, 40).join("\n#   ")}`);
  expect(wrong).toEqual([]);
});
