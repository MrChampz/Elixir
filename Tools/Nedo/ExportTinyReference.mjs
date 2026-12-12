// Export upstream golden inference without running or re-recording the reference solver.
// Usage: node Tools/Nedo/ExportTinyReference.mjs /path/to/tinyNeDO output.reference.bin
import { readFileSync, writeFileSync } from 'node:fs';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';
const [upstream, output] = process.argv.slice(2);
if (!upstream || !output) throw new Error('Expected tinyNeDO checkout and output path.');
const root = resolve(upstream);
const { SCENES } = await import(pathToFileURL(join(root, 'conformance/scenes.mjs')));
const { packScene } = await import(pathToFileURL(join(root, 'conformance/pack_scenes.mjs')));
const { decodeTnpk } = await import(pathToFileURL(join(root, 'conformance/lib/tnpk.mjs')));
const scene = SCENES.find(scene => scene.id === 'cloth_hang');
const input = decodeTnpk(packScene(scene).bytes);
const golden = decodeTnpk(readFileSync(join(root, 'conformance/goldens/f32/cloth_hang.tnpk')));
const positions = input.get('m.positions');
const faces = input.get('m.faces');
const xyz = new Float32Array(positions.length / 4 * 3);
const indices = new Uint32Array(faces.length / 4 * 3);
for (let i = 0; i < positions.length / 4; ++i) xyz.set(positions.subarray(i * 4, i * 4 + 3), i * 3);
for (let i = 0; i < faces.length / 4; ++i) indices.set(faces.subarray(i * 4, i * 4 + 3), i * 3);
const header = Buffer.alloc(16);
header.write('NED3');
header.writeUInt32LE(positions.length / 4, 4);
header.writeUInt32LE(indices.length, 8);
header.writeUInt32LE(2, 12);
const parts = [header];
const add = value => parts.push(Buffer.from(value.buffer, value.byteOffset, value.byteLength));
add(xyz); add(indices); add(input.get('m.pinned'));
for (const [source, target] of [['k', 'fwd'], ['k2', 'fwd2']]) {
  for (const key of ['grad_in', 'last_grad', 'last_update', 'log_scale_in']) add(input.get(`${source}.${key}`));
  add(golden.get(`${target}.update`)); add(golden.get(`${target}.log_scale`));
}
writeFileSync(output, Buffer.concat(parts));
console.log(`Exported ${positions.length / 4} vertices, two reference V-cycles, ${Buffer.concat(parts).length} bytes.`);
