// Code editor window. Textures come from Tools/TutorialScripts/CodeEditor/make_code_textures.py.
const float COLS = 128.0;
const float TEXH = 256.0;
float gLook, gS, gTyped;

vec3 P(int s) { return textureLod(pal, vec2((float(s) + 0.5) / 30.0, 1.0 - (gLook + 0.5) / palSize.y), 0.0).rgb; }
vec3 T(float x, float y) { return floor(textureLod(code, vec2((x + 0.5) / COLS, 1.0 - (y + 0.5) / TEXH), 0.0).rgb * 255.0 + 0.5); }
float ord(vec3 t) { return t.b < 128.0 ? 1.0e6 : t.r + t.g * 256.0; }
float lineStart(float l) { return ord(T(127.0, 120.0 + l)); }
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

float glyph(float ch, vec2 q, vec2 px)
{
    float i = ch - 32.0;
    if (i < 1.0 || i > 94.0) return 0.0;
    vec2 cell = vec2(mod(i, 16.0), floor(i / 16.0));
    float a = 0.0;
    for (int k = 0; k < 4; k++)
    {
        vec2 o = (vec2(float(k & 1), float(k >> 1)) - 0.5) * 0.5 * px;
        vec2 g = clamp(q + o, 0.0, 1.0);
        vec2 uv = (cell * vec2(40.0, 80.0) + 4.0 + g * vec2(32.0, 72.0)) / vec2(640.0, 480.0);
        a += textureLod(atlas, vec2(uv.x, 1.0 - uv.y), 0.0).r;
    }
    return a * 0.25;
}

float labelW(int i, float h) { return T(float(i) + 1.0, 240.0).r * 4.0 * h / 40.0; }
float label(int i, vec2 p, float h)
{
    if (p.y < 0.0 || p.y >= h || p.x < 0.0) return 0.0;
    float s = 40.0 / h;
    vec2 a = p * s;
    if (a.x > 1023.0) return 0.0;
    float r = 0.0;
    for (int k = 0; k < 4; k++)
    {
        vec2 o = (vec2(float(k & 1), float(k >> 1)) - 0.5) * 0.5 * s / gS;
        vec2 t = vec2(a.x + o.x, clamp(a.y + o.y, 0.5, 39.5) + float(i) * 40.0) / vec2(1024.0, 1920.0);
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

vec3 tokenColour(float g)
{
    float cls = floor(g / 8.0 + 0.5);
    return cls < 0.5 ? P(1) : P(19 + int(cls));
}

vec3 editor(vec2 p, vec2 size, float margin, bool vs)
{
    vec3 meta = T(0.0, 240.0);
    float total = meta.r + meta.g * 256.0, count = meta.b;
    float shown = floor(gTyped * total + 0.001);
    float n = min(shown, total - 1.0);
    float lh = textSize * 1.36, cw = lh * 32.0 / 72.0;
    float gutter = margin + cw * 5.5;

    float lo = 0.0, hi = count - 1.0;
    for (int k = 0; k < 7; k++)
    {
        float mid = ceil((lo + hi) * 0.5);
        if (lineStart(mid) <= n) lo = mid; else hi = mid - 1.0;
    }
    float rows = floor(size.y / lh);
    float sc = follow ? max(scroll, lo - rows + 4.0) : scroll;
    float yy = p.y / lh + sc, line = floor(yy), fy = fract(yy);
    vec2 px = vec2(1.0 / (cw * gS), 1.0 / (lh * gS));

    vec3 c = P(0);
    if (line == lo) put(c, P(4), 1.0);
    if (vs) put(c, mix(P(0), P(6), 0.6), bx(p, -1.0, -1.0, margin - 2.0, size.y + 1.0));

    if (line >= 0.0 && line < count && lineStart(line) <= n)
    {
        float xr = (gutter - cw * 1.5 - p.x) / cw, k = floor(xr);
        if (xr >= 0.0 && k < 3.0)
        {
            float v = floor((line + 1.0) / pow(10.0, k) + 0.001);
            if (v > 0.0) put(c, line == lo ? P(3) : P(2), glyph(48.0 + mod(v, 10.0), vec2(1.0 - fract(xr), fy), px));
        }
        if (vs && gTyped < 0.999) put(c, vec3(0.34, 0.65, 0.29), bx(p, gutter - cw * 1.1, -1.0, gutter - cw * 1.1 + 3.0, size.y + 1.0));

        float x = (p.x - gutter) / cw, col = floor(x);
        if (x >= 0.0 && col < 127.0)
        {
            vec3 t = T(col, line);
            float o = ord(T(col, 120.0 + line));
            if (o < shown) put(c, tokenColour(t.g), glyph(t.r, vec2(fract(x), fy), px));
            if (o == n)
            {
                float blink = gTyped < 1.0 ? 1.0 : step(fract(uTime * 1.1), 0.55);
                put(c, P(1), blink * step(fract(x) * cw, 1.6) * step(0.08, fy) * step(fy, 0.92));
            }
        }
    }

    float sbx = size.x - 14.0;
    if (minimap && !vs)
    {
        float mx = p.x - (sbx - 96.0);
        if (mx >= 0.0 && mx < 96.0)
        {
            c = P(0);
            float ml = floor(p.y / 3.0), mc = floor(mx / 1.2);
            if (ml < count && mc < 127.0)
            {
                vec3 t = T(mc, ml);
                if (t.r > 32.5 && ord(T(mc, 120.0 + ml)) < shown) put(c, tokenColour(t.g), 0.6 * step(fract(p.y / 3.0), 0.67));
            }
            put(c, P(1), 0.08 * bx(p, sbx - 96.0, sc * 3.0, sbx, (sc + rows) * 3.0));
        }
    }
    if (p.x > sbx)
    {
        c = P(0);
        float span = max(count + rows * 0.5, rows), e = vs ? 3.0 : 0.0;
        put(c, P(1), 0.16 * bx(p, sbx + e, sc / span * size.y, size.x - e, (sc + rows) / span * size.y));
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
        put(c, P(11), 0.9 * label(0, p - vec2((W.x - labelW(0, 20.0)) * 0.5, 4.0), 20.0));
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
            if (r == T(100.0, 240.0).r) put(c, P(5), 0.55);
            put(c, f, label(9 + int(r), vec2(lx - 14.0, p.y - 91.0 - r * 22.0), 20.0));
        }
        put(c, P(19), bx(p, x0 - 1.0, 0.0, x0 + 1.0, W.y));
    }
    else if (p.y < 65.0)
    {
        c = P(12);
        float x = x0, w1 = 0.0;
        for (int i = 1; i <= 3; i++)
        {
            float w = labelW(i, 20.0) + 62.0;
            if (i == 1) w1 = w;
            if (p.x >= x && p.x < x + w)
            {
                bool act = i == 1;
                c = act ? P(13) : P(14);
                put(c, P(act ? 1 : 15), label(i, p - vec2(x + 30.0, 37.0), 20.0));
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
                if (r == T(100.0, 240.0).g) put(c, P(5), 0.6);
                put(c, f, label(31 + int(r), vec2(q.x - 14.0, q.y - 87.0 - r * 22.0), 20.0));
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
            float w = labelW(i, 19.0) + 44.0;
            if (p.x >= x && p.x < x + w - 2.0)
            {
                bool act = i == 1;
                c = act ? P(13) : P(14);
                vec3 f = act ? on(P(13)) : P(15);
                put(c, f, label(i, p - vec2(x + 10.0, 70.0), 19.0));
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
        put(c, P(1), label(27 + int(k), vec2(lx - 10.0, p.y - 99.0), 19.0));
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
    gLook = float(clamp(look, 0, 29));
    gTyped = clamp(typed, 0.0, 1.0) * (autoType ? clamp(uProgress * 1.3, 0.0, 1.0) : 1.0);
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
