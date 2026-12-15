// Code editor window, 30 looks, VS Code and Visual Studio layouts.
// Reads Kitlig's Code input (code), plus two shared pictures from make_code_textures.py:
// pal (palette.png, one row per look) and labels (labels.png, the window text for Lua, C++ and C#).
const float LINE_GAP = 1.18;
const float LABEL_ROWS = 144.0;   // three languages of 48 rows
float gLook, gS, gT, gCps, gAspect, gLang;
int gCursorRow;

int cols() { return int(codeSize.x) - 2; }
int rows() { return int(codeSize.y) - 1; }
vec4 cell(int x, int y) { return texelFetch(code, ivec2(x, y), 0); }
int chr(int x, int y) { return int(cell(x, y).r * 255.0 + 0.5); }
float typedBefore(int y)
{
    vec3 c = floor(cell(cols(), y).rgb * 255.0 + 0.5);
    return c.r * 65536.0 + c.g * 256.0 + c.b;
}
int lineIndent(int y) { return int(cell(cols() + 1, y).r * 255.0 + 0.5); }
int lineLength(int y) { return int(cell(cols() + 1, y).g * 255.0 + 0.5); }

// Characters a second: the set speed, or the one that ends the typing on time.
float typingSpeed()
{
    if (!fitToClip) return max(speed, 0.01);
    float total = typedBefore(rows());
    float room = uDuration - delay - hold - float(max(rows() - 1, 0)) * linePause;
    return max(total / max(room, 0.1), 0.01);
}
float lineTime(int y) { return typedBefore(y) / gCps + float(y) * linePause; }
float charTime(int x, int y)
{
    int ind = lineIndent(y);
    return lineTime(y) + (x < ind ? 0.0 : float(x - ind + 1) / gCps);
}

// Text typed at time t is on screen: typed already, or part of the file that was there before this clip
// (the tail input: everything from that typing time on is shown from the start).
bool there(float t) { return t <= gT || t >= tail; }

vec3 P(int s) { return textureLod(pal, vec2((float(s) + 0.5) / 30.0, 1.0 - (gLook + 0.5) / palSize.y), 0.0).rgb; }
void put(inout vec3 c, vec3 col, float a) { c = mix(c, col, clamp(a, 0.0, 1.0)); }
vec3 on(vec3 bg) { return dot(bg, vec3(0.299, 0.587, 0.114)) > 0.55 ? vec3(0.1) : vec3(0.96); }

float bx(vec2 p, float x0, float y0, float x1, float y1)
{
    vec2 d = min(p - vec2(x0, y0), vec2(x1, y1) - p);
    return clamp(min(d.x, d.y) * gS + 0.5, 0.0, 1.0);
}
float ol(vec2 p, float x0, float y0, float x1, float y1)
{
    return bx(p, x0, y0, x1, y1) - bx(p, x0 + 1.0, y0 + 1.0, x1 - 1.0, y1 - 1.0);
}
float xs(vec2 e, float r) { return step(abs(abs(e.x) - abs(e.y)), 0.7) * step(max(abs(e.x), abs(e.y)), r); }
float rbox(vec2 p, vec2 W, float r)
{
    vec2 d = abs(p - W * 0.5) - W * 0.5 + r;
    return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - r;
}

// Coverage of ASCII character ch at local (0..1 in its cell, y down). The atlas is a distance field.
float glyph(int ch, vec2 local)
{
    if (ch <= 32 || ch > 126) return 0.0;
    if (local.x < 0.0 || local.x > 1.0 || local.y < 0.0 || local.y > 1.0) return 0.0;
    int i = ch - 32;
    vec2 grid = vec2(16.0, 6.0);
    vec2 edge = grid / codeFontSize;
    vec2 uv = (vec2(float(i % 16), float(i / 16)) + clamp(local, edge, 1.0 - edge)) / grid;
    float d = texture(codeFont, uv).r;
    float w = clamp(fwidth(d) * 0.75, 1e-4, 0.15);   // capped: a jump between cells must not smear into a speck
    return smoothstep(0.5 - w, 0.5 + w, d);
}

// The file name (the code input's title), set in a label row of height h.
float nameW(float h) { return float(lineLength(rows())) * h * 0.74 * gAspect; }
float name(vec2 p, float h)
{
    float ch = h * 0.74, cw = ch * gAspect;
    vec2 q = vec2(p.x / cw, (p.y - h * 0.2) / ch);
    int i = int(floor(q.x));
    if (q.x < 0.0 || i >= lineLength(rows())) return 0.0;
    return glyph(chr(i, rows()), vec2(fract(q.x), q.y));
}

float labelW(int i, float h)
{
    float row = float(i) + 48.0 * gLang;
    float v = textureLod(labels, vec2(1020.0 / 1024.0, 1.0 - (row * 40.0 + 20.5) / (LABEL_ROWS * 40.0)), 0.0).r;
    return floor(v * 255.0 + 0.5) * 4.0 * h / 40.0;
}
float label(int i, vec2 p, float h)
{
    if (p.y < 0.0 || p.y >= h || p.x < 0.0) return 0.0;
    float s = 40.0 / h;
    vec2 a = p * s;
    if (a.x > 1012.0) return 0.0;
    float row = float(i) + 48.0 * gLang;
    float r = 0.0;
    for (int k = 0; k < 4; k++)
    {
        vec2 o = (vec2(float(k & 1), float(k >> 1)) - 0.5) * 0.5 * s / gS;
        vec2 t = vec2(a.x + o.x, clamp(a.y + o.y, 0.5, 39.5) + row * 40.0) / vec2(1024.0, LABEL_ROWS * 40.0);
        r += textureLod(labels, vec2(t.x, 1.0 - t.y), 0.0).r;
    }
    return r * 0.25;
}

float winCtl(vec2 d)
{
    float k = floor(d.x / 46.0);
    vec2 e = vec2(mod(d.x, 46.0) - 23.0, d.y);
    if (k == 0.0) return xs(e, 5.0);
    if (k == 1.0) return ol(e, -5.0, -5.0, 5.0, 5.0);
    if (k == 2.0) return bx(e, -5.0, -0.5, 5.0, 0.5);
    return 0.0;
}

float icon(float k, vec2 d)
{
    if (k == 0.0) return ol(d, -6.0, -8.0, 6.0, 8.0);
    if (k == 1.0) return max(step(abs(length(d + 1.5) - 5.5), 0.8), step(abs(d.x - d.y), 1.0) * step(2.5, d.x) * step(d.x, 7.5));
    if (k == 2.0)
    {
        float a = min(min(length(d - vec2(-4.0, -6.0)), length(d - vec2(-4.0, 6.0))), length(d - vec2(5.0, -3.0)));
        return max(step(abs(a - 2.2), 0.8), bx(d, -4.6, -3.5, -3.4, 3.5));
    }
    if (k == 3.0) return step(-4.0, d.x) * step(abs(d.y), (5.0 - d.x) * 0.8);
    return max(max(ol(d, -7.0, 0.5, -0.5, 7.0), ol(d, 0.5, 0.5, 7.0, 7.0)), max(ol(d, -7.0, -6.0, -0.5, 0.5), ol(d, 2.0, -8.0, 8.0, -2.0)));
}

// Kitlig's colour class to a palette slot.
vec3 tokenColour(int cls)
{
    if (cls == 1) return P(20);    // keyword
    if (cls == 2) return P(22);    // string
    if (cls == 3) return P(24);    // comment
    if (cls == 4) return P(23);    // number
    if (cls == 5) return P(26);    // type
    if (cls == 6) return P(25);    // function
    if (cls == 7) return P(29);    // punctuation
    if (cls == 8) return P(28);    // constant
    if (cls == 9) return P(27);    // variable
    if (cls == 10) return P(21);   // control keyword
    return P(1);
}

vec3 editor(vec2 p, vec2 size, float margin, bool vs)
{
    int nRows = rows();
    float count = float(nRows);
    float lh = textSize * 1.36, cellH = lh / LINE_GAP, cw = cellH * gAspect;
    float gutter = margin + cw * 5.5;
    float rowsVis = floor(size.y / lh);
    float sbx = size.x - 14.0;
    bool mini = minimap && !vs;

    // The cursor: on the last line whose typing has begun.
    int cRow = max(gCursorRow, 0);
    bool started = gCursorRow >= 0;
    float rowT = started ? gT - lineTime(cRow) : 0.0;
    int ind = lineIndent(cRow), len = lineLength(cRow);
    float typedC = rowT * gCps;
    float cursorCol = started ? float(ind) + min(floor(typedC), float(len - ind)) : 0.0;
    bool idle = !started || typedC >= float(len - ind);

    float rowF = gCursorRow <= 0 ? 0.0 : float(cRow) - 1.0 + smoothstep(0.0, 0.12, rowT);
    float sc = follow ? max(scroll, rowF - (rowsVis - 4.0)) : scroll;
    float visibleCols = (sbx - (mini ? 96.0 : 0.0) - gutter) / cw - 1.0;
    float left = follow ? max(0.0, cursorCol - (visibleCols - 6.0)) : 0.0;

    float yy = p.y / lh + sc;
    int line = int(floor(yy));
    float fy = (fract(yy) * lh - (lh - cellH) * 0.5) / cellH;

    vec3 c = P(0);
    if (line == cRow && started) c = P(4);
    if (vs) put(c, mix(P(0), P(6), 0.6), bx(p, -1.0, -1.0, margin - 2.0, size.y + 1.0));

    if (line >= 0 && line < nRows && there(lineTime(line)))
    {
        float xr = (gutter - cw * 1.5 - p.x) / cw, k = floor(xr);
        if (xr >= 0.0 && k < 4.0)
        {
            float v = floor(float(line + 1) / pow(10.0, k) + 0.001);
            if (v > 0.0) put(c, line == cRow ? P(3) : P(2), glyph(48 + int(mod(v, 10.0)), vec2(1.0 - fract(xr), fy)));
        }
        if (vs) put(c, vec3(0.34, 0.65, 0.29), bx(p, gutter - cw * 1.1, -1.0, gutter - cw * 1.1 + 3.0, size.y + 1.0));

        float x = (p.x - gutter) / cw + left;
        int ci = int(floor(x));
        if (p.x >= gutter && ci >= 0 && ci < cols())
        {
            vec4 t = cell(ci, line);
            float ct = charTime(ci, line);
            float shown = ct >= tail ? 1.0 : smoothstep(ct, ct + 0.04, gT);
            put(c, tokenColour(int(t.g * 255.0 + 0.5)), glyph(int(t.r * 255.0 + 0.5), vec2(fract(x), fy)) * shown);
        }
        if (line == cRow)
        {
            float cx = gutter + (cursorCol - left) * cw;
            float blink = idle ? step(fract(uTime * 1.1), 0.55) : 1.0;
            put(c, P(1), blink * step(cx, p.x) * step(p.x, cx + 1.6) * step(0.0, fy) * step(fy, 1.0));
        }
    }

    if (mini)
    {
        float mx = p.x - (sbx - 96.0);
        if (mx >= 0.0 && mx < 96.0)
        {
            c = P(0);
            int ml = int(floor(p.y / 3.0)), mc = int(floor(mx / 1.2));
            if (ml < nRows && mc < cols())
            {
                vec4 t = cell(mc, ml);
                if (t.r * 255.0 > 32.5 && there(charTime(mc, ml))) put(c, tokenColour(int(t.g * 255.0 + 0.5)), 0.6 * step(fract(p.y / 3.0), 0.67));
            }
            put(c, P(1), 0.08 * bx(p, sbx - 96.0, sc * 3.0, sbx, (sc + rowsVis) * 3.0));
        }
    }
    if (p.x > sbx)
    {
        c = P(0);
        float span = max(count + rowsVis * 0.5, rowsVis), e = vs ? 3.0 : 0.0;
        put(c, P(1), 0.16 * bx(p, sbx + e, sc / span * size.y, size.x - e, (sc + rowsVis) / span * size.y));
        put(c, P(19), bx(p, sbx, -1.0, sbx + 1.0, size.y + 1.0));
    }
    return c;
}

vec3 codeLayout(vec2 p, vec2 W)
{
    float sw = sidebar ? 250.0 : 0.0, x0 = 48.0 + sw, sy = W.y - 22.0;
    vec3 c;
    if (p.y < 30.0)
    {
        c = P(10);
        put(c, P(18), bx(p, 10.0, 8.0, 24.0, 22.0));
        float nw = nameW(20.0), tx = (W.x - nw - 8.0 - labelW(0, 20.0)) * 0.5;
        put(c, P(11), 0.9 * name(p - vec2(tx, 4.0), 20.0));
        put(c, P(11), 0.9 * label(0, p - vec2(tx + nw + 8.0, 4.0), 20.0));
        put(c, P(11), winCtl(vec2(W.x - p.x, p.y - 15.0)));
    }
    else if (p.y >= sy)
    {
        c = P(16);
        vec3 f = P(17);
        put(c, f, ol(p - vec2(14.0, sy + 11.0), -4.0, -4.0, 4.0, 4.0));
        put(c, f, label(5, p - vec2(26.0, sy + 2.0), 18.0));
        put(c, f, label(6, p - vec2(W.x - 16.0 - labelW(6, 18.0), sy + 2.0), 18.0));
        put(c, P(19), bx(p, -1.0, sy - 1.0, W.x + 1.0, sy + 1.0));
    }
    else if (p.x < 48.0)
    {
        c = P(8);
        float k = floor((p.y - 30.0) / 48.0);
        if (k < 5.0) put(c, P(9), (k == 0.0 ? 1.0 : 0.45) * icon(k, vec2(p.x - 24.0, mod(p.y - 30.0, 48.0) - 24.0)));
        put(c, P(9), bx(p, -1.0, 30.0, 2.0, 78.0));
        put(c, P(19), bx(p, 47.0, 0.0, 49.0, W.y));
    }
    else if (p.x < x0)
    {
        c = P(6);
        vec3 f = P(7);
        float lx = p.x - 48.0;
        put(c, f, 0.75 * label(7, vec2(lx - 20.0, p.y - 39.0), 17.0));
        put(c, f, label(8, vec2(lx - 24.0, p.y - 66.0), 18.0));
        float r = floor((p.y - 90.0) / 22.0);
        if (r >= 0.0 && r < 12.0)
        {
            vec2 rp = vec2(lx - 14.0, p.y - 91.0 - r * 22.0);
            if (r == float(treeRow))
            {
                put(c, P(5), 0.55);
                put(c, f, name(rp - vec2(15.0 + 13.0 * float(treeIndent), 0.0), 20.0));   // the open file's row
            }
            put(c, f, label(9 + int(r), rp, 20.0));
        }
        put(c, P(19), bx(p, x0 - 1.0, 0.0, x0 + 1.0, W.y));
    }
    else if (p.y < 65.0)
    {
        c = P(12);
        float x = x0, w1 = 0.0;
        for (int i = 1; i <= 3; i++)
        {
            bool act = i == 1;
            float w = (act ? nameW(20.0) : labelW(i, 20.0)) + 62.0;
            if (act) w1 = w;
            if (p.x >= x && p.x < x + w)
            {
                c = act ? P(13) : P(14);
                vec2 tp = p - vec2(x + 30.0, 37.0);
                put(c, P(act ? 1 : 15), act ? name(tp, 20.0) : label(i, tp, 20.0));
                put(c, P(act ? 25 : 15), bx(p, x + 12.0, 43.0, x + 21.0, 52.0));
                if (act)
                {
                    put(c, P(18), bx(p, x - 1.0, 29.0, x + w, 31.5));
                    put(c, P(1), 0.7 * xs(p - vec2(x + w - 16.0, 47.5), 4.0));
                }
                put(c, P(19), bx(p, x + w - 1.0, 29.0, x + w + 1.0, 66.0));
            }
            x += w;
        }
        if (p.x >= x0 + w1) put(c, P(19), bx(p, x0, 64.0, W.x + 1.0, 66.0));
    }
    else if (p.y < 87.0)
    {
        c = P(0);
        put(c, P(2), label(4, p - vec2(x0 + 16.0, 67.0), 18.0));
        put(c, P(2), name(p - vec2(x0 + 26.0 + labelW(4, 18.0), 67.0), 18.0));
    }
    else
    {
        c = editor(p - vec2(x0, 87.0), vec2(W.x - x0, sy - 87.0), 0.0, false);
    }
    return c;
}

vec3 vsLayout(vec2 p, vec2 W)
{
    float sw = sidebar ? 330.0 : 0.0, sy = W.y - 24.0, by = sy - 26.0, dx1 = W.x - sw;
    vec3 c;
    if (p.y < 34.0)
    {
        c = P(10);
        vec3 f = P(11);
        put(c, P(18), bx(p, 12.0, 9.0, 28.0, 25.0));
        put(c, f, label(21, p - vec2(44.0, 7.0), 20.0));
        float mx = 62.0 + labelW(21, 20.0);
        put(c, f, label(44, p - vec2(mx, 7.0), 20.0));
        float sx = mx + labelW(44, 20.0) + 20.0;
        put(c, mix(P(10), f, 0.1), bx(p, sx, 6.0, sx + 200.0, 28.0));
        put(c, P(19), ol(p, sx, 6.0, sx + 200.0, 28.0));
        put(c, f, 0.6 * step(abs(length(p - vec2(sx + 14.0, 17.0)) - 4.5), 0.7));
        put(c, f, 0.6 * label(30, p - vec2(sx + 28.0, 8.0), 18.0));
        put(c, f, label(27, p - vec2(sx + 220.0, 7.0), 20.0));
        put(c, f, winCtl(vec2(W.x - p.x, p.y - 17.0)));
    }
    else if (p.y < 66.0)
    {
        c = P(8);
        vec3 f = P(9);
        put(c, f, 0.6 * step(abs(length(p - vec2(22.0, 50.0)) - 7.0), 0.7));
        put(c, f, 0.3 * step(abs(length(p - vec2(46.0, 50.0)) - 7.0), 0.7));
        float k = floor((p.x - 70.0) / 24.0);
        if (k >= 0.0 && k < 4.0) put(c, f, 0.5 * ol(vec2(mod(p.x - 70.0, 24.0), p.y), 5.0, 43.0, 19.0, 57.0));
        put(c, mix(P(8), f, 0.08), max(bx(p, 180.0, 39.0, 270.0, 61.0), bx(p, 276.0, 39.0, 350.0, 61.0)));
        put(c, P(19), max(ol(p, 180.0, 39.0, 270.0, 61.0), ol(p, 276.0, 39.0, 350.0, 61.0)));
        put(c, f, label(23, p - vec2(188.0, 41.0), 18.0));
        put(c, f, label(24, p - vec2(284.0, 41.0), 18.0));
        vec2 e = p - vec2(366.0, 50.0);
        put(c, vec3(0.35, 0.75, 0.35), step(0.0, e.x) * step(abs(e.y), (11.0 - e.x) * 0.6));
        put(c, f, label(25, p - vec2(384.0, 41.0), 18.0));
        put(c, P(19), bx(p, -1.0, 65.0, W.x + 1.0, 67.0));
    }
    else if (p.y >= sy)
    {
        c = P(16);
        put(c, P(17), label(26, p - vec2(10.0, sy + 3.0), 19.0));
        put(c, P(17), label(6, p - vec2(W.x - 16.0 - labelW(6, 19.0), sy + 3.0), 19.0));
    }
    else if (p.y >= by)
    {
        c = P(12);
        put(c, P(15), label(43, p - vec2(34.0, by + 3.0), 19.0));
    }
    else if (p.x < 26.0)
    {
        c = P(12);
        put(c, P(15), 0.3 * max(bx(p, 8.0, 76.0, 18.0, 150.0), bx(p, 8.0, 158.0, 18.0, 232.0)));
    }
    else if (p.x >= dx1)
    {
        vec2 q = p - vec2(dx1, 66.0);
        vec3 f = P(7);
        c = P(6);
        if (q.x < 6.0) c = P(12);
        else if (q.y < 26.0)
        {
            c = P(12);
            put(c, P(15), label(22, q - vec2(14.0, 3.0), 19.0));
        }
        else if (q.y < 52.0)
        {
            float k = floor((q.x - 12.0) / 24.0);
            if (k >= 0.0 && k < 6.0) put(c, f, 0.45 * ol(vec2(mod(q.x - 12.0, 24.0), q.y), 5.0, 32.0, 19.0, 46.0));
        }
        else if (q.y < 82.0)
        {
            put(c, mix(P(6), f, 0.06), bx(q, 12.0, 55.0, sw - 8.0, 78.0));
            put(c, P(19), ol(q, 12.0, 55.0, sw - 8.0, 78.0));
        }
        else
        {
            float r = floor((q.y - 86.0) / 22.0);
            if (r >= 0.0 && r < 12.0)
            {
                vec2 rp = vec2(q.x - 14.0, q.y - 87.0 - r * 22.0);
                if (r == 7.0)
                {
                    put(c, P(5), 0.6);
                    put(c, f, name(rp - vec2(54.0, 0.0), 20.0));   // the open file's row
                }
                put(c, f, label(31 + int(r), rp, 20.0));
            }
        }
        if (q.x >= 6.0) put(c, P(19), bx(q, 5.0, -1.0, 7.0, W.y));
    }
    else if (p.y < 94.0)
    {
        c = P(12);
        float x = 26.0;
        for (int i = 1; i <= 3; i++)
        {
            bool act = i == 1;
            float w = (act ? nameW(19.0) : labelW(i, 19.0)) + 44.0;
            if (p.x >= x && p.x < x + w - 2.0)
            {
                c = act ? P(13) : P(14);
                vec3 f = act ? on(P(13)) : P(15);
                vec2 tp = p - vec2(x + 10.0, 70.0);
                put(c, f, act ? name(tp, 19.0) : label(i, tp, 19.0));
                if (act) put(c, f, 0.8 * xs(p - vec2(x + w - 16.0, 80.0), 3.5));
            }
            x += w;
        }
        put(c, P(13), bx(p, 25.0, 92.0, dx1 + 1.0, 95.0));
    }
    else if (p.y < 122.0)
    {
        c = mix(P(0), P(6), 0.5);
        float wide = (dx1 - 26.0) / 3.0;
        float k = min(floor((p.x - 26.0) / wide), 2.0), lx = p.x - 26.0 - k * wide;
        put(c, P(19), ol(vec2(lx, p.y), 1.0, 96.0, wide - 1.0, 120.0));
        vec2 tp = vec2(lx - 10.0, p.y - 99.0);
        put(c, P(1), k == 1.0 ? name(tp, 19.0) : label(27 + int(k), tp, 19.0));
        vec2 e = vec2(lx - (wide - 14.0), p.y - 106.0);
        put(c, P(1), 0.7 * step(0.0, e.y) * step(abs(e.x), 4.0 - e.y));
    }
    else
    {
        c = editor(p - vec2(26.0, 122.0), vec2(dx1 - 26.0, by - 122.0), 22.0, true);
    }
    return c;
}

void mainImage(out vec4 fragColor, in vec2 fragCoord)
{
    // Split panes: show only the part of the window between cropX0 and cropX1 (fractions of the width).
    float cu = fragCoord.x / uResolution.x;
    if (cu < cropX0 || cu > cropX1) { fragColor = vec4(0.0); return; }

    gLook = float(clamp(look, 0, 29));
    gAspect = (codeFontSize.x / 16.0) / (codeFontSize.y / 6.0);
    // Manual typing: keyframe Typing clock to type a part, hold while it is explained, then go on.
    gT = manual ? clock : uTime - delay;
    gCps = typingSpeed();

    int nRows = rows();
    gCursorRow = -1;
    if (gT >= 0.0 && nRows > 0)
    {
        int a = 0, b = nRows - 1;
        for (int k = 0; k < 16; k++)
        {
            if (a > b) break;
            int mid = (a + b) / 2;
            if (lineTime(mid) <= gT) { gCursorRow = mid; a = mid + 1; } else { b = mid - 1; }
        }
    }

    // The window text comes in three sets, picked by the title's extension: .lua, C-like, .cs
    int tl = lineLength(nRows);
    gLang = 1.0;
    if (tl >= 3)
    {
        int c1 = chr(tl - 1, nRows), c2 = chr(tl - 2, nRows), c3 = chr(tl - 3, nRows);
        if (c1 == 97 && c2 == 117 && c3 == 108) gLang = 0.0;
        else if (c1 == 115 && c2 == 99 && c3 == 46) gLang = 2.0;
    }

    bool vs = chrome < 0 ? look >= 20 : chrome == 1;
    gS = uResolution.y / 1080.0 * zoom;
    vec2 full = uResolution / gS;
    vec2 fp = vec2(fragCoord.x, uResolution.y - fragCoord.y) / gS;
    float m = inset * full.y;
    vec2 p = fp - m, W = full - 2.0 * m;

    vec2 uv = fragCoord / uResolution;
    vec3 back = mix(backdropA, backdropB, uv.x * 0.6 + (1.0 - uv.y) * 0.4);
    float r = m > 0.0 ? 9.0 : 0.0;
    back *= 1.0 - 0.5 * exp(-max(rbox(p - vec2(0.0, 10.0), W, r), 0.0) / 22.0);
    float mask = clamp(0.5 - rbox(p, W, r) * gS, 0.0, 1.0);

    vec3 c = back;
    if (mask > 0.0)
    {
        vec3 w = vs ? vsLayout(p, W) : codeLayout(p, W);
        c = mix(back, w, mask);
    }
    fragColor = vec4(c, 1.0);
}
