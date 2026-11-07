// Reads CSS and says which font assets a port needs: one per family, weight and style.
//
//   node font-map.mjs <file>... [--fontsource <node_modules/@fontsource>] [--json]
//
// Takes .css, .html, or a Kitlig Play scene .json, whose UIOverlay html is read. It follows font-family,
// font-weight, font-style and the font shorthand, with inheritance only through the rule's own selector,
// so a face used by nothing but a child rule still shows. With --fontsource it finds each face's .woff.
// System fonts can't ship with a game: those are flagged, with an open face suggested in their place.
//
// As a library: fontMap({ files, fontsource }) returns the plan: [{ asset, family, weight, style, selectors, ship, source }].
import { existsSync, readFileSync, readdirSync } from 'node:fs'
import { extname, join } from 'node:path'
import { ERRORS, PortError, isMain, runCli, takeArg, takeFlag } from './common.mjs'

const SYSTEM = {
  'segoe ui': 'roboto', 'system-ui': 'roboto', '-apple-system': 'roboto', 'sans-serif': 'roboto', arial: 'roboto', helvetica: 'roboto', 'helvetica neue': 'roboto',
  georgia: 'merriweather', 'times new roman': 'merriweather', times: 'merriweather', serif: 'merriweather',
  consolas: 'jetbrains-mono', menlo: 'jetbrains-mono', courier: 'jetbrains-mono', 'courier new': 'jetbrains-mono', monospace: 'jetbrains-mono', 'ui-monospace': 'jetbrains-mono',
  impact: 'archivo-black',
}
const WEIGHTS = { normal: 400, bold: 700, lighter: 300, bolder: 800 }

function cssOf(path) {
  const text = readFileSync(path, 'utf8')
  if (extname(path) === '.css') return text
  if (extname(path) === '.json') {
    const out = []
    const walk = (v) => { if (typeof v === 'string') { if (v.includes('<style') || v.includes('font')) out.push(v) } else if (v && typeof v === 'object') Object.values(v).forEach(walk) }
    const scene = JSON.parse(text)
    for (const e of scene.entities ?? []) for (const c of e.components ?? []) if (c.type === 'UIOverlay') walk(c.props)
    return out.join('\n').replace(/<\/?style[^>]*>/g, '')
  }
  return [...text.matchAll(/<style[^>]*>([\s\S]*?)<\/style>/g)].map((m) => m[1]).join('\n')
}

const stacks = (s) => s.split(',').map((f) => f.trim().replace(/^["']|["']$/g, '')).filter(Boolean)
export function fontMap({ files, fontsource }) {
if (!files?.length) throw new PortError(ERRORS.BAD_INPUT, 'fontMap needs files')
const faces = new Map()
function note(selector, family, weight, style) {
  const first = family[0] ?? '(inherited)'
  const key = `${first}|${weight}|${style}`
  if (!faces.has(key)) faces.set(key, { family: first, stack: family, weight, style, selectors: [] })
  if (!faces.get(key).selectors.includes(selector)) faces.get(key).selectors.push(selector)
}
for (const file of files) {
  const css = cssOf(file).replace(/\/\*[\s\S]*?\*\//g, '')
  // Rules can share a family through an ancestor; track the widest one seen so a bare weight has a family.
  let baseFamily = [], baseStyle = 'normal'
  for (const m of css.matchAll(/([^{}]+)\{([^{}]*)\}/g)) {
    const selector = m[1].trim(), body = m[2]
    if (selector.startsWith('@')) continue
    const get = (p) => body.match(new RegExp(`(?:^|;|\\s)${p}\\s*:\\s*([^;]+)`))?.[1]?.trim()
    let family = get('font-family') && stacks(get('font-family'))
    let weight = get('font-weight'), style = get('font-style')
    const shorthand = get('font')
    if (shorthand) {
      const sm = shorthand.match(/^(?:(italic|oblique|normal)\s+)?(?:(\d{3}|bold|normal)\s+)?(?:(italic)\s+)?(?:min\(.*?\)|[\d.]+[a-z%]*)(?:\/[\d.]+[a-z%]*)?\s+(.+)$/)
      if (sm) { style = sm[1] ?? sm[3] ?? style; weight = sm[2] ?? weight; family = stacks(sm[4]) }
    }
    if (!family && !weight && !style) continue
    if (get('font-family') && !shorthand && baseFamily.length === 0) { baseFamily = family; baseStyle = style ?? 'normal' }
    note(selector, family ?? baseFamily, Number(WEIGHTS[weight] ?? weight ?? 400), style ?? baseStyle)
  }
}

function woffFor(pkg, weight, style) {
  if (!fontsource) return null
  const dir = join(fontsource, pkg, 'files')
  if (!existsSync(dir)) return null
  const want = `${pkg}-latin-${weight}-${style === 'italic' ? 'italic' : 'normal'}.woff`
  const names = readdirSync(dir)
  if (names.includes(want)) return join(dir, want)
  const near = names.filter((n) => n.startsWith(`${pkg}-latin-`) && n.endsWith(`-${style === 'italic' ? 'italic' : 'normal'}.woff`))
    .map((n) => [Math.abs(Number(n.match(/-(\d{3})-/)?.[1]) - weight), n]).filter(([d]) => !Number.isNaN(d)).sort((a, b) => a[0] - b[0])
  return near[0] ? join(dir, near[0][1]) : null
}

const plan = [...faces.values()].sort((a, b) => a.family.localeCompare(b.family) || a.weight - b.weight).map((f) => {
  const lower = f.family.toLowerCase()
  const system = SYSTEM[lower]
  const pkg = system ?? lower.replace(/\s+/g, '-')
  const title = (system ?? f.family).split(/[\s-]+/).map((w) => w[0].toUpperCase() + w.slice(1)).join('')
  const assetName = `F_${title}${f.weight}${f.style === 'italic' ? 'Italic' : ''}`
  return { ...f, ship: system ? `Not shippable: use ${system} or a face you own` : 'Check its licence', asset: assetName, source: woffFor(pkg, f.weight, f.style) }
})
return plan
}

if (isMain(import.meta.url)) {
  await runCli(async () => {
    const args = process.argv.slice(2)
    const fontsource = takeArg(args, '--fontsource')
    const asJson = takeFlag(args, '--json')
    if (args.length === 0) { console.log('usage: font-map.mjs <css, html or scene json>... [--fontsource dir] [--json]'); process.exitCode = 1; return }
    const plan = fontMap({ files: args, fontsource })
    if (asJson) console.log(JSON.stringify(plan, null, 1))
    else {
      for (const p of plan) {
        console.log(`${p.asset}  <- ${p.family} ${p.weight} ${p.style}`)
        console.log(`   ${p.ship}${p.source ? `\n   ${p.source}` : ''}`)
        console.log(`   used by: ${p.selectors.slice(0, 6).join('  |  ')}${p.selectors.length > 6 ? ` and ${p.selectors.length - 6} more` : ''}`)
      }
      console.log(`${plan.length} font assets. Import each with assets import, fontSize up to 96, then set Font on the widgets.`)
    }
  })
}
