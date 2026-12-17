// Builds the aprs_kiss app the way the Open-UV5R-Mini app builder page does, with the page's own
// WebAssembly toolchain, but in Node. Run from an Open-UV5R-Mini checkout that has the toolchain in
// build/site/toolchain (llvm.wasm.gz, clang-include.json, libclang_rt.builtins.a from the published page):
//   cd /path/to/Open-UV5R-Mini && node /path/to/openuv-aprs-kiss/tools/site_build.mjs /path/to/openuv-aprs-kiss/aprs_kiss [out.bin]
// It only builds. Nothing is installed on a radio.
import { readFileSync, writeFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { pathToFileURL } from 'node:url';

const dir = resolve(process.argv[2] || 'aprs_kiss');
const out = process.argv[3];
const fw = process.cwd();
const { buildCode } = await import(pathToFileURL(fw + '/tests/userbuild.mjs'));
const { codeOf } = await import(pathToFileURL(fw + '/web/lib/ours.js'));
const manifest = JSON.parse(readFileSync(dir + '/manifest.json', 'utf8'));
const files = manifest.sources.map(n => ({ name: n, text: readFileSync(dir + '/' + n, 'utf8').replace(/\r/g, '') }));
const m = await buildCode(codeOf({ manifest, files }));
console.log(JSON.stringify({ name: m.name, size: m.size, at: m.at?.toString(16), ext: m.ext, flags: m.flags, ver: m.ver }));
if (out) { writeFileSync(out, m.data); console.log('wrote ' + out); }
