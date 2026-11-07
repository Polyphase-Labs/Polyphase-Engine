// Kitlig Play scene JSON to a Polyphase batch. Kitlig-specific: other engines want their own front end,
// and this one is the example to copy. It writes or applies requests for an already open scene.
//
//   node kitlig-scene.mjs <scene.json> [--out requests.json] [--apply] [--parent Root] [--report]
//     [--mesh-scene "SC_{name}"] [--static-prefix "SM_{name}_"] [--kit-offset x,y,z]
//
// --kit-offset is the node translation kit .glb files carry. A linked scene keeps it, but a mesh placed by
// hand loses it, so a non-uniform leaf has it added back, scaled.
//
// What it maps:
//   entity tree            nodes, with parentId kept. Empty entities become Node3D
//   MeshRenderer box/cone/cylinder/sphere/plane
//                          StaticMesh3D with the engine primitive. SM_Cube is 2 wide, so scale halves
//   MeshRenderer model     uniform scale: a linked scene (--mesh-scene). Non-uniform: one leaf per mesh,
//                          since a node with children is forced to uniform scale. Needs --apply to list meshes
//   Light                  DirectionalLight, PointLight3D. Hemisphere goes to the report: use ambient light
//   Camera                 Camera3D with FOV and planes
//   Script fields          kept as a report row: the script needs porting first
// What it leaves to you, listed by --report: UIOverlay, AudioSource, ParticleSystem, Spline, OrbitCamera and
// the rest, because those become widgets, Lua or assets rather than one node each.
//
// As a library: sceneRequests({ scene, parent, meshScene, staticPrefix, kitOffset, assets }) takes the parsed scene JSON
// and returns { requests, unmapped }. assets is the assets list result, needed for non-uniform models. applyScene
// does the same against an editor client and returns { requests, unmapped, errors }.
import { readFileSync, writeFileSync } from 'node:fs'
import { P, C, hex, createClient } from './pmcp.mjs'
import { ERRORS, PortError, isMain, runCli, takeArg, takeFlag } from './common.mjs'

const PRIMITIVES = { box: ['SM_Cube', 0.5], cone: ['SM_Cone', 0.5], cylinder: ['SM_Cylinder', 0.5], sphere: ['SM_Sphere', 0.5], plane: ['SM_Plane', 0.5] }
const r4 = (v) => v.map((x) => +x.toFixed(4))

export function sceneRequests({ scene, parent, meshScene = 'SC_{name}', staticPrefix: meshPrefix = 'SM_{name}_', kitOffset = [0, 0, 0], assets = [] }) {
if (!scene?.entities) throw new PortError(ERRORS.BAD_INPUT, 'sceneRequests needs a parsed Kitlig Play scene')
const reqs = [], unmapped = {}
const skip = (type, id) => { (unmapped[type] ??= []).push(id) }
const meshesOf = (name) => assets.filter((a) => a.type === 'StaticMesh' && a.name.startsWith(meshPrefix.replace('{name}', name))).map((a) => a.name).sort()
const node = (e, parentName) => {
  const t = e.transform ?? {}, p = r4(t.position ?? [0, 0, 0]), r = r4(t.rotation ?? [0, 0, 0]), s = r4(t.scale ?? [1, 1, 1])
  const name = e.id
  const under = e.parentId ?? parentName
  const base = { name, position: p, rotation: r, ...(under ? { parent: under } : {}) }
  const comps = e.components ?? []
  const mr = comps.find((c) => c.type === 'MeshRenderer')
  const light = comps.find((c) => c.type === 'Light')
  const cam = comps.find((c) => c.type === 'Camera')
  let made = false
  if (mr) {
    const prim = PRIMITIVES[mr.props.primitive]
    if (prim) {
      reqs.push(C({ ...base, type: 'StaticMesh3D', scale: s.map((x) => x * prim[1]) }), P(name, 'Static Mesh', prim[0]), P(name, 'Collision', false), P(name, 'Overlaps', false), P(name, 'Physics', false))
      if (mr.props.color) reqs.push(P(name, 'Color', hex(mr.props.color)))
      if (mr.props.castShadow === false) reqs.push(P(name, 'Cast Shadows', false))
      made = true
    } else if (mr.props.primitive === 'model' || mr.props.assetId) {
      const model = String(mr.props.assetId).replace(/^(k_|car_)/, '')
      if (s[0] === s[1] && s[1] === s[2]) {
        reqs.push(C({ ...base, scene: meshScene.replace('{name}', model), scale: s }))
      } else {
        const meshes = meshesOf(model)
        if (!meshes.length) skip(`model ${model}, non-uniform: run with --apply once it's imported`, name)
        reqs.push(C({ ...base, type: 'Node3D' }))
        meshes.forEach((mesh, i) => reqs.push(C({ name: `${name}_${i}`, parent: name, type: 'StaticMesh3D', scale: s, position: r4(kitOffset.map((o, k) => o * s[k])) }), P(`${name}_${i}`, 'Static Mesh', mesh), P(`${name}_${i}`, 'Collision', false), P(`${name}_${i}`, 'Overlaps', false), P(`${name}_${i}`, 'Physics', false)))
      }
      made = true
    } else skip('MeshRenderer ' + mr.props.primitive, name)
  }
  if (light && !made) {
    const k = light.props.kind
    if (k === 'hemisphere' || k === 'ambient') skip('Light ' + k + ': use the scene asset Ambient Light Color', name)
    else {
      reqs.push(C({ ...base, type: k === 'directional' ? 'DirectionalLight3D' : 'PointLight3D' }), P(name, 'Color', hex(light.props.color ?? '#ffffff')), P(name, 'Intensity', light.props.intensity ?? 1))
      if (light.props.distance) reqs.push(P(name, 'Radius', light.props.distance))
      if (light.props.castShadow !== undefined) reqs.push(P(name, 'Cast Shadows', light.props.castShadow))
      made = true
    }
  }
  if (cam && !made) {
    reqs.push(C({ ...base, type: 'Camera3D' }), P(name, 'Field Of View', cam.props.fov ?? 60), P(name, 'Near Plane', cam.props.near ?? 0.1), P(name, 'Far Plane', cam.props.far ?? 1000))
    if (cam.props.main) reqs.push(P(name, 'Main Camera', true))
    made = true
  }
  if (!made) reqs.push(C({ ...base, type: 'Node3D', scale: s }))
  for (const c of comps) if (!['MeshRenderer', 'Light', 'Camera'].includes(c.type)) skip(c.type, name)
}
// Parents first: an entity can come before its parent in the list.
const ents = scene.entities ?? [], done = new Set()
const visit = (e) => {
  if (done.has(e.id)) return
  done.add(e.id)
  const up = ents.find((x) => x.id === e.parentId)
  if (up) visit(up)
  node(e, parent)
}
ents.forEach(visit)

return { requests: reqs, unmapped }
}

export async function applyScene({ scene, client = createClient(), ...options }) {
  const assets = (await client.call('assets', { action: 'list' })).assets
  const r = sceneRequests({ scene, assets, ...options })
  return { ...r, errors: await client.batch(r.requests) }
}

if (isMain(import.meta.url)) {
  await runCli(async () => {
    const args = process.argv.slice(2)
    const out = takeArg(args, '--out'), parent = takeArg(args, '--parent'), meshScene = takeArg(args, '--mesh-scene', 'SC_{name}'), staticPrefix = takeArg(args, '--static-prefix', 'SM_{name}_')
    const kitOffset = takeArg(args, '--kit-offset', '0,0,0').split(',').map(Number)
    const apply = takeFlag(args, '--apply'), report = takeFlag(args, '--report')
    if (args.length !== 1) { console.log('usage: kitlig-scene.mjs <scene.json> [--out f] [--apply] [--parent n] [--report]'); process.exitCode = 1; return }
    const scene = JSON.parse(readFileSync(args[0], 'utf8'))
    const options = { scene, parent, meshScene, staticPrefix, kitOffset }
    const r = apply ? await applyScene(options) : sceneRequests(options)
    if (out) writeFileSync(out, JSON.stringify(r.requests, null, 1))
    console.log(`${scene.entities.length} entities, ${r.requests.length} requests${out ? ` in ${out}` : ''}`)
    if (report) for (const [type, ids] of Object.entries(r.unmapped)) console.log(`  by hand: ${type} x${ids.length} (${ids.slice(0, 4).join(', ')}${ids.length > 4 ? ', ...' : ''})`)
    if (apply) { console.log('applied, errors:', r.errors); process.exitCode = r.errors ? 1 : 0 }
  })
}
