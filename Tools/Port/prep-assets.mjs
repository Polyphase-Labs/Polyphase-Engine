// Gets source assets into shapes the Polyphase importer takes without changing them behind your back.
//
//   node prep-assets.mjs audio <file or folder>... --out <folder> [--prefix sfx_]
//     Any format ffmpeg reads to 16-bit 44.1 kHz wav.
//   node prep-assets.mjs textures <file or folder>... --out <folder> [--max 2048]
//     Scales each image to power-of-two sides, nearest size each way, capped at --max. Images already
//     fine are copied as they are.
//   node prep-assets.mjs fonts <file or folder>... --out <folder>
//     .ttf, .otf and .woff copy over, since the editor takes them. .woff2 converts to .ttf, using the
//     .woff beside it if there is one, otherwise python with fonttools and brotli.
//
// As a library: prepAssets({ kind, inputs, out, prefix, max, programs: { ffmpeg, ffprobe, python }, onEvent }) returns
// { kind, out, files: [{ from, to, note }], failed: [{ from, error }] }. programs default to names on PATH.
import { execFileSync } from 'node:child_process'
import { copyFileSync, existsSync, mkdirSync, readdirSync, statSync } from 'node:fs'
import { basename, extname, join } from 'node:path'
import { ERRORS, PortError, isMain, printEvent, reporter, runCli, takeArg } from './common.mjs'

const EXTENSIONS = {
  audio: ['.wav', '.mp3', '.ogg', '.flac', '.m4a', '.aac', '.opus'],
  textures: ['.png', '.jpg', '.jpeg', '.bmp', '.tga', '.webp'],
  fonts: ['.ttf', '.otf', '.woff', '.woff2'],
}

export function prepAssets({ kind, inputs, out, prefix = '', max = 2048, programs = {}, onEvent }) {
  const extensions = EXTENSIONS[kind]
  if (!extensions || !out || !inputs?.length) throw new PortError(ERRORS.BAD_INPUT, 'prepAssets needs kind (audio, textures, fonts), inputs and out', { kind, out })
  const { ffmpeg = 'ffmpeg', ffprobe = 'ffprobe', python = 'python' } = programs
  const report = reporter(onEvent, 'prep-assets')
  mkdirSync(out, { recursive: true })
  const list = inputs.flatMap((p) => statSync(p).isDirectory() ? readdirSync(p).map((f) => join(p, f)) : [p]).filter((f) => extensions.includes(extname(f).toLowerCase()))
  const stem = (f) => basename(f, extname(f))
  const run = (cmd, a) => {
    try { return execFileSync(cmd, a, { stdio: ['ignore', 'pipe', 'pipe'] }).toString() } catch (e) {
      if (e.code === 'ENOENT') throw new PortError(ERRORS.MISSING_PROGRAM, `${cmd} was not found`, { program: cmd })
      throw e
    }
  }
  const pot = (n) => { const lo = 2 ** Math.floor(Math.log2(n)), hi = lo * 2; return Math.min(max, n - lo < hi - n ? lo : hi) }
  const files = [], failed = []
  const done = (from, to, note) => { files.push({ from, to, note }); report('progress', { done: files.length + failed.length, total: list.length, message: `${basename(from)}: ${note}` }) }

  report('start', { kind, total: list.length })
  for (const f of list) {
    try {
      if (kind === 'audio') {
        const dst = join(out, `${prefix}${stem(f)}.wav`)
        run(ffmpeg, ['-y', '-v', 'error', '-i', f, '-ar', '44100', '-c:a', 'pcm_s16le', dst])
        done(f, dst, `to ${basename(dst)}`)
      } else if (kind === 'textures') {
        const [w, h] = run(ffprobe, ['-v', 'error', '-select_streams', 'v:0', '-show_entries', 'stream=width,height', '-of', 'csv=p=0', f]).trim().split(',').map(Number)
        const W = pot(w), H = pot(h)
        const webp = extname(f).toLowerCase() === '.webp'
        const dst = join(out, webp ? `${stem(f)}.png` : basename(f))
        if (W === w && H === h && !webp) { copyFileSync(f, dst); done(f, dst, `${w}x${h} kept`) }
        else { run(ffmpeg, ['-y', '-v', 'error', '-i', f, '-vf', `scale=${W}:${H}:flags=lanczos`, dst]); done(f, dst, `${w}x${h} to ${W}x${H}`) }
      } else if (extname(f).toLowerCase() !== '.woff2') {
        const dst = join(out, basename(f)); copyFileSync(f, dst); done(f, dst, 'copied')
      } else if (existsSync(f.slice(0, -1))) {
        const sibling = f.slice(0, -1), dst = join(out, basename(sibling)); copyFileSync(sibling, dst); done(f, dst, 'the .woff beside it')
      } else {
        const dst = join(out, `${stem(f)}.ttf`)
        run(python, ['-m', 'fontTools.ttLib.woff2', 'decompress', '-o', dst, f])
        done(f, dst, `to ${basename(dst)}`)
      }
    } catch (e) {
      if (e instanceof PortError && e.code === ERRORS.MISSING_PROGRAM && kind !== 'fonts') throw e
      const error = kind === 'fonts' ? 'needs python with fonttools and brotli (pip install fonttools brotli)' : e.message
      failed.push({ from: f, error })
      report('log', { level: 'error', message: `${basename(f)}: ${error}` })
    }
  }
  report('done', { message: `${files.length} of ${list.length} ${kind} ready in ${out}` })
  return { kind, out, files, failed }
}

if (isMain(import.meta.url)) {
  await runCli(async () => {
    const args = process.argv.slice(2)
    const kind = args.shift()
    const out = takeArg(args, '--out'), prefix = takeArg(args, '--prefix', ''), max = Number(takeArg(args, '--max', 2048))
    if (!EXTENSIONS[kind] || !out || args.length === 0) { console.log('usage: prep-assets.mjs audio|textures|fonts <files or folders> --out <folder> [--prefix p] [--max 2048]'); process.exitCode = 1; return }
    const r = prepAssets({ kind, inputs: args, out, prefix, max, onEvent: printEvent })
    if (r.failed.length) process.exitCode = 1
  })
}
