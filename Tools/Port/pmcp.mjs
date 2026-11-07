// A small MCP client for the Polyphase editor: plain fetch JSON-RPC, no packages. Node 18 or later.
//
// As a library, for a host with its own port:
//   import { createClient } from './pmcp.mjs'
//   const editor = createClient({ port: 7932, onEvent })
//   await editor.waitForEditor(); await editor.call('scene', { action: 'info' })
// The plain exports (call, batch, lua and the rest) are one client on PMCP_PORT or 7932, for scripts.
//
// As a CLI:
//   node pmcp.mjs --list
//   node pmcp.mjs guide '{"topic":"porting"}'
//   node pmcp.mjs scene '{"action":"info"}'
//   node pmcp.mjs view '{"action":"game","width":1280}' --out shot.png
// Exit code 1 when the tool reports an error.
import { writeFileSync } from 'node:fs'
import { ERRORS, PortError, isMain, reporter, runCli, takeArg } from './common.mjs'

export const sleep = (ms) => new Promise((r) => setTimeout(r, ms))

export function createClient({ port = Number(process.env.PMCP_PORT ?? 7932), host = '127.0.0.1', onEvent } = {}) {
  const url = `http://${host}:${port}/mcp`
  const report = reporter(onEvent, 'pmcp')
  let nextId = 1

  async function rpc(method, params) {
    let res
    try {
      res = await fetch(url, {
        method: 'POST',
        headers: { 'Content-Type': 'application/json', Accept: 'application/json' },
        body: JSON.stringify({ jsonrpc: '2.0', id: nextId++, method, params }),
      })
    } catch (e) {
      throw new PortError(ERRORS.NO_EDITOR, `No editor on port ${port}. Launch it with -mcp ${port}`, { port, cause: e.message })
    }
    const body = await res.json()
    if (body.error) throw new PortError(ERRORS.RPC, `${method}: ${body.error.message}`, { method, port })
    return body.result
  }

  // Calls a tool. A JSON answer comes back parsed, anything else as text. An image goes to `img` if given.
  async function call(tool, args = {}, { img } = {}) {
    const r = await rpc('tools/call', { name: tool, arguments: args })
    let text = ''
    for (const c of r.content ?? []) {
      if (c.type === 'image') { if (img) writeFileSync(img, Buffer.from(c.data, 'base64')) } else text += c.text
    }
    if (r.isError) throw new PortError(ERRORS.TOOL, `${tool} ${JSON.stringify(args).slice(0, 300)} -> ${text.slice(0, 800)}`, { tool, args, answer: text })
    try { return JSON.parse(text) } catch { return text }
  }

  const lua = (code) => call('lua', { action: 'eval', code })
  const listTools = async () => (await rpc('tools/list', {})).tools

  // Runs REST requests in chunks. Returns how many failed; each failure is reported as an event.
  async function batch(requests, chunk = 300) {
    let errors = 0
    for (let i = 0; i < requests.length; i += chunk) {
      const r = await call('batch', { action: 'run', requests: requests.slice(i, i + chunk), stopOnError: false })
      for (const x of r.results ?? []) {
        const s = JSON.stringify(x)
        if (s.includes('"error"')) { errors++; report('log', { level: 'error', message: `batch error ${s.slice(0, 300)}`, result: x }) }
      }
      report('progress', { done: Math.min(i + chunk, requests.length), total: requests.length })
    }
    return errors
  }

  // The editor can take a while to open, and is unresponsive during a package build.
  async function waitForEditor(seconds = 60) {
    for (let i = 0; i < seconds * 2; i++) {
      try { return await rpc('tools/list', {}) } catch { await sleep(500) }
    }
    throw new PortError(ERRORS.NO_EDITOR, `No editor on port ${port}. Launch it with -mcp ${port}`, { port })
  }

  const stopPlay = async () => {
    if ((await call('scene', { action: 'info' })).playing) { await call('play', { action: 'stop' }); await sleep(800) }
  }

  return { port, call, lua, listTools, batch, waitForEditor, stopPlay }
}

const fallback = createClient({ onEvent: (e) => { if (e.level === 'error') console.error(e.message) } })
export const { port, call, lua, listTools, batch, waitForEditor, stopPlay } = fallback

// Common builders for batch requests.
export const P = (node, name, value) => ({ method: 'PUT', path: `/api/nodes/${encodeURIComponent(node)}/properties`, body: { name, value } })
export const C = (body) => ({ method: 'POST', path: '/api/nodes', body })
export const hex = (h, a = 1) => [parseInt(h.slice(1, 3), 16) / 255, parseInt(h.slice(3, 5), 16) / 255, parseInt(h.slice(5, 7), 16) / 255, a]

if (isMain(import.meta.url)) {
  await runCli(async () => {
    const args = process.argv.slice(2)
    const chosen = takeArg(args, '--port')
    const out = takeArg(args, '--out')
    const client = chosen ? createClient({ port: Number(chosen) }) : fallback
    const [tool, json] = args
    if (!tool || tool === '--help') console.log("usage: pmcp.mjs --list | <tool> '<json args>' [--out image.png] [--port n]")
    else if (tool === '--list') for (const t of await client.listTools()) console.log(`${t.name}: ${t.description}\n`)
    else {
      const r = await client.call(tool, json ? JSON.parse(json) : {}, { img: out ?? 'shot.png' })
      console.log(typeof r === 'string' ? r : JSON.stringify(r, null, 1))
    }
  })
}
