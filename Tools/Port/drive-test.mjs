// Plays a game by simulated input alone, from a small rules module, and fails unless it reaches its goal.
//
//   node drive-test.mjs <rules.mjs> [--pad] [--shot file.png] [-- any arguments for the rules]
//
// Lua only reads state, through the expression the rules give, so a pass means the controls worked. The
// loop reads state, asks the rules what to hold, and sends only what changed. Rules is a module exporting:
//
//   export const scene = 'SC_Track1'         // the scene to open and play
//   export const state = 'return Race.Snapshot()'   // Lua returning one JSON string
//   export const keys = { accel: 'W', left: 'A', right: 'D', brake: 'S' }      // control -> key name
//   export const pad = { accel: 'A', brake: 'L2', steerAxis: 'AxisLX' }        // control -> Gamepad.<name>
//   export const timeLimit = 120000
//   export function decide(state, now) { return { hold: ['accel', 'left'], axis: -1 } }   // what to hold now
//   export function check(state, seen) { return { done: false, passed: false } }          // are we finished
//   export function setup(args) {}           // optional, before the run; args is what follows --
//   export async function onTap(send) {}     // optional, for one-shot presses from decide's `tap: [...]`
//
// `seen` is the set of controls held so far, so check can demand all of them. follow-line.mjs has a centreline
// follower for racing games. Exit code 0 only if check passed with an empty error log.
import { resolve } from 'node:path'
import { pathToFileURL } from 'node:url'
import { call, lua, sleep, stopPlay } from './pmcp.mjs'

const raw = process.argv.slice(2)
const split = raw.indexOf('--')
const args = split < 0 ? raw : raw.slice(0, split), extra = split < 0 ? [] : raw.slice(split + 1)
const take = (f) => { const i = args.indexOf(f); return i < 0 ? undefined : args.splice(i, 2)[1] }
const shot = take('--shot')
const usePad = args.includes('--pad') && !!args.splice(args.indexOf('--pad'), 1)
if (args.length !== 1) { console.log('usage: drive-test.mjs <rules.mjs> [--pad] [--shot f.png] [-- rule args]'); process.exit(1) }
const rules = await import(pathToFileURL(resolve(args[0])).href)
await rules.setup?.(extra)

const padCodes = {}
if (usePad) {
  const names = [...new Set(Object.values(rules.pad))]
  const r = await lua('return ' + names.map((n) => `Gamepad.${n}`).join(','))
  names.forEach((n, i) => { padCodes[n] = Number(r.results[i]) })
}
const held = new Set()
let lastAxis = 0
async function apply(want, axis, taps) {
  const events = []
  const event = (control, action) => usePad
    ? (rules.pad[control] !== undefined ? { type: 'gamepadButton', gamepad: 0, button: padCodes[rules.pad[control]], action } : null)
    : (rules.keys[control] !== undefined ? { type: 'key', key: rules.keys[control], action } : null)
  for (const c of held) if (!want.has(c)) { const e = event(c, 'up'); if (e) events.push(e); held.delete(c) }
  for (const c of want) if (!held.has(c) && !(usePad && (c === 'left' || c === 'right'))) { const e = event(c, 'down'); if (e) events.push(e); held.add(c) }
  if (usePad && Math.abs(axis - lastAxis) > 0.02) { events.push({ type: 'gamepadAxis', gamepad: 0, axis: padCodes[rules.pad.steerAxis], value: axis }); lastAxis = axis }
  for (const c of taps ?? []) { const e = event(c, 'tap'); if (e) events.push({ ...e, frames: 2 }) }
  if (events.length) await call('input', { action: 'send', events })
}

await stopPlay()
await call('scene', { action: 'open', name: rules.scene })
const seq = (await call('view', { action: 'log', limit: 1 })).nextSeq
await call('input', { action: 'send', events: [{ type: 'mouseExclusive', value: true }] })
await call('play', { action: 'start' })
await sleep(600)

const seen = new Set()
const start = Date.now()
let verdict = { done: false, passed: false }, last
while (Date.now() - start < (rules.timeLimit ?? 120000)) {
  last = JSON.parse((await lua(rules.state)).results[0])
  verdict = rules.check(last, seen)
  if (verdict.done) break
  const d = rules.decide(last, Date.now() - start)
  const want = new Set(d.hold ?? [])
  for (const c of want) seen.add(c)
  for (const c of d.tap ?? []) seen.add(c)
  await apply(want, usePad ? (d.axis ?? (want.has('left') ? -1 : want.has('right') ? 1 : 0)) : 0, d.tap)
  await sleep(45)
}
await apply(new Set(), 0)
if (shot) await call('view', { action: 'game', width: 1280 }, { img: shot })
await call('input', { action: 'release' })
await call('play', { action: 'stop' }); await sleep(600)
const errors = ((await call('view', { action: 'log', since: seq, minSeverity: 2, limit: 30 })).entries ?? [])
console.log('controls seen', [...seen].join(' '), '| errors', errors.length)
for (const e of errors.slice(0, 5)) console.log(' ', e.message.slice(0, 160))
console.log(verdict.passed && errors.length === 0 ? 'PASS' : `FAIL ${verdict.done ? '' : '(timed out)'}`, verdict.note ?? '')
process.exitCode = verdict.passed && errors.length === 0 ? 0 : 1
