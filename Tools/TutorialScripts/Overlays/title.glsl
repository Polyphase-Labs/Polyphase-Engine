// Tutorial title card: a heading and a line under it on a soft backdrop.

void mainImage(out vec4 fragColor, in vec2 fragCoord) {
  vec2 uv = fragCoord / uResolution;
  float aspect = uResolution.x / uResolution.y;
  float f = max(fade, 0.001);
  float show = smoothstep(0.0, f, uTime) * smoothstep(0.0, f, uDuration - uTime);

  // Backdrop: a slow diagonal blend with a vignette.
  vec2 q = (uv - 0.5) * vec2(aspect, 1.0);
  float g = 0.5 + 0.5 * sin(q.x * 1.3 + q.y * 1.9 + uTime * 0.25);
  vec3 col = mix(backdropA, backdropB, g);
  col *= 1.0 - 0.45 * dot(q, q);

  // The accent rule draws itself between the two lines.
  float grow = smoothstep(0.1, 0.1 + f * 2.0, uTime);
  vec4 hb = vec4(min(headingBox.xy, headingBox.zw), max(headingBox.xy, headingBox.zw));
  float ruleY = hb.y - 0.03;
  float halfLen = 0.11 * grow;
  float rule = (1.0 - smoothstep(halfLen - 0.002, halfLen + 0.002, abs(q.x)))
             * (1.0 - smoothstep(0.0015, 0.0035, abs(uv.y - ruleY)));
  col = mix(col, accentColor, rule);

  float rise = (1.0 - smoothstep(0.0, f * 1.5, uTime)) * 0.015;
  float h = textFill(heading, uv - vec2(0.0, rise));
  float s = textFill(subheading, uv + vec2(0.0, rise)) * smoothstep(0.25, 0.25 + f, uTime);
  col = mix(col, textColor, h);
  col = mix(col, mix(textColor, accentColor, 0.35), s * 0.92);

  fragColor = vec4(col * show, 1.0);
}
