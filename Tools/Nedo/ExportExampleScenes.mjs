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
  // Adapt only sampling density in a temporary copy of the pinned scene builder.
  // Physical extents and material coefficients remain upstream data.
  let builder = readFileSync(join(upstream, 'native/vulkan/include/tinynedo_scenes.h'), 'utf8');
  builder = builder.replace(/addClothGrid\((\d+), (\d+),/g, (_, x, y) => {
    const side = n => Number(n) === 128 ? 193 : (Number(n) - 1) * 2 + 1;
    return `addClothGrid(${side(x)}, ${side(y)},`;
  });
  builder = builder.replace('addTetCube(6, 6, 6,', 'addTetCube(9, 9, 9,')
    .replace('addTetCube(8, 8, 8,', 'addTetCube(13, 13, 13,')
    .replace('sc.numStrands = 96u;', 'sc.numStrands = 192u;')
    .replace('sc.nodesPerStrand = 20u;', 'sc.nodesPerStrand = 32u;')
    .replace('const float segLen = 0.021f;', 'const float segLen = 0.021f * 19.0f / 31.0f;')
    .replace('float mass = 0.0012f *', 'float mass = (0.0012f * 96.0f / 192.0f * 20.0f / 32.0f) *')
    .replace('std::max(sc.positions[i * 4 + 3], 1e-5f)',
      'std::max(sc.positions[i * 4 + 3], 1e-7f)')
    .replace('sc.title = "128x128 Stress";', 'sc.title = "193x193 Stress";')
    .replace('sc.voxelSdfRes = 64u;', 'sc.voxelSdfRes = 96u;')
    .replace('buildTorusKnotRenderMesh(128u, 20u)', 'buildTorusKnotRenderMesh(256u, 32u)')
    .replace('uint32_t samples = 96,', 'uint32_t samples = 192,')
    .replaceAll('ix <= 1 || ix >= nx - 2', 'ix <= 2 || ix >= nx - 3')
    .replaceAll('iz <= 1 || iz >= ny - 2', 'iz <= 2 || iz >= ny - 3')
    .replaceAll('iz <= 3 || iz >= ny - 4', 'iz <= 6 || iz >= ny - 7')
    .replaceAll('int((ny - 1) / 2)) <= 2', 'int((ny - 1) / 2)) <= 4');
  // Keep the coupled cloth detailed while preserving its pin footprint.
  const hammockStart = builder.indexOf('} else if (preset == "hammock2way") {');
  const hammockEnd = builder.indexOf('} else if (preset == "torusknot") {', hammockStart);
  if (hammockStart < 0 || hammockEnd < 0) throw new Error('Missing coupled cloth preset');
  const hammock = builder.slice(hammockStart, hammockEnd);
  const denseHammock = hammock.replace('addClothGrid(53, 53,', 'addClothGrid(105, 105,')
    .replace('iz <= 6 || iz >= ny - 7', 'iz <= 12 || iz >= ny - 13')
    .replace('int((ny - 1) / 2)) <= 4', 'int((ny - 1) / 2)) <= 8')
    // The fine grid resolves contact thickness with vertex-triangle contacts.
    .replace('sc.hasGpuRigid = true;', 'sc.defaultEE = false;\n        sc.hasGpuRigid = true;');
  if (denseHammock === hammock) throw new Error('Missing coupled cloth sampling parameters');
  builder = builder.slice(0, hammockStart) + denseHammock + builder.slice(hammockEnd);
  writeFileSync(join(temporary, 'tinynedo_scenes.h'), builder);

  execFileSync(process.env.CXX || 'clang++', [
    '-std=c++20', '-O2', '-I', temporary, '-I', join(upstream, 'native/vulkan/include'),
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
    revision, iterations: 6,
    stepOverrides: {
      sphere3: { substeps: 2, iterations: 3 },
      hammock2way: { substeps: 2, iterations: 4 },
    },
    density: { clothIntervals: 2, hammockSide: 105, stressSide: 193, jellySide: 13,
      trampolineSolidSide: 9, hairStrands: 192, hairNodes: 32,
      sdfSide: 96, obstacleSegments: 256, obstacleRings: 32 },
    scenes, smoke: { file: '../' + smokeFile, bytes: smokeBytes.length,
      sha256: createHash('sha256').update(smokeBytes).digest('hex') }, policy: { file: 'fold_policy.f32.bin', bytes: policyBytes.length,
      sha256: createHash('sha256').update(policyBytes).digest('hex') },
  }, null, 2) + '\n');
} finally {
  rmSync(temporary, { recursive: true, force: true });
}
