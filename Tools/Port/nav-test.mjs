// Walks a game's menus by simulated input and checks every step, from a steps file.
//
//   node nav-test.mjs <steps.json> [--shots <folder>]
//
// steps.json: { "scene": "SC_Menu", "steps": [ ... ] }. Each step is one object:
//   {"pad":"right"}       D-pad right, also left, up, down. {"pad":"a"} and {"pad":"b"} for those buttons
//   {"stick":"left","hold":500}   left stick to full and back. Add "wobble":true to hover at the threshold
//   {"key":"Enter"}       a keyboard key
//   {"mouse":"BtnT3"}     moves the simulated mouse onto that widget. {"click":true} clicks where it is
//   {"selected":"BtnT2"}  the selected button must be this. "none" for nothing
//   {"visible":"Controls","is":true}
//   {"scene":"SC_Track1"} wait up to 10 s for this scene to be running
//   {"lua":"..."}         run Lua, for setup only. Add "equals":"text" to check its first result.
//                         "@file.lua" runs that file, beside the steps file
//   {"wait":800}          milliseconds
//   {"shot":"menu"}       a screenshot, with --shots
//   "why" on any step labels its line.
// Exit code 0 only if every check passed and the log has no errors. Real mouse input is shut out throughout.
//
// As a library: navTest({ plan, baseDir, shots, client, onEvent }) returns { passed, failed, checks: [{ ok, what, got }] }.
import { readFileSync, mkdirSync } from 'node:fs'
import { dirname, join, resolve } from 'node:path'
import { createClient, sleep } from './pmcp.mjs'
import { isMain, reporter, runCli, takeArg } from './common.mjs'

export async function navTest({ plan, baseDir = '.', shots, client = createClient(), onEvent }) {
const { call, lua, stopPlay } = client
const report = reporter(onEvent, 'nav-test')
if (shots) mkdirSync(shots, { recursive: true })

const checks = []
const ok = (cond, what, got = '') => { checks.push({ ok: !!cond, what, got: String(got) }); report('check', { ok: !!cond, what, got: String(got), message: `${cond ? 'PASS' : 'FAIL'} ${what} ${got}` }) }
const send = (events) => call('input', { action: 'send', events })
const selected = async () => (await lua('local b = Button.GetSelected(); return b and b:GetName() or "none"')).results[0]
const running = async () => (await call('scene', { action: 'info' })).scene

await stopPlay()
const codes = (await lua('return Gamepad.A, Gamepad.B, Gamepad.Up, Gamepad.Down, Gamepad.Left, Gamepad.Right, Gamepad.AxisLX, Gamepad.AxisLY')).results.map(Number)
const [A, B, UP, DOWN, LEFT, RIGHT, LX, LY] = codes
const BUTTON = { a: A, b: B, up: UP, down: DOWN, left: LEFT, right: RIGHT }
const STICK = { left: [LX, -1], right: [LX, 1], up: [LY, 1], down: [LY, -1] }

await call('scene', { action: 'open', name: plan.scene })
await send([{ type: 'mouseExclusive', value: true }])
await call('play', { action: 'start' })
await sleep(plan.settle ?? 1200)

for (const s of plan.steps) {
  const label = s.why ?? JSON.stringify(s)
  if (s.pad) {
    await send([{ type: 'gamepadButton', gamepad: 0, button: BUTTON[s.pad], action: 'tap', frames: 3 }]); await sleep(s.after ?? 240)
  } else if (s.stick) {
    const [axis, dir] = STICK[s.stick]
    const set = (v) => send([{ type: 'gamepadAxis', gamepad: 0, axis, value: v * dir }])
    if (s.wobble) { await set(0.6); await sleep(80); for (const v of [0.45, 0.55, 0.42, 0.58, 0.44, 0.6]) { await set(v); await sleep(70) } }
    else { await set(1); await sleep(s.hold ?? 500) }
    await set(0); await sleep(150)
  } else if (s.key) {
    await send([{ type: 'key', key: s.key, action: 'tap', frames: 3 }]); await sleep(s.after ?? 240)
  } else if (s.mouse) {
    const [x, y, w, h] = (await lua(`local r = Engine.GetWorld():FindNode("${s.mouse}"):GetRect(); return r.x, r.y, r.w or r.width, r.h or r.height`)).results.map(Number)
    await send([{ type: 'mouseMove', x: Math.round(x + w / 2) + (s.nudge ?? 0), y: Math.round(y + h / 2) }]); await sleep(250)
  } else if (s.click) {
    await send([{ type: 'mouseButton', button: 0, action: 'tap', frames: 3 }]); await sleep(300)
  } else if (s.selected !== undefined) {
    const got = await selected(); ok(got === s.selected, label, `selected ${got}`)
  } else if (s.visible) {
    const got = (await lua(`return tostring(Engine.GetWorld():FindNode("${s.visible}"):IsVisible())`)).results[0]
    ok(got === String(s.is ?? true), label, got)
  } else if (s.scene) {
    let got
    for (let i = 0; i < 50 && (got = await running()) !== s.scene; i++) await sleep(200)
    ok(got === s.scene, label, got)
  } else if (s.lua) {
    const code = s.lua.startsWith('@') ? readFileSync(join(baseDir, s.lua.slice(1)), 'utf8') : s.lua
    const r = (await lua(code)).results ?? []
    if (s.equals !== undefined) ok(String(r[0]) === String(s.equals), label, r[0])
  } else if (s.wait) {
    await sleep(s.wait)
  } else if (s.shot && shots) {
    await call('view', { action: 'game', width: 1280 }, { img: join(shots, `${s.shot}.png`) })
  }
}

await call('play', { action: 'stop' }); await sleep(600)
await call('input', { action: 'release' })
const errors = (await call('view', { action: 'log', minSeverity: 2, limit: 30 })).entries ?? []
ok(errors.length === 0, 'no errors in the log', errors.slice(0, 3).map((e) => e.message.slice(0, 120)).join(' | '))
const failed = checks.filter((c) => !c.ok).length
report('done', { message: failed ? `${failed} FAILED of ${checks.length}` : `ALL ${checks.length} PASSED` })
return { passed: checks.length - failed, failed, checks }
}

if (isMain(import.meta.url)) {
  await runCli(async () => {
    const args = process.argv.slice(2)
    const shots = takeArg(args, '--shots'), port = takeArg(args, '--port')
    if (args.length !== 1) { console.log('usage: nav-test.mjs <steps.json> [--shots folder] [--port n]'); process.exitCode = 1; return }
    const r = await navTest({ plan: JSON.parse(readFileSync(args[0], 'utf8')), baseDir: dirname(resolve(args[0])), shots, client: createClient(port ? { port: Number(port) } : {}), onEvent: (e) => { if (e.message) console.log(e.message) } })
    process.exitCode = r.failed ? 1 : 0
  })
}
