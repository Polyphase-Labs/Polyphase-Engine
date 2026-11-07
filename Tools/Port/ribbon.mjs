// Bends kit tiles along a centreline into one seamless .glb, one mesh per material.
//
// Rigid tiles turned to a curve leave wedges on the outer edge of every bend. Bending the kit's own
// meshes keeps its cross-section and colours and removes the gaps, and a whole lap becomes a few meshes.
//
//   node ribbon.mjs <config.json> --out <file.glb>
//
// config.json, with paths relative to it:
//   {
//     "centreline": "track.json",     // [[x,z],...] or {"pts":[[x,z],...]}, or inline. Y is flat, Z forward
//     "closed": true,                 // a loop; false for a road with two ends
//     "width": 16,                    // the road's width in world units
//     "road": {
//       "mesh": "roadStraight.glb",   // the tile. Its x runs across the road, z along it
//       "xRange": [0, 1],             // the part of x that spans the width. Default: the mesh's bounds
//       "skirt": -0.12                // optional: drop the outer edges to this y, to meet the ground
//     },
//     "start": {                      // optional: a one-off tile bent into the ribbon
//       "mesh": "roadStart.glb", "xRange": [0.13, 1.13], "from": -6, "to": 2   // arc length, either side of the first point
//     },
//     "walls": [                      // optional: repeated pieces along an offset line
//       { "mesh": "barrierWall.glb", "lateral": [-8.5, 8.5], "pitch": 6, "height": 5, "depth": 5 }
//     ]                               // its x runs along the wall, z across it. Pitch rounds to fit the length
//   }
// Mesh and material names come from the kit, as Road_<material> and Wall_<material>.
//
// As a library: buildRibbon({ config, baseDir, out, onEvent }) takes the config as an object, with paths relative to
// baseDir, and returns { out, length, points, tightestRadius, groups: [{ name, verts, tris }] }.
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs'
import { dirname, resolve } from 'node:path'
import { ERRORS, PortError, isMain, printEvent, reporter, runCli, takeArg } from './common.mjs'

export function buildRibbon({ config: cfg, baseDir = '.', out, onEvent }) {
const report = reporter(onEvent, 'ribbon')
if (!cfg || !out) throw new PortError(ERRORS.BAD_INPUT, 'buildRibbon needs config and out')
const rel = (p) => resolve(baseDir, p)
const made = []

function loadKit(path) {
  const b = readFileSync(rel(path))
  const jl = b.readUInt32LE(12)
  const j = JSON.parse(b.subarray(20, 20 + jl).toString())
  const bin = b.subarray(20 + jl + 8)
  const read = (i) => {
    const a = j.accessors[i], v = j.bufferViews[a.bufferView]
    const n = { SCALAR: 1, VEC2: 2, VEC3: 3 }[a.type]
    const sz = a.componentType === 5126 || a.componentType === 5125 ? 4 : a.componentType === 5123 ? 2 : 1
    const off = (v.byteOffset ?? 0) + (a.byteOffset ?? 0), st = v.byteStride ?? n * sz
    const rd = (o) => a.componentType === 5126 ? bin.readFloatLE(o) : a.componentType === 5125 ? bin.readUInt32LE(o) : a.componentType === 5123 ? bin.readUInt16LE(o) : bin[o]
    return Array.from({ length: a.count }, (_, e) => { const r = []; for (let c = 0; c < n; c++) r.push(rd(off + e * st + c * sz)); return n === 1 ? r[0] : r })
  }
  const prims = j.meshes[0].primitives.map((p) => {
    const m = j.materials?.[p.material] ?? { name: 'default', pbrMetallicRoughness: {} }
    return { mat: m.name, color: m.pbrMetallicRoughness?.baseColorFactor ?? [1, 1, 1, 1], pos: read(p.attributes.POSITION), nrm: read(p.attributes.NORMAL), idx: read(p.indices) }
  })
  const used = prims.flatMap((p) => p.idx.map((q) => p.pos[q]))
  const bound = (k) => [Math.min(...used.map((v) => v[k])), Math.max(...used.map((v) => v[k]))]
  return { prims, x: bound(0), y: bound(1), z: bound(2) }
}

// The centreline, with arc length at every point.
let pts = cfg.centreline
if (typeof pts === 'string') { pts = JSON.parse(readFileSync(rel(pts), 'utf8')); pts = pts.pts ?? pts }
const closed = cfg.closed !== false, N = pts.length, segs = closed ? N : N - 1
const at = (i) => pts[closed ? ((i % N) + N) % N : Math.max(0, Math.min(N - 1, i))]
const arc = [0]
for (let i = 1; i <= segs; i++) arc.push(arc[i - 1] + Math.hypot(at(i)[0] - at(i - 1)[0], at(i)[1] - at(i - 1)[1]))
const L = arc[segs]
const tans = Array.from({ length: segs + 1 }, (_, i) => { const a = at(i - 1), c = at(i + 1), dx = c[0] - a[0], dz = c[1] - a[1], l = Math.hypot(dx, dz); return [dx / l, dz / l] })
function frame(s) {
  s = closed ? ((s % L) + L) % L : Math.max(0, Math.min(L, s))
  let lo = 0, hi = segs
  while (hi - lo > 1) { const m = (lo + hi) >> 1; if (arc[m] <= s) lo = m; else hi = m }
  const t = (s - arc[lo]) / (arc[lo + 1] - arc[lo]), a = at(lo), c = at(lo + 1), ta = tans[lo], tc = tans[lo + 1]
  let tx = ta[0] + (tc[0] - ta[0]) * t, tz = ta[1] + (tc[1] - ta[1]) * t
  const l = Math.hypot(tx, tz); tx /= l; tz /= l
  return { p: [a[0] + (c[0] - a[0]) * t, a[1] + (c[1] - a[1]) * t], t: [tx, tz], n: [tz, -tx] }
}
const place = (s, lat, y) => { const f = frame(s); return [f.p[0] + f.n[0] * lat, y, f.p[1] + f.n[1] * lat] }
const turn = (s, nLat, nY, nAlong) => { const f = frame(s); return [f.n[0] * nLat + f.t[0] * nAlong, nY, f.n[1] * nLat + f.t[1] * nAlong] }

const groups = new Map()
const group = (name, color) => { if (!groups.has(name)) groups.set(name, { name, color, pos: [], nrm: [], idx: [] }); return groups.get(name) }
const addTri = (g, ...v) => { const base = g.pos.length / 3; for (const q of v) { g.pos.push(...q.p); g.nrm.push(...q.n) } g.idx.push(base, base + 1, base + 2) }
const eachTri = (prim, fn) => { for (let i = 0; i < prim.idx.length; i += 3) fn([prim.idx[i], prim.idx[i + 1], prim.idx[i + 2]]) }

// Road: a ring at every centreline point, so it's as smooth as the data.
const W = cfg.width
const roadKit = loadKit(cfg.road.mesh)
const xr = cfg.road.xRange ?? roadKit.x
const latOf = (x, range) => ((x - range[0]) / (range[1] - range[0]) - 0.5) * W
const from = cfg.start?.to ?? 0, to = closed ? L + (cfg.start?.from ?? 0) : L - 0
const rings = [from]
for (let i = 0; i <= segs; i++) if (arc[i] > from + 0.5 && arc[i] < to - 0.5) rings.push(arc[i])
rings.push(to)
const zMid = (roadKit.z[0] + roadKit.z[1]) / 2
for (const prim of roadKit.prims) {
  const g = group(`Road_${prim.mat}`, prim.color)
  for (let k = 0; k + 1 < rings.length; k++) eachTri(prim, (q3) => addTri(g, ...q3.map((q) => {
    const [x, y, z] = prim.pos[q], [nx, ny, nz] = prim.nrm[q], s = z < zMid ? rings[k] : rings[k + 1]
    return { p: place(s, latOf(x, xr), y), n: turn(s, nx, ny, nz) }
  })))
}
if (cfg.start) {
  const kit = loadKit(cfg.start.mesh), r = cfg.start.xRange ?? kit.x
  for (const prim of kit.prims) {
    const g = group(`Road_${prim.mat}`, prim.color)
    eachTri(prim, (q3) => addTri(g, ...q3.map((q) => {
      const [x, y, z] = prim.pos[q], [nx, ny, nz] = prim.nrm[q]
      const s = cfg.start.from + ((z - kit.z[0]) / (kit.z[1] - kit.z[0])) * (cfg.start.to - cfg.start.from)
      return { p: place(s, latOf(x, r), y), n: turn(s, nx, ny, nz) }
    })))
  }
}
if (cfg.road.skirt !== undefined) {
  const mats = roadKit.prims.map((p) => ({ p, lo: Math.min(...p.idx.map((q) => p.pos[q][0])) }))
  const edge = mats.sort((a, b) => a.lo - b.lo)[0].p
  const g = group(`Road_${edge.mat}`, edge.color)
  const all = closed && cfg.start ? [...rings, L + cfg.start.to] : rings
  for (let k = 0; k + 1 < all.length; k++) for (const side of [-1, 1]) {
    const a = all[k], b = all[k + 1], lat = side * W / 2, y = cfg.road.skirt
    const v = (s, h) => ({ p: place(s, lat, h), n: turn(s, side, 0, 0) })
    if (side > 0) { addTri(g, v(a, 0), v(b, y), v(a, y)); addTri(g, v(a, 0), v(b, 0), v(b, y)) }
    else { addTri(g, v(a, 0), v(a, y), v(b, y)); addTri(g, v(a, 0), v(b, y), v(b, 0)) }
  }
}

// Walls. The source faces them yaw + 90: kit x runs back along the road, kit z out to the right.
for (const wall of cfg.walls ?? []) {
  const kit = loadKit(wall.mesh)
  const pieces = Math.max(1, Math.round(L / wall.pitch)), pitch = L / pieces, zc = (kit.z[0] + kit.z[1]) / 2, x0 = kit.x[0], xs = kit.x[1] - kit.x[0]
  for (const lateral of wall.lateral) for (const prim of kit.prims) {
    const g = group(`Wall_${prim.mat}`, prim.color)
    for (let k = 0; k < pieces; k++) eachTri(prim, (q3) => {
      const x = q3.map((q) => prim.pos[q][0])
      if (Math.max(...x) - Math.min(...x) < 1e-5 && Math.abs(prim.nrm[q3[0]][0]) > 0.9) return // an end, buried by the next piece
      addTri(g, ...q3.map((q) => {
        const [px, py, pz] = prim.pos[q], [nx, ny, nz] = prim.nrm[q], s = k * pitch + (1 - (px - x0) / xs) * pitch
        return { p: place(s, lateral + (pz - zc) * (wall.depth ?? 1), py * (wall.height ?? 1)), n: turn(s, nz, ny, -nx) }
      }))
    })
  }
}

// The inside of a bend mustn't fold. The widest thing decides.
const reach = Math.max(W / 2, ...(cfg.walls ?? []).flatMap((w) => w.lateral.map(Math.abs)))
let minR = Infinity
for (let i = 0; i + 3 <= segs; i++) {
  const a = tans[i], b = tans[i + 3], ang = Math.acos(Math.max(-1, Math.min(1, a[0] * b[0] + a[1] * b[1])))
  if (ang > 1e-4) minR = Math.min(minR, (arc[i + 3] - arc[i]) / ang)
}
if (minR < reach + 1) throw new PortError(ERRORS.BAD_INPUT, `A bend of radius ${minR.toFixed(1)} folds a ribbon reaching ${reach} from the line`, { radius: minR, reach })

// Weld, and write one glTF mesh and material per group.
const gltf = { asset: { version: '2.0', generator: 'Polyphase ribbon.mjs' }, scene: 0, scenes: [{ nodes: [] }], nodes: [], meshes: [], materials: [], accessors: [], bufferViews: [], buffers: [{ byteLength: 0 }] }
const chunks = []
let offset = 0
const push = (buf, target) => {
  gltf.bufferViews.push({ buffer: 0, byteOffset: offset, byteLength: buf.length, target })
  const pad = (4 - (buf.length % 4)) % 4
  chunks.push(buf, Buffer.alloc(pad)); offset += buf.length + pad
  return gltf.bufferViews.length - 1
}
for (const g of groups.values()) {
  const seen = new Map(), pos = [], nrm = [], idx = []
  for (const q of g.idx) {
    const key = [...g.pos.slice(q * 3, q * 3 + 3), ...g.nrm.slice(q * 3, q * 3 + 3)].map((v) => v.toFixed(4)).join()
    let e = seen.get(key)
    if (e === undefined) { e = pos.length / 3; seen.set(key, e); pos.push(...g.pos.slice(q * 3, q * 3 + 3)); nrm.push(...g.nrm.slice(q * 3, q * 3 + 3)) }
    idx.push(e)
  }
  const count = pos.length / 3
  const min = [0, 1, 2].map((k) => Math.fround(Math.min(...pos.filter((_, i) => i % 3 === k))))
  const maxv = [0, 1, 2].map((k) => Math.fround(Math.max(...pos.filter((_, i) => i % 3 === k))))
  const f32 = (a) => Buffer.from(new Float32Array(a).buffer)
  gltf.accessors.push({ bufferView: push(f32(pos), 34962), componentType: 5126, count, type: 'VEC3', min, max: maxv })
  gltf.accessors.push({ bufferView: push(f32(nrm), 34962), componentType: 5126, count, type: 'VEC3' })
  gltf.accessors.push({ bufferView: push(f32(new Array(count * 2).fill(0)), 34962), componentType: 5126, count, type: 'VEC2' })
  gltf.accessors.push({ bufferView: push(Buffer.from(new Uint32Array(idx).buffer), 34963), componentType: 5125, count: idx.length, type: 'SCALAR' })
  const a = gltf.accessors.length - 4
  gltf.materials.push({ name: g.name, pbrMetallicRoughness: { baseColorFactor: g.color, metallicFactor: 0, roughnessFactor: 1 } })
  gltf.meshes.push({ name: g.name, primitives: [{ attributes: { POSITION: a, NORMAL: a + 1, TEXCOORD_0: a + 2 }, indices: a + 3, material: gltf.materials.length - 1 }] })
  gltf.nodes.push({ name: g.name, mesh: gltf.meshes.length - 1 })
  gltf.scenes[0].nodes.push(gltf.nodes.length - 1)
  made.push({ name: g.name, verts: count, tris: idx.length / 3 })
  report('progress', { message: `${g.name} verts ${count} tris ${idx.length / 3}${count > 65535 ? ' (over the 65535 console limit)' : ''}` })
}
const bin = Buffer.concat(chunks)
gltf.buffers[0].byteLength = bin.length
let json = Buffer.from(JSON.stringify(gltf))
json = Buffer.concat([json, Buffer.alloc((4 - (json.length % 4)) % 4, 0x20)])
const header = Buffer.alloc(12); header.writeUInt32LE(0x46546c67, 0); header.writeUInt32LE(2, 4); header.writeUInt32LE(12 + 8 + json.length + 8 + bin.length, 8)
const chunk = (len, type) => { const c = Buffer.alloc(8); c.writeUInt32LE(len, 0); c.writeUInt32LE(type, 4); return c }
mkdirSync(dirname(resolve(out)), { recursive: true })
writeFileSync(out, Buffer.concat([header, chunk(json.length, 0x4e4f534a), json, chunk(bin.length, 0x004e4942), bin]))
report('done', { message: `wrote ${out} length ${L.toFixed(1)} points ${N} tightest radius ${minR.toFixed(1)}` })
return { out, length: L, points: N, tightestRadius: minR, groups: made }
}

if (isMain(import.meta.url)) {
  await runCli(async () => {
    const args = process.argv.slice(2)
    const out = takeArg(args, '--out')
    if (args.length !== 1 || !out) { console.log('usage: ribbon.mjs <config.json> --out <file.glb>'); process.exitCode = 1; return }
    const configPath = resolve(args[0])
    buildRibbon({ config: JSON.parse(readFileSync(configPath, 'utf8')), baseDir: dirname(configPath), out, onEvent: printEvent })
  })
}
