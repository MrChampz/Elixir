// Offline exporter. The engine does not need Node or the upstream checkout at runtime.
import { execFileSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { copyFileSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const revision = 'f75915d6b3a58e9aceff3924bcd55795c2e20c84';
const [checkout, destination] = process.argv.slice(2);
if (!checkout || !destination) throw new Error('Usage: node ExportExampleScenes.mjs CHECKOUT OUTPUT');
const upstream = resolve(checkout);
const output = resolve(destination);
const actual = execFileSync('git', ['-C', upstream, 'rev-parse', 'HEAD'], { encoding: 'utf8' }).trim();
if (actual !== revision) throw new Error(`Expected tinyNeDO ${revision}; found ${actual}`);
const temporary = mkdtempSync(join(tmpdir(), 'elixir-nedo-export-'));
try {
  const executable = join(temporary, process.platform === 'win32' ? 'export.exe' : 'export');
  execFileSync(process.env.CXX || 'clang++', [
    '-std=c++20', '-O2', '-I', join(upstream, 'native/vulkan/include'),
    join(dirname(fileURLToPath(import.meta.url)), 'ExportExampleScenes.cpp'), '-o', executable,
  ], { stdio: 'inherit' });
  execFileSync(executable, [output], { stdio: 'inherit' });
  const scenes = readdirSync(output).filter(name => name.endsWith('.nedoscene')).sort().map(name => {
    const bytes = readFileSync(join(output, name));
    return { id: name.slice(0, -10), file: name, bytes: bytes.length,
      sha256: createHash('sha256').update(bytes).digest('hex') };
  });
  const policy = JSON.parse(readFileSync(join(upstream, 'weights/ppo_fold_policy.json'), 'utf8'));
  const policyBytes = Buffer.alloc(24 + policy.layers.reduce((n, layer) =>
    n + 8 + 4 * (layer.in * layer.out + layer.out), 0));
  let offset = 0;
  const word = value => { policyBytes.writeUInt32LE(value, offset); offset += 4; };
  const scalar = value => { policyBytes.writeFloatLE(value, offset); offset += 4; };
  policyBytes.write('TNPL', offset); offset += 4;
  word(1); word(policy.layers.length); scalar(policy.action_scale);
  word(policy.obs_dim); word(policy.act_dim);
  for (const layer of policy.layers) {
    word(layer.in); word(layer.out);
    for (const row of layer.w) for (const value of row) scalar(value);
    for (const value of layer.b) scalar(value);
  }
  writeFileSync(join(output, 'fold_policy.f32.bin'), policyBytes);
  // Published actor evaluation order: double accumulation, float32 layer outputs.
  const evaluate = observation => {
    let x = Float32Array.from(observation);
    for (let index = 0; index < policy.layers.length; ++index) {
      const layer = policy.layers[index];
      const y = new Float32Array(layer.out);
      for (let o = 0; o < layer.out; ++o) {
        let sum = layer.b[o];
        for (let i = 0; i < layer.in; ++i) sum += layer.w[o][i] * x[i];
        y[o] = Math.tanh(sum) * (index + 1 === policy.layers.length ? policy.action_scale : 1);
      }
      x = y;
    }
    return x;
  };
  const observations = [
    [-.3,.03,-.3,0,.015,.6,.3,.03,-.3,0,.015,.6,0,.03,0,.05,0,.6],
    [-.28,.2,.1,-.02,-.155,.2,.31,.18,.12,-.01,-.135,.18,0,.07,0,.05,.5,.24],
  ];
  const golden = Buffer.alloc(8 + observations.length * (policy.obs_dim + policy.act_dim) * 4);
  golden.write('TNPG'); golden.writeUInt32LE(observations.length, 4);
  let goldenOffset = 8;
  for (const obs of observations) {
    for (const value of [...Float32Array.from(obs), ...evaluate(obs)]) {
      golden.writeFloatLE(value, goldenOffset); goldenOffset += 4;
    }
  }
  writeFileSync(join(output, 'fold_policy.reference.bin'), golden);
  const smokeFile = 'tiny_nedo_v3_smoke_joint_w32.f32.bin';
  const smokeBytes = readFileSync(join(upstream, 'weights', smokeFile));
  copyFileSync(join(upstream, 'weights', smokeFile), join(dirname(output), smokeFile));
  writeFileSync(join(output, 'manifest.json'), JSON.stringify({
    format: 'TNEX', version: 1, upstream: 'https://github.com/wrong-nebula/tinyNeDO',
    revision, scenes, smoke: { file: '../' + smokeFile, bytes: smokeBytes.length,
      sha256: createHash('sha256').update(smokeBytes).digest('hex') }, policy: { file: 'fold_policy.f32.bin', bytes: policyBytes.length,
      sha256: createHash('sha256').update(policyBytes).digest('hex') },
  }, null, 2) + '\n');
} finally {
  rmSync(temporary, { recursive: true, force: true });
}
