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
