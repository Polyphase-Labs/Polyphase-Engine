# Porting Games into Polyphase

Reference for the mapping between another engine and Polyphase, with Kitlig Play as the worked source. The
procedure and the list of traps are in `.claude/skills/polyphase-port/SKILL.md`. Tools are in `Tools/Port/`.
A short version of this is compiled into the editor, as the MCP `guide` tool
(`Engine/Source/Editor/ControllerServer/ControllerServerGuide.inl`). Keep the two in step.

## Where a port goes, and how an app drives one

A port lives inside its Kitlig project: source in `web/<slug>`, read only, and the Polyphase project in `dev/<slug>`,
same slug. `project new` names the project from the folder, so the file is `dev/<slug>/<slug>.octp`. `portTarget` in
`Tools/Port/common.mjs` computes these paths.

Kitlig is the intended front end. It launches `Polyphase.exe -mcp <port>`, connects as an MCP client, and offers
Port to Polyphase and Send to Polyphase. Nothing in Kitlig knows about this yet. Until it does, keep the connection
open: `Tools/Port` stays usable as a library, with JSON in and out, no dependence on Claude, this repo's location or a
shell, paths and the port passed in, progress as `onEvent` events, and failures as `PortError`. See
`Tools/Port/README.md`.

## Files

| File | Purpose |
|---|---|
| `Tools/Port/index.mjs` | Every tool as a library, for a host app |
| `Tools/Port/common.mjs` | `PortError`, events, `portTarget` |
| `Tools/Port/pmcp.mjs` | MCP client and CLI, plain fetch |
| `Tools/Port/prep-assets.mjs` | Audio to 44.1 kHz wav, power-of-two textures, `.woff2` to `.ttf` |
| `Tools/Port/ribbon.mjs` | Bends kit meshes along a centreline into a seamless `.glb` |
| `Tools/Port/font-map.mjs` | CSS to the list of font assets a port needs |
| `Tools/Port/kitlig-scene.mjs` | Kitlig Play scene JSON to `batch` requests. Kitlig-specific |
| `Tools/Port/drive-test.mjs`, `follow-line.mjs` | Plays a game from a rules module |
| `Tools/Port/nav-test.mjs` | Walks menus from a steps file |

## Coordinates

Y is up and handedness matches three.js, so positions and yaw copy across unchanged. Rotation is in degrees.
`Node3D:SetRotation` is Rz*Ry*Rx: X is applied first. three.js Euler XYZ is Rx*Ry*Rz, Z first, so yaw-only rotation
matches, and anything on more than one axis needs `SetRotationQuat(Vec(x, y, z, w))`.

A `Camera3D` looks along -Z. An engine whose objects face +Z needs the camera turned 180 about Y inside a parent that
keeps the source's transform: then child viewmodels and offsets copy across unchanged. Kitlig Play's Camera works this
way. A `DirectionalLight3D` shines along the opposite of `GetForwardVector`, so a light travelling down and towards +Z is
Rotation `[30, 0, 0]`. A Kitlig directional light points at its local -Y, not along its forward axis.

## Scene and entities

| Kitlig Play | Polyphase |
|---|---|
| Scene JSON | Scene asset, built by a script of `batch` requests |
| Entity with `parentId` | Node with `parent` |
| Empty entity | `Node3D` |
| Entity with `parentId`, transform | `node create` takes world `position`, `rotation`, `scale`, and attaching keeps the world transform. A child of a placed parent lands at the world origin unless you set its `Position`, `Rotation`, `Scale` properties, which are local |
| `enabled: false` | `SetVisible(false)`, or park it out of sight |
| Tags | `Tags` property |
| `settings.background`, `settings.sky` | `Skybox3D` node with a material; see Materials |
| `settings.ambientColor` | Scene asset `Set Ambient Light Color`, `Ambient Light Color` |
| `settings.fog` | Scene asset `Set Fog`, `Fog Enabled`, `Fog Color`, `Fog Near`, `Fog Far` |

## Components

| Kitlig Play | Polyphase |
|---|---|
| `MeshRenderer` primitive `box`, `cone`, `cylinder`, `sphere` | `StaticMesh3D` with `SM_Cube`, `SM_Cone`, `SM_Cylinder`, `SM_Sphere`. These are 2 units wide, so halve a unit scale |
| `MeshRenderer` model, uniform scale, few | Linked scene: `node create` with `scene` |
| `MeshRenderer` model with a skeleton | `SkeletalMesh3D` with an asset from `assets import` with `combine: true`. A scene import makes static meshes of it. `PlayAnimation(name, slot, loop, speed, weight)` takes the clip names from the file |
| `MeshRenderer.color` on a mesh | No per-node colour on `StaticMesh3D`: a material each, or swap with `SetMaterialOverride` |
| `MeshRenderer` model, uniform scale, many | `InstancedMesh3D` per mesh |
| `MeshRenderer` model, non-uniform scale | One leaf `StaticMesh3D` per mesh, plus the kit's node offset, scaled |
| `MeshRenderer.castShadow` | `Cast Shadows` |
| `Light` directional | `DirectionalLight3D`. Fit `Intensity` to a screenshot |
| `Light` point | `PointLight3D`: `Color`, `Intensity`, `Radius`, `Cast Shadows` |
| `Light` hemisphere | Ambient light on the scene asset |
| `Camera` | `Camera3D`: `Field Of View`, `Near Plane`, `Far Plane`, `Main Camera` |
| `OrbitCamera`, `FollowCamera` | Lua in `Tick`, with `cam:SetPosition` and `cam:LookAt` |
| `ParticleSystem` | `ParticleSystem` asset plus a `Particle3D` node. See Particles |
| `AudioSource` | `Audio.PlaySound2D` from Lua |
| `Script` | Lua script on a node: `node_properties set` name `Script`, then `script_set` for fields |
| `UIOverlay` | Widgets under the Canvas. See UI |
| `Spline` plus repeated pieces | `ribbon.mjs`, or Lua data tables |
| `Collider`, `RigidBody` | `Collision`, and `Physics` only for a dynamic body. Or, for the source's exact feel, port its physics to Lua: Kitlig Play's is axis-aligned boxes, a few hundred lines. Dump static colliders into a generated Lua table |
| `Trigger` | `Overlaps` with Lua `OnBeginOverlap`, or a distance check in Lua |

## Materials

| Source | Polyphase |
|---|---|
| PBR colour | `MaterialLite`: `Shading Model` 1, `Color`. Imported glTF colours arrive by themselves |
| Unlit | `Shading Model` 0 |
| `transparent`, `opacity` | `Blend Mode` 2, `Opacity`. Additive is `Blend Mode` 3 |
| `emissive` | `Emission` |
| `metalness`, `roughness` | No equivalent: use `Specular` and `Shininess` |
| Panorama sky | Unlit material with `Texture 0`, `Sort Priority` -1000, `Disable Depth Test` true, `Cull Mode` 2, on a `Skybox3D` node, `Material Override`. It arrives at scale 500, so set the camera's `Far Plane` past that, and move it with the camera. Set `UV Scale 0` to `[-1, 1]`: a three.js panorama comes out mirrored otherwise |
| Cubemap sky | Rebuild it as a panorama first. A skybox is one texture on a sphere |
| Fragment shader | No custom shaders from MCP. Bake a texture, then animate from Lua: `material:SetUvOffset`, `material:SetColor`. A periodic shader bakes to a frame atlas, and a radial one can stay still and turn its quad |

## Particles

Create a `ParticleSystem` asset and set properties with `asset_properties`:

| Kitlig Play | Polyphase |
|---|---|
| `rate` | `Spawn Rate`. For a burst: `Spawn Rate` 0, `Burst Count`, `Loop Mode` 0 |
| `maxParticles` | `Max Particles` |
| `lifetime` | `Lifetime Min`, `Lifetime Max` |
| `speed`, `direction`, `spread` | `Velocity Min`, `Velocity Max` as a box around the direction. `Radial Velocity` for an outward burst |
| `startSize`, `endSize` | `Size Min`, `Size Max` as `[w, h]`. `Scale Start`, `Scale End` are `[x, y]` too |
| `gravity` | `Acceleration` |
| `startColor`, `endColor`, opacity | `Color Start`, `Color End` |
| `additive` | Material with `Blend Mode` 3 |

The material wants `Vertex Color Mode` 1 and a soft texture such as the engine's `T_Radial`. On the `Particle3D`
node set `Auto Emit` and `Emit` false and `Always Simulate` true, then drive it from Lua: `EnableEmission(on)`,
and `Reset()` then `EnableEmission(true)` for a burst.

## Audio

| Source | Polyphase |
|---|---|
| mp3, ogg, m4a | wav at 44.1 kHz, with `prep-assets.mjs audio` |
| `api.playSound(id, { volume })` | `Audio.PlaySound2D(asset, volume, pitch, start, loop)` |
| Looping sound changing pitch | `Audio.UpdateSound(asset, volume, pitch)` |
| Stop all | `Audio.StopAllSounds()` |
| Is it playing | `Audio.IsSoundPlaying(asset)` |

## Fonts

| CSS | Polyphase |
|---|---|
| `font-family` plus `font-weight` plus `font-style` | One `Font` asset each |
| `@font-face` `.ttf`, `.otf`, `.woff` | `assets import` |
| `@font-face` `.woff2` | The `.woff` beside it, or `prep-assets.mjs fonts` |
| System fonts: Segoe UI, Arial, Helvetica | Can't ship. Use an open face such as Roboto |
| `font-size` | `Text Size`. Set the font's `fontSize` at or above the largest size used, up to 96 |
| `-webkit-text-stroke` | `Outline Size`, `Outline Color`, on the Vulkan renderer |
| `text-shadow` | No equivalent |
| `letter-spacing`, `text-transform` | Not available. Uppercase the string yourself |

## UI

| HTML | Polyphase |
|---|---|
| `position: absolute` with edges | `Anchor`, `Offset`, `Size` in pixels |
| `inset: 0` | `Anchor` 16 |
| `<div>` with background | `Quad`: `Color`, `Corner Radius`, `Border Width`, `Border Color` |
| Text | `Text`: `Text`, `Text Size`, `Hori Justification`, `Vert Justification`, `Color` |
| `<button>` | `Button`: `Normal Color`, `Hovered Color`, `Pressed Color`, `Text`, `Text-Color`, `Font`, `Corner Radius` |
| `opacity` or rgba panel holding content | Plain `Widget` with a backdrop `Quad` and the content as siblings |
| Gradient | `quad:SetVertexColors(tl, tr, bl, br)` |
| `<canvas>` lines, such as a minimap | `Poly`: `AddVertex`, `ClearVertices`, `SetLineWidth` |
| `display: none` | `SetVisible(false)` |
| Flex and grid | No layout engine: compute the offsets |
| `transform: skew` | Not available |

Anchors: 0 top left, 1 top middle, 2 top right, 3 middle left, 4 middle, 5 middle right, 6 bottom left, 7 bottom
middle, 8 bottom right, 16 fill.

## Script API: Kitlig Play to Lua

| Kitlig Play `api.` | Lua |
|---|---|
| `find(id)` | `world:FindNode('Id')`, with `local world = self:GetWorld()` |
| `getPosition(e)`, `setPosition(e, x, y, z)` | `node:GetPosition()`, `node:SetPosition(Vec(x, y, z))` |
| `setRotation(e, x, y, z)` | `node:SetRotation(Vec(x, y, z))` |
| `rotate(e, ...)` | Read `GetRotation`, add, set |
| `lookAt(e, x, y, z)` | `node:LookAt(Vec(x, y, z))` |
| `setEnabled(e, on)` | `node:SetVisible(on)` |
| `setProp`, `getProp` | The node's setter, such as `cam:SetFieldOfView` |
| `destroy(e)`, `spawn(...)` | Prefer pooling: park nodes and reuse them |
| `loadScene(name)` | `world:LoadScene('SC_Name')`. It lands next frame |
| `currentScene()` | `world:GetLoadedSceneName()`, but it's empty for the scene `play start` began in. The root node's name gives it: `SC_Level1_Root` |
| `isKeyDown(k)`, `wasKeyPressed(k)` | `Input.IsKeyDown(Key.W)`, `Input.IsKeyPressed(Key.F)` |
| `gamepadButton(b)` | `Input.IsGamepadDown(Gamepad.A)`, `Input.IsGamepadPressed(Gamepad.A)` |
| `gamepadAxis(a)`, `axis(...)` | `Input.GetGamepadAxis(Gamepad.AxisLX)` |
| `isTouch()`, `setTouchVisible()` | Drop them, unless targeting touch |
| `playSound(id, o)` | `Audio.PlaySound2D(LoadAsset('sfx_id'), o.volume)` |
| `playParticles`, `stopParticles` | `node:EnableEmission(true)`, `EnableEmission(false)` |
| `burstParticles(e)` | `node:Reset(); node:EnableEmission(true)` |
| `uiSetText(id, s)` | `widget:SetText(s)`. Cache it: only call when the text changes |
| `uiSetHtml(id, html)` | Separate widgets, updated one by one |
| `uiShow`, `uiHide` | `widget:SetVisible(on)` |
| `uiOnClick(id, fn)` | `button.OnActivated = function() end` |
| `clamp`, `approach`, `damp` | Write them in Lua: `damp` is `b + (a - b) * math.exp(-k * dt)` |
| `shake(strength)` | Offset the camera in Lua |
| `emit`, `on` | Call functions directly, or signals |
| `onUpdate(dt)` | `function Name:Tick(dt)` |
| `start()` | `function Name:Start()`, on the script's first Tick. Order isn't guaranteed, and can differ on the first play after a launch. Don't count on another script's Start: share setup through a function that runs once per scene, keyed on `root:GetNodeId()` |

## JavaScript to Lua

| JavaScript | Lua |
|---|---|
| Numbers are doubles | Lua here is built with `LUA_32BITS`: floats are 32-bit and integers stop at 2147483647. At x = 50 a float moves in steps of 4e-6, so `a + b - b == a` can fail, and any `<` that decided touching from overlapping in a source's physics needs a small tolerance. Times and counters drift too: keep them short-lived. Also Lua 5.3, so `math.atan(y, x)` and `//` work |
| `array[0]` | Tables start at 1. Emit data with `[0]=` to keep the source's indices: `{[0]={1,2},{3,4}}` |
| `array.length` | `#t`, which doesn't count `[0]` |
| `array.push(x)` | `t[#t + 1] = x` |
| `for (const x of a)` | `for _, x in ipairs(a) do` |
| `!==`, `&&`, `\|\|`, `!` | `~=`, `and`, `or`, `not` |
| `0`, `''` are false | Both are true. Only `nil` and `false` are false |
| `x ? a : b` | `x and a or b`, unless `a` can be false |
| `Math.atan2(y, x)` | `math.atan(y, x)` |
| `x += 1`, `x++` | `x = x + 1` |
| `a + b` on strings | `a .. b` |
| `a % b` on negatives | Lua's result takes the divisor's sign, so a wrap needs no fix-up |
| `class` with `this` | Script table with `self` |
| Closures | The same |

## Porting a physics loop

Port it line for line, then prove it against the source: run the source's own algorithm in Node, in doubles, on the same
colliders with the same input, and compare where each stops. That splits "my port is wrong" from "the original does
this" in minutes. `dev/dungeon-blaster/Tools/reference-physics.mjs` is the shape.

## Testing contract

| Need | How |
|---|---|
| Read state | One function in the script returning JSON, called through `lua eval` |
| Press something | The `input` tool only |
| Set up a test | Marked setup steps, kept out of shipped scripts. `debug.getupvalue` reaches a script's locals |
| See it | `view game`; `view editor` for the whole window |
| Errors | `view log` with `minSeverity` 2 |
| Stuck player | Walk every room, hug every wall and pass every gap by input, reading position over time. `dev/dungeon-blaster/Tools/walk-test.mjs` |
| A bot that stalls | Give every goal and wait a hard timeout, and fail loudly when nothing in the game changes for 40 s. A bot circling a pickup the game refuses looks exactly like a stuck character |
| Selected button | `Button.GetSelected():GetName()` |
