// A small MCP client for the Polyphase editor: plain fetch JSON-RPC, no packages. Node 18 or later.
//
// As a CLI:
//   node pmcp.mjs --list
//   node pmcp.mjs guide '{"topic":"porting"}'
//   node pmcp.mjs scene '{"action":"info"}'
//   node pmcp.mjs view '{"action":"game","width":1280}' --out shot.png
// As a library:
//   import { call, batch, lua, sleep, waitForEditor } from './pmcp.mjs'
// Port comes from --port, then PMCP_PORT, then 7932. Exit code 1 when the tool reports an error.
import { writeFileSync } from 'node:fs'
import { fileURLToPath } from 'node:url'

const argPort = process.argv.indexOf('--port')
export const port = Number(argPort > 0 ? process.argv[argPort + 1] : process.env.PMCP_PORT ?? 7932)
const url = `http://127.0.0.1:${port}/mcp`
let nextId = 1

export const sleep = (ms) => new Promise((r) => setTimeout(r, ms))

async function rpc(method, params) {
  const res = await fetch(url, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
    body: JSON.stringify({ jsonrpc: '2.0', id: nextId++, method, params }),
  })
  const body = await res.json()
  if (body.error) throw new Error(`${method}: ${body.error.message}`)
  return body.result
}

// Calls a tool. A JSON answer comes back parsed, anything else as text. An image goes to `img` if given.
export async function call(tool, args = {}, { img } = {}) {
  const r = await rpc('tools/call', { name: tool, arguments: args })
  let text = ''
  for (const c of r.content ?? []) {
    if (c.type === 'image') { if (img) writeFileSync(img, Buffer.from(c.data, 'base64')) } else text += c.text
  }
  if (r.isError) throw new Error(`${tool} ${JSON.stringify(args).slice(0, 300)} -> ${text.slice(0, 800)}`)
  try { return JSON.parse(text) } catch { return text }
}

export const lua = (code) => call('lua', { action: 'eval', code })
export const listTools = async () => (await rpc('tools/list', {})).tools

// Runs REST requests in chunks and returns how many failed, printing the first few.
export async function batch(requests, chunk = 300) {
  let errors = 0
  for (let i = 0; i < requests.length; i += chunk) {
    const r = await call('batch', { action: 'run', requests: requests.slice(i, i + chunk), stopOnError: false })
    for (const x of r.results ?? []) {
      const s = JSON.stringify(x)
      if (s.includes('"error"') && errors++ < 5) console.error('batch error', s.slice(0, 300))
    }
  }
  return errors
}

// The editor can take a while to open, and is unresponsive during a package build.
export async function waitForEditor(seconds = 60) {
  for (let i = 0; i < seconds * 2; i++) {
    try { return await rpc('tools/list', {}) } catch { await sleep(500) }
  }
  throw new Error(`No editor on port ${port}. Launch it with -mcp ${port}`)
}

export const stopPlay = async () => {
  if ((await call('scene', { action: 'info' })).playing) { await call('play', { action: 'stop' }); await sleep(800) }
}

// Common builders for batch requests.
export const P = (node, name, value) => ({ method: 'PUT', path: `/api/nodes/${encodeURIComponent(node)}/properties`, body: { name, value } })
export const C = (body) => ({ method: 'POST', path: '/api/nodes', body })
export const hex = (h, a = 1) => [parseInt(h.slice(1, 3), 16) / 255, parseInt(h.slice(3, 5), 16) / 255, parseInt(h.slice(5, 7), 16) / 255, a]

if (process.argv[1] && fileURLToPath(import.meta.url).toLowerCase() === process.argv[1].replaceAll('\\', '/').replace(/^.*?(?=[A-Za-z]:)/, '').replaceAll('/', process.platform === 'win32' ? '\\' : '/').toLowerCase()) {
  const args = process.argv.slice(2)
  const take = (flag) => { const i = args.indexOf(flag); if (i < 0) return undefined; return args.splice(i, 2)[1] }
  take('--port')
  const out = take('--out')
  const [tool, json] = args
  if (!tool || tool === '--help') {
    console.log("usage: pmcp.mjs --list | <tool> '<json args>' [--out image.png] [--port n]")
  } else if (tool === '--list') {
    for (const t of await listTools()) console.log(`${t.name}: ${t.description}\n`)
  } else {
    try {
      const r = await call(tool, json ? JSON.parse(json) : {}, { img: out ?? 'shot.png' })
      console.log(typeof r === 'string' ? r : JSON.stringify(r, null, 1))
    } catch (e) { console.error(e.message); process.exitCode = 1 }
  }
}
