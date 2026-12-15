// Tutorial file tree: every line of the Code input is one row of a folder listing.
// Indent with spaces to nest, end a folder's name with "/", and put a note after " # ".
// Keyframe "Rows shown" to reveal rows and "Highlighted row" to point at one (-1 for none).

int cols() { return int(codeSize.x) - 2; }
int rows() { return int(codeSize.y) - 1; }
vec4 cell(int x, int y) { return texelFetch(code, ivec2(x, y), 0); }
int chr(int x, int y) { return int(cell(x, y).r * 255.0 + 0.5); }
int lineIndent(int y) { return int(cell(cols() + 1, y).r * 255.0 + 0.5); }
int lineLength(int y) { return int(cell(cols() + 1, y).g * 255.0 + 0.5); }

float glyph(int ch, vec2 local) {
  if (ch <= 32 || ch > 126) return 0.0;
  if (local.x < 0.0 || local.x > 1.0 || local.y < 0.0 || local.y > 1.0) return 0.0;
  int i = ch - 32;
  vec2 grid = vec2(16.0, 6.0);
  vec2 inset = grid / codeFontSize;
  vec2 uv = (vec2(float(i % 16), float(i / 16)) + clamp(local, inset, 1.0 - inset)) / grid;
  float d = texture(codeFont, uv).r;
  float w = clamp(fwidth(d) * 0.75, 1e-4, 0.15);
  return smoothstep(0.5 - w, 0.5 + w, d);
}

float box(vec2 p, vec2 c, vec2 h, float r) {
  vec2 q = abs(p - c) - h + r;
  return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

void mainImage(out vec4 fragColor, in vec2 fragCoord) {
  vec2 res = uResolution;
  vec2 p = vec2(fragCoord.x, res.y - fragCoord.y);   // pixels, y down
  vec2 uv = fragCoord / res;
  int nRows = rows();
  float cellAspect = (codeFontSize.x / 16.0) / (codeFontSize.y / 6.0);

  // Backdrop.
  vec2 q = (uv - 0.5) * vec2(res.x / res.y, 1.0);
  float g = 0.5 + 0.5 * sin(q.x * 1.3 + q.y * 1.9 + uTime * 0.2);
  vec3 col = mix(backdropA, backdropB, g) * (1.0 - 0.4 * dot(q, q));

  // Panel.
  vec2 lo = panelPos * res;
  vec2 size = panelSize * res;
  vec2 centre = lo + size * 0.5;
  float d = box(p, centre, size * 0.5, res.y * 0.014);
  float inside = 1.0 - smoothstep(-0.75, 0.75, d);
  col *= 1.0 - 0.45 * (1.0 - smoothstep(0.0, res.y * 0.05, d)) * (1.0 - inside);

  float cellH = textSize * res.y;
  float charW = cellH * cellAspect;
  float lineH = cellH * 1.6;
  float barH = cellH * 2.0;
  float pad = cellH * 1.2;
  vec3 pc = panelColor;

  if (p.y < lo.y + barH) {
    // Header: the title, as a path.
    pc = mix(panelColor, vec3(0.0), 0.28);
    int titleLen = lineLength(nRows);
    float tx = (p.x - (lo.x + pad)) / charW;
    int ti = int(floor(tx));
    if (ti >= 0 && ti < titleLen) {
      pc = mix(pc, noteColor, glyph(chr(ti, nRows), vec2(fract(tx), (p.y - lo.y - (barH - cellH) * 0.5) / cellH)));
    }
  } else {
    float yIn = (p.y - (lo.y + barH + pad * 0.6)) / lineH;
    int row = int(floor(yIn));
    float yLocal = (fract(yIn) * lineH - (lineH - cellH) * 0.5) / cellH;
    if (row >= 0 && row < nRows) {
      float appear = smoothstep(float(row), float(row) + 0.6, shown);
      bool lit = highlight >= 0.0 && abs(float(row) - highlight) < 0.5;
      float dim = (highlight >= 0.0 && !lit) ? 0.45 : 1.0;
      if (lit) pc = mix(pc, accentColor, 0.22 * appear);

      int ind = lineIndent(row);
      int len = lineLength(row);
      // Where the note starts: the first '#'.
      int hash = len;
      for (int k = 0; k < 96; k++) { if (k >= len) break; if (chr(k, row) == 35) { hash = k; break; } }
      int nameEnd = hash;
      for (int k = 0; k < 64; k++) { if (nameEnd > ind && chr(nameEnd - 1, row) <= 32) nameEnd--; else break; }
      bool folder = nameEnd > ind && chr(nameEnd - 1, row) == 47;

      float textLeft = lo.x + pad + charW * 2.2;
      // Icon in front of the name: a filled tab for a folder, an outline for a file.
      vec2 ic = vec2(textLeft + (float(ind) - 1.3) * charW, lo.y + barH + pad * 0.6 + (float(row) + 0.5) * lineH);
      float id = box(p, ic, vec2(charW * 0.62, cellH * 0.3), cellH * 0.07);
      float icon = folder ? 1.0 - smoothstep(-0.75, 0.75, id) : (1.0 - smoothstep(0.0, 1.5, abs(id + 1.0))) * 0.8;
      pc = mix(pc, folder ? accentColor : fileColor, icon * appear * dim);
      // Indent guides.
      float gx = (p.x - textLeft) / charW;
      if (gx >= 0.0 && gx < float(ind) && mod(floor(gx), 2.0) < 0.5 && fract(gx) < 0.12) pc = mix(pc, noteColor, 0.25 * appear);

      float xIn = (p.x - textLeft) / charW;
      int ci = int(floor(xIn));
      if (ci >= ind && ci < len && ci != hash) {
        vec3 tc = ci > hash ? noteColor : (folder ? folderColor : fileColor);
        pc = mix(pc, tc, glyph(chr(ci, row), vec2(fract(xIn), yLocal)) * appear * (ci > hash ? max(dim, 0.8) : dim));
      }
    }
  }
  col = mix(col, pc, inside);
  float f = max(fade, 0.001);
  float show = smoothstep(0.0, f, uTime) * smoothstep(0.0, f, uDuration - uTime);
  fragColor = vec4(col * show, 1.0);
}
