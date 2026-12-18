// What several CLI tests share: a ROM staged in this file's config folder (with its sibling battery), an environment
// variable of the run, a file of the repo read or written, and the warnings a call printed. Not a *.test.ts, so the
// harness strips it beside the tests and runs none of it.
import type { Session } from "retroplug-cli";

declare const tjs: { env: Record<string, string | undefined> };

/** An environment variable of this run (the CLI hands every file its parent's environment), or undefined. */
export function envVar(name: string): string | undefined {
  return tjs.env[name];
}

/** `bytes` written as `name` in this file's config folder (a fresh one per test file); the path. */
export function stage(s: Session, name: string, bytes: Uint8Array): string {
  const path = `${s.backend.configDir()}/${name}`;
  if (!s.backend.writeFile(path, bytes)) throw new Error(`cannot write ${path}`);
  return path;
}

/** The repo's ROM `rom` (a test/roms path) copied into the config folder as `name`, with its sibling `.sav`, when it
 *  has one, renamed to match: the store adopts a sibling battery and a rebuild flushes into it, which must never be the
 *  repo's own file. The copy's path. */
export function stageRom(s: Session, rom: string, name: string): string {
  const bytes = s.backend.readFile(rom);
  if (!bytes) throw new Error(`no ${rom} (run from the repo's root)`);
  const path = stage(s, name, bytes);
  const sav = s.backend.readFile(rom.slice(0, rom.lastIndexOf(".")) + ".sav");
  if (sav) stage(s, name.slice(0, name.lastIndexOf(".")) + ".sav", sav);
  return path;
}

/** A JSON file of the repo (the run's working directory), parsed. */
export function readRepoJson(s: Session, path: string): any {
  const bytes = s.backend.readFile(path);
  if (!bytes) throw new Error(`no ${path} (run from the repo's root, or record it with its test's update variable)`);
  return JSON.parse(new TextDecoder().decode(bytes));
}

/** `text` written to the repo file `path`: a re-record. */
export function writeRepoText(s: Session, path: string, text: string): void {
  if (!s.backend.writeFile(path, new TextEncoder().encode(text))) {
    throw new Error(`cannot write ${path} (run from the repo's root)`);
  }
}

/** What `fn` returned, and every console.warn it printed (the store logs a load's repairs there). */
export function warned<T>(fn: () => T): { result: T; warnings: string[] } {
  const warnings: string[] = [];
  const warn = console.warn;
  console.warn = (...args: unknown[]) => void warnings.push(args.map(String).join(" "));
  try {
    return { result: fn(), warnings };
  } finally {
    console.warn = warn;
  }
}
