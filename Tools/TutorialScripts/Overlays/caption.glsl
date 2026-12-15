// Tutorial caption: one or two lines of text on a rounded plate, fading in and out.
// Move or trim the clip to retime it; edit the words in the Clip panel.

float plate(vec2 p, vec2 c, vec2 h, float r) {
  vec2 q = abs(p - c) - h + r;
  return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

void mainImage(out vec4 fragColor, in vec2 fragCoord) {
  vec2 uv = fragCoord / uResolution;
  float aspect = uResolution.x / uResolution.y;
  float f = max(fade, 0.001);
  float show = smoothstep(0.0, f, uTime) * smoothstep(0.0, f, uDuration - uTime);
  uv.y -= (1.0 - smoothstep(0.0, f, uTime)) * 0.012;

  vec4 b = vec4(min(line1Box.xy, line1Box.zw), max(line1Box.xy, line1Box.zw));
  if (line2Count > 0) {
    vec4 c = vec4(min(line2Box.xy, line2Box.zw), max(line2Box.xy, line2Box.zw));
    b = vec4(min(b.xy, c.xy), max(b.zw, c.zw));
  }
  vec2 p = vec2(uv.x * aspect, uv.y);
  vec2 centre = vec2((b.x + b.z) * 0.5 * aspect, (b.y + b.w) * 0.5);
  vec2 halfSize = vec2((b.z - b.x) * 0.5 * aspect, (b.w - b.y) * 0.5) + vec2(padding * 1.8, padding);
  float d = plate(p, centre, halfSize, min(halfSize.y, 0.018));
  float px = 1.5 / uResolution.y;
  float back = 1.0 - smoothstep(-px, px, d);
  float edge = (1.0 - smoothstep(0.0, px * 2.0, abs(d))) * 0.6;

  float t = max(textFill(line1, uv), textFill(line2, uv));
  vec3 col = mix(plateColor, accentColor, edge);
  col = mix(col, textColor, t);
  float alpha = max(max(back * plateOpacity, edge * back), t) * show;
  fragColor = vec4(col, alpha);
}
