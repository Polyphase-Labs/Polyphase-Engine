// Steering towards a point ahead on a closed centreline. Heading 0 faces +Z, positive turns left.
export function purePursuit(pts, x, z, heading, speed, index, { lookahead = 10, perSpeed = 0.42, step = 2, deadband = 0.06 } = {}) {
  const ahead = Math.round((lookahead + Math.abs(speed) * perSpeed) / step)
  const target = pts[(index + ahead) % pts.length]
  const want = Math.atan2(target[0] - x, target[1] - z)
  const err = Math.atan2(Math.sin(want - heading), Math.cos(want - heading))
  return { err, steer: err > deadband ? 'left' : err < -deadband ? 'right' : null }
}
