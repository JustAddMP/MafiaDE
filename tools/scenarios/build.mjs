import { readFileSync, writeFileSync, mkdirSync } from "node:fs";
import { stripTypeScriptTypes } from "node:module";
import { fileURLToPath } from "node:url";
import { join } from "node:path";
const here = fileURLToPath(new URL(".", import.meta.url));
const {version, modules} = JSON.parse(readFileSync(join(here, "manifest.json"), "utf8"));
if (!/^\d+\.\d+\.\d+$/.test(version)) throw Error("Expected semantic version");
const built = new Set();
const sources = [];
for (const {name, requires} of modules) {
  if (!/^[a-z]+$/.test(name) || built.has(name) || !Array.isArray(requires) ||
      requires.some(dep => !built.has(dep))) throw Error("Duplicate, missing or unordered dependency at " + name);
  sources.push(readFileSync(join(here, name + ".ts"), "utf8"));
  built.add(name);
}
if (!built.has("replay")) throw Error("Missing replay entry point");
const dir = join(here, "../../out/scenarios");
mkdirSync(dir, {recursive:true});
const file = join(dir, "replay-" + version + ".mjs");
writeFileSync(file, stripTypeScriptTypes(sources.join("\n")));
console.log(file);
