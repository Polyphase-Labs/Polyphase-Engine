// Gets source assets into shapes the Polyphase importer takes without changing them behind your back.
//
//   node prep-assets.mjs audio <file or folder>... --out <folder> [--prefix sfx_]
//     Any format ffmpeg reads to 16-bit 44.1 kHz wav. Needs ffmpeg on PATH.
//   node prep-assets.mjs textures <file or folder>... --out <folder> [--max 2048]
//     Scales each image to power-of-two sides, nearest size each way, capped at --max. Images already
//     fine are copied as they are. Needs ffmpeg on PATH, and ffprobe beside it.
//   node prep-assets.mjs fonts <file or folder>... --out <folder>
//     .ttf, .otf and .woff copy over, since the editor takes them. .woff2 converts to .ttf, using the
//     .woff beside it if there is one, otherwise python with fonttools and brotli.
import { execFileSync } from 'node:child_process'
import { copyFileSync, existsSync, mkdirSync, readdirSync, statSync } from 'node:fs'
import { basename, extname, join } from 'node:path'

const args = process.argv.slice(2)
const take = (flag, fallback) => { const i = args.indexOf(flag); return i < 0 ? fallback : args.splice(i, 2)[1] }
const kind = args.shift()
const out = take('--out')
const prefix = take('--prefix', '')
const max = Number(take('--max', 2048))
if (!['audio', 'textures', 'fonts'].includes(kind) || !out || args.length === 0) {
  console.log('usage: prep-assets.mjs audio|textures|fonts <files or folders> --out <folder> [--prefix p] [--max 2048]')
  process.exit(1)
}
mkdirSync(out, { recursive: true })

const EXT = {
  audio: ['.wav', '.mp3', '.ogg', '.flac', '.m4a', '.aac', '.opus'],
  textures: ['.png', '.jpg', '.jpeg', '.bmp', '.tga', '.webp'],
  fonts: ['.ttf', '.otf', '.woff', '.woff2'],
}[kind]
const files = args.flatMap((p) => statSync(p).isDirectory() ? readdirSync(p).map((f) => join(p, f)) : [p]).filter((f) => EXT.includes(extname(f).toLowerCase()))
const stem = (f) => basename(f, extname(f))
const run = (cmd, a) => execFileSync(cmd, a, { stdio: ['ignore', 'pipe', 'pipe'] }).toString()
const pot = (n) => { const lo = 2 ** Math.floor(Math.log2(n)), hi = lo * 2; return Math.min(max, n - lo < hi - n ? lo : hi) }
let done = 0

for (const f of files) {
  if (kind === 'audio') {
    const dst = join(out, `${prefix}${stem(f)}.wav`)
    run('ffmpeg', ['-y', '-v', 'error', '-i', f, '-ar', '44100', '-c:a', 'pcm_s16le', dst])
    console.log(basename(f), '->', dst)
  } else if (kind === 'textures') {
    const [w, h] = run('ffprobe', ['-v', 'error', '-select_streams', 'v:0', '-show_entries', 'stream=width,height', '-of', 'csv=p=0', f]).trim().split(',').map(Number)
    const W = pot(w), H = pot(h)
    const webp = extname(f).toLowerCase() === '.webp'
    const dst = join(out, webp ? `${stem(f)}.png` : basename(f))
    if (W === w && H === h && !webp) { copyFileSync(f, dst); console.log(basename(f), `${w}x${h} kept`) }
    else { run('ffmpeg', ['-y', '-v', 'error', '-i', f, '-vf', `scale=${W}:${H}:flags=lanczos`, dst]); console.log(basename(f), `${w}x${h} -> ${W}x${H}`) }
  } else {
    if (extname(f).toLowerCase() !== '.woff2') { copyFileSync(f, join(out, basename(f))); console.log(basename(f), 'copied'); done++; continue }
    const sibling = f.slice(0, -1)
    if (existsSync(sibling)) { copyFileSync(sibling, join(out, basename(sibling))); console.log(basename(f), '-> the .woff beside it'); done++; continue }
    const dst = join(out, `${stem(f)}.ttf`)
    try { run('python', ['-m', 'fontTools.ttLib.woff2', 'decompress', '-o', dst, f]) }
    catch { console.error(`${basename(f)}: needs python with fonttools and brotli (pip install fonttools brotli)`); process.exitCode = 1; continue }
    console.log(basename(f), '->', dst)
  }
  done++
}
console.log(done, 'of', files.length, kind, 'ready in', out)
