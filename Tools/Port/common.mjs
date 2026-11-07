// What every port tool shares. Each tool is a library first: a function taking one options object and returning
// plain JSON, with a thin CLI on top. A host such as Kitlig imports them; nothing here assumes a shell, a working
// directory or where this repo is.
//
// Progress goes to the onEvent option, one object per event: { tool, type, ...data }. type is 'start', 'progress',
// 'log', 'check' or 'done'. Failures throw PortError, whose toJSON() gives { code, message, details }.
import { join } from 'node:path'
import { fileURLToPath } from 'node:url'
import { realpathSync } from 'node:fs'

export class PortError extends Error {
  constructor(code, message, details = {}) {
    super(message)
    this.name = 'PortError'
    this.code = code
    this.details = details
  }
  toJSON() { return { code: this.code, message: this.message, details: this.details } }
}

// Codes a host can branch on.
export const ERRORS = {
  NO_EDITOR: 'no-editor',       // nothing answering on the port
  TOOL: 'tool-error',           // the editor refused a tool call
  RPC: 'rpc-error',             // the MCP request itself failed
  MISSING_PROGRAM: 'missing-program', // ffmpeg or python isn't where it was said to be
  BAD_INPUT: 'bad-input',       // the options or a source file are wrong
  TEST_FAILED: 'test-failed',
}

export const reporter = (onEvent, tool) => (type, data = {}) => { onEvent?.({ tool, type, ...data }) }

// A port lives in its Kitlig project: the source game in web/<slug>, the Polyphase project beside it in dev/<slug>.
// The slug is the same on both sides, and it names the .octp, because project new takes the name from the folder.
export function portTarget(kitligProject, slug) {
  if (!kitligProject || !slug) throw new PortError(ERRORS.BAD_INPUT, 'portTarget needs a Kitlig project folder and a slug')
  if (!/^[a-z0-9][a-z0-9-]*$/.test(slug)) throw new PortError(ERRORS.BAD_INPUT, `Not a slug: ${slug}`)
  const root = kitligProject.replaceAll('\\', '/').replace(/\/+$/, '')
  return { kitligProject: root, slug, source: `${root}/web/${slug}`, project: `${root}/dev/${slug}`, octp: `${root}/dev/${slug}/${slug}.octp` }
}

// True when this module is the program being run, rather than something imported.
export function isMain(metaUrl) {
  if (!process.argv[1]) return false
  try { return realpathSync(fileURLToPath(metaUrl)).toLowerCase() === realpathSync(process.argv[1]).toLowerCase() } catch { return false }
}

// A CLI wrapper: prints events as lines, and a PortError as JSON on stderr with exit code 1.
export async function runCli(fn) {
  try { await fn() } catch (e) {
    console.error(e instanceof PortError ? JSON.stringify(e) : e)
    process.exitCode = 1
  }
}

export const printEvent = (e) => { if (e.message) console.log(e.message) }

export function takeArg(args, flag, fallback) { const i = args.indexOf(flag); return i < 0 ? fallback : args.splice(i, 2)[1] }
export function takeFlag(args, flag) { const i = args.indexOf(flag); if (i < 0) return false; args.splice(i, 1); return true }
export { join }
