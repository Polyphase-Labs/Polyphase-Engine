// Tutorial call-out: a rounded outline round part of the frame, with the rest dimmed.
// Drag Centre on the player, set Width and Height as fractions of the frame.

float box(vec2 p, vec2 h, float r) {
  vec2 q = abs(p) - h + r;
  return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

void mainImage(out vec4 fragColor, in vec2 fragCoord) {
  float f = max(fade, 0.001);
  float show = smoothstep(0.0, f, uTime) * smoothstep(0.0, f, uDuration - uTime);
  // Work in pixels so the corners stay round on any frame shape.
  vec2 p = fragCoord - centre * uResolution;
  vec2 halfSize = vec2(width, height) * uResolution * 0.5;
  // The outline starts a little large and settles onto the target.
  float settle = 1.0 - smoothstep(0.0, f * 1.5, uTime);
  halfSize += settle * uResolution.y * 0.03;
  float r = min(corner * uResolution.y, min(halfSize.x, halfSize.y));
  float d = box(p, halfSize, r);

  float t = thickness * uResolution.y;
  float beat = 0.5 + 0.5 * sin(uTime * 6.2832 * pulse);
  float line = 1.0 - smoothstep(t * 0.5 - 0.75, t * 0.5 + 0.75, abs(d));
  float glow = exp(-max(d, 0.0) / (uResolution.y * 0.012)) * step(0.0, d) * (0.25 + 0.3 * beat);
  float outside = smoothstep(-1.0, 1.0, d) * dim;

  // The dim sits under the line: black where there is no line.
  float a = max(line, glow);
  float outA = a + outside * (1.0 - a);
  vec3 outCol = lineColor * (a / max(outA, 0.0001));
  fragColor = vec4(outCol, outA * show);
}
