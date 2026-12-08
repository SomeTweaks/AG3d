# OverlayV2 editor shaders

## Scope

- **Shader:** `src/Shaders/v22ui/OverlayV2.hlsl`
- **Entry points:** `VSMain`, `PSMain`
- **Profiles:** `vs_5_0`, `ps_5_0` (Shader Model 5.0 source; no SM 5.1+ features)
- **Coordinate system:** Y-up, left-handed, clockwise front faces; world-space `POSITION`
- **Rasterizer match:** `FrontCounterClockwise = FALSE`; `CullMode = NONE` is recommended for overlays
- **Shader source matrix:** `#pragma pack_matrix(row_major)`; `ViewProj` is row-major `float4x4`
- **Transform:** `output.Position = mul(float4(input.Position, 1.0f), ViewProj);`; no `World` matrix is applied inside the shader
- **Style:** `DXGI_FORMAT_D32_FLOAT` scene depth is supported in shader-side checks when explicitly bound; forward-Z is the default
- **Not wired into AG3D:** this is a new standalone shader. No `CMakeLists`, `src\Editor`, `src\PCG`, `tools`, `ENGINE_DOCS.md`, or existing shader file needs or receives a change.

The shader is intentionally **LineVertex-compatible**. It does not require `NORMAL`, `TEXCOORD`, per-instance data, screen-space endpoints, or segment-specific inputs. Every mode starts from per-vertex RGBA.

## Vertex layout

This matches `EditorApp::LineVertex`, `lineView`, `lineLayout`, and `UploadLines`:

```cpp
struct LineVertex {
    XMFLOAT3 position; // POSITION, DXGI_FORMAT_R32G32B32_FLOAT, offset 0
    XMFLOAT4 color;    // COLOR0,   DXGI_FORMAT_R32G32B32A32_FLOAT, offset 12
};
```

- `sizeof(LineVertex) == 28`
- `D3D12_VERTEX_BUFFER_VIEW::StrideInBytes == sizeof(LineVertex)`
- Semantic `COLOR0`, semantic index 0, matching HLSL `COLOR0` (`COLOR` + index 0 is equivalent)
- `color.xyz` = per-vertex RGB, `color.w` = per-vertex alpha; authored `[0,1]`
- `POSITION` values are already in world space. Apply any object transform before filling `LineVertex`.
- `COLOR0` is not premultiplied by `Tint` inside `VSMain`. Per-vertex color is preserved before the optional pulse / hover / selected / label / AA adjustments in `PSMain`.

```cpp
const D3D12_INPUT_ELEMENT_DESC overlayV2Layout[] = {
    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0,  0,
     D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    {"COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12,
     D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
};
```

The layout snippet uses `COLOR` + semantic index 0; keep `COLOR0` in HLSL. Existing AG3D uses `COLOR0`, which is the same semantic.

### Topology

- `OVERLAY_V2_MODE_LINE_AA_QUAD`, `OVERLAY_V2_MODE_CITY_NODE_HANDLE` + `OVERLAY_V2_FLAG_NODE_DISC`, `OVERLAY_V2_MODE_DISTANCE_LABEL`, and other quads: **triangle list**, **six vertices per quad**, order `[v0,v1,v2, v0,v2,v3]`, `D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST`, `D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE`.
- Ordinary polylines / selection / brush / grid / gizmo lines: **two vertices per segment**, `D3D_PRIMITIVE_TOPOLOGY_LINELIST`, `D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE`.
- Gizmo arrowheads / scale endpoints / node handles may use either line packets or triangle-list quads as documented below. Create separate PSOs per topology type; a D3D12 PSO cannot switch primitive topology type at draw time.

`VSMain` always emits `QuadUV` and `LineQ`, but those outputs are meaningful only when the caller actually supplies a matching six-vertex quad. They do not magically convert `LINELIST` input into expanded quads.

## Constant buffer

Register **`b0`**. HLSL layout, total size **208 bytes** (13 16-byte rows), 16-byte aligned in C++; a D3D12 CBV allocation is normally rounded up to `D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT` (256 bytes).

```cpp
struct alignas(16) OverlayV2CB {
    XMFLOAT4X4 ViewProj;    // world -> clip
    XMFLOAT4   CameraPos;   // xyz = world camera; w unused
    XMFLOAT4   Viewport;    // x=width, y=height, z=1/width, w=1/height (currently informational)
    XMFLOAT4   PulseParams; // x=speed, y=amount[0..1], z=phase, w=hoverBlend[0..1]
    XMFLOAT4   HoverColor;  // rgb=tint, a=alpha multiplier target
    XMFLOAT4   GridFade;    // minorStart, minorEnd, majorStart, majorEnd
    XMFLOAT4   LabelUVScale;// xy=atlas offset, zw=atlas scale; optional
    XMFLOAT4   ExtraParams; // x=lineWidthPx, y=alphaTest, z=depthBias, w=unused

    UINT       Flags;       // OVERLAY_V2_FLAG_*
    UINT       RenderMode;  // OVERLAY_V2_MODE_*
    UINT       DepthTest;   // shader-side scene-depth test: 0/1
    UINT       _Pad0;

    float      Time;        // seconds
    float      _Pad1;
    float      _Pad2;
    float      _Pad3;
};
```

C++ / DirectXMath upload notes:

```cpp
XMMATRIX viewProj = XMMatrixLookAtLH(/*...*/) *
                    XMMatrixPerspectiveFovLH(/*...*/); // choose project convention
XMFLOAT4X4 viewProjRowMajor;
XMStoreFloat4x4(&viewProjRowMajor, XMMatrixTranspose(viewProj));
```

The existing `FrameCB::viewProj` in AG3D can be reused if it was already prepared for row-major shaders. The key requirement is byte layout + transpose convention, not constructing a second camera.

### Fields that affect output

| Field | Meaning / shader use |
|---|---|
| `ViewProj` | `mul(world, ViewProj)` in `VSMain`. |
| `CameraPos.xyz` | World camera; used for `GRID_MINOR` / `GRID_MAJOR` distance fade. |
| `PulseParams.x` | Pulse angular speed. Pulse phase is `Time * speed + phase`. |
| `PulseParams.y` | Pulse amount clamped `[0,1]`; output scale oscillates `lerp(1-amount, 1+amount, wave)`. |
| `PulseParams.z` | Pulse phase in radians. |
| `PulseParams.w` | Hover blend clamped `[0,1]`. |
| `HoverColor.rgb` | Hover target tint; per-vertex RGB is `lerp`ed toward it. |
| `HoverColor.a` | Hover alpha multiplier target; current alpha is `lerp`ed toward `1 -> HoverColor.a`. |
| `GridFade.x/y` | `GRID_MINOR` `fadeStart`, `fadeEnd`. |
| `GridFade.z/w` | `GRID_MAJOR` `fadeStart`, `fadeEnd`. |
| `LabelUVScale.xy` | Optional atlas rectangle UV offset. |
| `LabelUVScale.zw` | Optional atlas rectangle UV scale. |
| `ExtraParams.x` | `lineWidthPx` reserved for caller-side expanded-quad construction; shader does not widen `LINELIST`. |
| `ExtraParams.y` | `alphaTest` threshold passed to `clip(color.a - threshold)`. |
| `ExtraParams.z` | `depthBias`; forward-Z test uses `sceneDepth < fragmentDepth - bias`, reverse-Z uses `sceneDepth > fragmentDepth + bias`. |
| `Time` | Seconds; pulse uses `sin(Time * PulseParams.x + PulseParams.z)`. |
| `RenderMode` | One `OVERLAY_V2_MODE_*` value per draw. Batch per mode + flags + depth + topology. |
| `Flags` | Feature bit mask below. |
| `DepthTest` | `1` enables shader-side `SceneDepth` rejection. `OVERLAY_V2_FLAG_DEPTH_TEST` is an equivalent flag bit. |

### Grid fade semantic

`dist = length(WorldPos - CameraPos.xyz)`. If `OVERLAY_V2_FLAG_GRID_FADE` is set:

```hlsl
alpha *= 1.0f - smoothstep(start, end, dist);
```

`end` is clamped above `start`. `GRID_MINOR` uses `GridFade.xy`; `GRID_MAJOR` uses `GridFade.zw`. Suggested starting values are minor `(start=25,end=70)`, major `(start=60,end=180)`, but tune against editor grid extent and camera height. `FLT_MAX` for major `end` approximates no fade. Fading changes alpha only; the CPU still emits grid lines, so CPU-side culling is needed to reduce vertex work.

## Render modes

| `RenderMode` | Value | Geometry / purpose |
|---|---:|---|
| `OVERLAY_V2_MODE_SOLID` | 0 | Any solid line/quad, per-vertex RGBA. |
| `OVERLAY_V2_MODE_SELECTION_OUTLINE` | 1 | Selection bounds / outlines; pulsing evaluation enabled; `PulseParams` controls strength. |
| `OVERLAY_V2_MODE_HOVER` | 2 | Hover highlight; `HoverColor` + `PulseParams.w`. |
| `OVERLAY_V2_MODE_GIZMO_TRANSLATE` | 3 | Translate arrows / shafts / arrowheads; editor emits geometry. |
| `OVERLAY_V2_MODE_GIZMO_ROTATE` | 4 | Rotate arcs / rings / ticks; editor emits geometry. |
| `OVERLAY_V2_MODE_GIZMO_SCALE` | 5 | Scale shafts + terminal quads/cubes; editor emits geometry. |
| `OVERLAY_V2_MODE_BRUSH_CIRCLE` | 6 | Terrain / water / foliage brush circle; editor emits surface-projected segments. |
| `OVERLAY_V2_MODE_CITY_BOUNDARY` | 7 | Open or closed city boundary polyline. |
| `OVERLAY_V2_MODE_CITY_NODE_HANDLE` | 8 | Draggable boundary node handle; line circle or quad; optional `NODE_DISC`. |
| `OVERLAY_V2_MODE_ROAD_DRAFT` | 9 | Road draft polyline + node handles + optional preview segment. |
| `OVERLAY_V2_MODE_GRID_MINOR` | 10 | Minor grid lines; independent `GridFade.xy` + `FLAG_GRID_FADE`. |
| `OVERLAY_V2_MODE_GRID_MAJOR` | 11 | Major grid lines; independent `GridFade.zw` + `FLAG_GRID_FADE`. |
| `OVERLAY_V2_MODE_DISTANCE_LABEL` | 12 | Six-vertex label quad; **alpha tested**; optional atlas path. |
| `OVERLAY_V2_MODE_LINE_AA_QUAD` | 13 | Analytic anti-aliased line segment expanded to quad; see local contract. |

No mode creates geometry. `GIZMO_*`, `BRUSH_CIRCLE`, `CITY_*`, `ROAD_DRAFT`, grid, and label modes retain the low-cost shared path while selecting per-draw policy; callers emit the actual packets.

### Feature flags

| Flag | Bit | Effect |
|---|---:|---|
| `OVERLAY_V2_FLAG_DEPTH_TEST` | `1u << 0` | Same shader-side scene-depth test as `DepthTest=1`. |
| `OVERLAY_V2_FLAG_PULSE` | `1u << 1` | Pulse in any mode; selection outline also enables pulse. `PulseParams.y` controls amount. |
| `OVERLAY_V2_FLAG_HOVER` | `1u << 2` | Hover tint + alpha target; hover mode also enables it. |
| `OVERLAY_V2_FLAG_ANTI_ALIAS` | `1u << 3` | Reserved alias; `MODE_LINE_AA_QUAD` itself enables analytic AA. Ordinary `LINELIST` is not converted. |
| `OVERLAY_V2_FLAG_ALPHA_TEST` | `1u << 4` | `clip(color.a - ExtraParams.y)` in any mode. `MODE_DISTANCE_LABEL` applies it anyway. |
| `OVERLAY_V2_FLAG_GRID_FADE` | `1u << 5` | Enable minor/major grid distance fade. |
| `OVERLAY_V2_FLAG_SELECTED` | `1u << 6` | `color.rgb *= 1.12`, `color.a *= 1.08`. |
| `OVERLAY_V2_FLAG_LABEL_ATLAS` | `1u << 7` | Optional atlas sampling in `MODE_DISTANCE_LABEL`; sample RGBA and multiply. |
| `OVERLAY_V2_FLAG_DEPTH_REVERSED` | `1u << 8` | Reverse-Z interpretation for shader-side scene depth. |
| `OVERLAY_V2_FLAG_NODE_DISC` | `1u << 9` | Optional analytic disc + ring in `MODE_CITY_NODE_HANDLE`; requires six-vertex quad. |

**Pulse detail:** pulse scales RGBA, then final output clamps. A gentler outline uses `PulseParams=(2.0,0.25,0,0.35)`, `HoverColor=(1,1,1,1.15)`, `Time=editorTime`. Pulse applies to selection outlines even before checking hover / selected. If only alpha should pulse, change only the shader in a new variant; this shader scales RGB + A together.

**Depth detail:** shader-side checking samples `SceneDepth.Load(int3(pixel,0)).x`, compares `SV_Position.z`, applies `DepthBias`, and `discard`s occluded pixels. `SceneDepth` must be readable, same render resolution / viewport, same projection/depth range, and in `D3D12_RESOURCE_STATE_DEPTH_READ` or `D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE`. Scene depth must not simultaneously be writable unless the API/driver permits read-only depth; normal integration should use fixed-function pipeline depth testing instead. **A CB flag can toggle this shader-side check, but fixed-function `D3D12_DEPTH_STENCIL_DESC.DepthEnable` is a separate PSO choice.** Use pipeline `DepthEnable=true`, `DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ZERO`, `DepthFunc=D3D12_COMPARISON_FUNC_LESS_EQUAL`, `DepthFunc` matching reverse-Z if applicable, and **do not enable both paths unless stricter rejection is intentional**. `DepthBias` here is shader depth-value bias, not `D3D12_RASTERIZER_DESC.DepthBias`. AG3D's currently inspected `psoLineDisplay` uses no depth attachment; choose a different PSO for depth-tested overlays.

## Analytic anti-aliased line quads

`OVERLAY_V2_MODE_LINE_AA_QUAD` uses no new vertex fields. The shader synthesizes local `LineQ` from `SV_VertexID` **only for matching six-vertex quads**.

```hlsl
float OverlayV2DistanceToSegment(float2 p, float2 a, float2 b);
float OverlayV2LineQuadCoverage(float2 q);
```

`OverlayV2DistanceToSegment` returns analytic Euclidean distance to segment `[a,b]`, with `saturate`d projection and `h`. `OverlayV2LineQuadCoverage` uses:

```hlsl
float d = OverlayV2DistanceToSegment(q, float2(0,0), float2(1,0));
float aa = max(fwidth(d), 1e-5f);
float coverage =
    saturate(1.0f - smoothstep(1.0f - aa, 1.0f + aa, d));
```

Local convention generated by `VSMain` for six vertices:

- `Q=(0,0)->(1,0)` is the segment.
- `Q.y=-1` / `Q.y=+1` are opposite sides.
- `Q.x=0` / `Q.x=1` are segment ends.
- `d==1` is the line edge under this convention; `aa` scales the smoothing.
- Synthesized corners:
  - `v0`: `Q=(0,-1)`, `QuadUV=(0,0)`
  - `v1`: `Q=(0,+1)`, `QuadUV=(1,0)`
  - `v2`: `Q=(1,+1)`, `QuadUV=(1,1)`
  - `v3`: `Q=(1,-1)`, `QuadUV=(0,1)`
- `v0,v1,v2,v0,v2,v3`; recommend `CullMode=NONE`.
- `fwidth(d)` is used only to size analytic smoothing; **point-to-segment distance itself is analytic**, not a neighborhood sampling blur.

Matching world-space construction for an inner half-width `halfWidth`, with `P` a unit perpendicular in the desired rendering plane:

```hlsl
v0 = A - P * halfWidth;
v1 = A + P * halfWidth;
v2 = B + P * halfWidth;
v3 = B - P * halfWidth;
```

Choose `P` from the segment direction and view/projection (screen-space expansion is recommended for constant pixel width); choose `halfWidth` in the same space used to construct `P` scaling. If an extra margin outside `d==1` is required for a fully symmetric fringe, renderer-side quad expansion must account for it; a `POSITION`+`COLOR0` line-list stream cannot convey `LineQ`, `A`, `B`, `P`, or per-segment width. A truly arbitrary per-segment packed AA quad needs an extended vertex layout or a geometry-shader / compute expansion stage; `OVERLAY_V2_MODE_LINE_AA_QUAD` is the LineVertex-compatible six-vertex contract above. Ordinary `MODE_SOLID` line lists still render, just without this analytic quad AA; use MSAA / hardware line smoothing if available.

## Mode-specific geometry recipes

### Selection outline

- `RenderMode=OVERLAY_V2_MODE_SELECTION_OUTLINE`.
- Feed closed bounds outlines / object contours as `LINELIST`, or expanded `MODE_LINE_AA_QUAD` packets if using shader AA. `MODE` is per draw, so draw AA selection separately.
- `DepthTest=1` or pipeline `DepthEnable=1`; `DepthWriteMask=ZERO`; `DepthFunc=LESS_EQUAL`; slight `DepthBias` only to prevent surface z-fighting.
- `PulseParams.x=speed`, `PulseParams.y=amount`, `PulseParams.z=phase`, `Flags |= OVERLAY_V2_FLAG_PULSE`; selection mode itself enables pulse, amount must be nonzero.
- Per-vertex `COLOR0` supplies base outline RGBA; `FLAG_SELECTED` can brighten an already selected object.
- Current AG3D `PushBoxLines(..., {1.0f,0.62f,0.20f,1.0f})` can feed `POSITION` + `COLOR0`; it emits 12 edges / 24 vertices. No `PushBoxLines` change is required if `COLOR0` is packed.

### Hover highlight

- `RenderMode=OVERLAY_V2_MODE_HOVER` or `Flags |= OVERLAY_V2_FLAG_HOVER`.
- Emit hovered object outline / surface boundary / handle outline. `PulseParams.w=hoverBlend`; `HoverColor`.
- `FLAG_HOVER` composes with selection, gizmo, brush, city, road, grid, line AA, and label modes.
- Do not set `HoverColor.a=0` unless intentionally suppressing alpha; hover alpha multiplies current alpha toward `HoverColor.a`.

### Gizmos: translate / rotate / scale

All gizmo modes preserve per-vertex axis colors. Suggested axes: X red, Y green (Y-up), Z blue; hover uses `HoverColor`; `FLAG_SELECTED`, `FLAG_HOVER`, `FLAG_PULSE`, `DepthTest`, `MODE_LINE_AA_QUAD` compose per draw.

- **Translate `OVERLAY_V2_MODE_GIZMO_TRANSLATE`:**
  - Per axis `A=origin`, `B=origin + axis * arrowLength`.
  - Shaft `[A,B]`.
  - Arrowhead: triangle-list triangle or line spikes at `B`; tip at `B`, base corners `B - axis*headLength + perp*headRadius`, `B - axis*headLength - perp*headRadius`; emit clockwise triangles for filled arrowheads. Pick `perp` perpendicular to axis and view direction for screen-facing heads.
  - Per-vertex `COLOR0` axis color.
- **Rotate `OVERLAY_V2_MODE_GIZMO_ROTATE`:**
  - Per axis emit arc / full ring line segments in the plane perpendicular to `axis`, `center=origin`, `radius`.
  - Optional radial ticks and active-angle wedge outline. `PushCircleLines` can produce an XZ circle but rotate gizmos need per-axis plane orientation supplied by caller; shader does not generate arcs.
- **Scale `OVERLAY_V2_MODE_GIZMO_SCALE`:**
  - Shaft `[A,B]`.
  - Terminal cube: 12 edge `LINELIST` packets or six-vertex quads per face; terminal square: one camera-facing six-vertex quad. Uniform-scale center handle: one small cube / quad at `origin`.
  - Per-axis + center handles remain separate `LineVertex` packets.
- **Draggable state:** `FLAG_HOVER` on hovered axis / handle; `FLAG_SELECTED` on active axis / handle; per-vertex `COLOR0.a` can dim inactive axes. Picking is outside this shader.

### Brush circle: terrain / water / foliage

- `RenderMode=OVERLAY_V2_MODE_BRUSH_CIRCLE`.
- Emit one `PushCircleLines`-style closed horizontal XZ circle, or surface-projected closed polyline. `PushCircleLines` emits `2 * segments` `LineVertex`s; currently `segments=48`; brush circle radius and center are editor inputs, not shader fields.
- **Terrain:** center `(x, SampleTerrainHeight(x,z)+offset, z)`, `radius=terrain.paintRadius` or sculpt `brushRadius`; per-vertex color e.g. `(0.95,0.75,0.25,1)` for paint or `(1,0.72,0.25,1)` for sculpt. Sample terrain per segment if following terrain; a flat `center.y + offset` circle is not terrain-conforming.
- **Water:** center `(x, water.level + offset, z)`, `radius=water.paintRadius`; per-vertex color `(0.35,0.95,0.55,1)` or `(0.35,0.85,1,1)`. Water paint in current AG3D uses `(0.35,0.95,0.55,1)`.
- **Foliage:** center `(x, SampleTerrainHeight(x,z)+offset, z)`, `radius=foliageBrushRadius`; per-vertex color `(0.42,0.95,0.36,1)`, or `(1,0.35,0.28,1)` for erase. `FLAG_HOVER`, `FLAG_SELECTED`, `FLAG_PULSE` are optional.
- `DepthTest` should match whether brush occlusion is desired; slight `+0.12`, `+0.15`, `+0.08`, `+0.28` offsets are editor-side.
- `MODE_BRUSH_CIRCLE` + `LINELIST` does not automatically use `MODE_LINE_AA_QUAD`; choose expanded AA quads if shader AA is required.

### City boundary polyline + draggable node handles

- `RenderMode=OVERLAY_V2_MODE_CITY_BOUNDARY`.
- `cityBoundary` points `(x,z)`, `y=SampleTerrainHeight(x,z)+offset`. Open boundary emits `N-1` edges; closed boundary emits `N`, including `(N-1 -> 0)`. `edgeCount = N - (cityBoundaryClosed ? 0 : 1)`. Guard `N==0`; current code reads `visibleNodes.back()` only after filling it for nonempty boundaries.
- `cityBoundaryClosed` chooses closing edge; per-vertex `COLOR0` uses open amber `(1,.72,.20,1)` / closed cyan `(0.20,.82,1,1)`.
- `RenderMode=OVERLAY_V2_MODE_CITY_NODE_HANDLE`.
- Per node emit `PushCircleLines(..., radius=0.9f, color, segments=16)`; center `(x,SampleTerrainHeight(x,z)+0.34,z)`. Optional stem `[center, center+Y*1.8]`. Or emit one camera-facing / terrain-facing six-vertex quad per node.
- `FLAG_HOVER` + `HoverColor`; `FLAG_SELECTED` or per-vertex `COLOR0=(1,.88,.18,1)` for `cityBoundaryDraggedNode`; per-vertex `COLOR0.a=0` hidden, `1` normal. `FLAG_NODE_DISC` applies analytic disc + ring only to matching six-vertex quads; it is not needed for line-list circles.
- Node selection / insertion / removal / dragging / hit testing are editor responsibilities. Shader does not read `cityBoundaryDraggedNode`.
- Preserve current `kMaxCityBoundaryNodes` capacity and `nodeStride` sampling if integrating into the existing capped upload path. Ensure `visibleNodes.back()` is not called on an empty vector. Add `cityBoundaryDraggedNode` only if not already in `visibleNodes`, as current code does.

### Road draft polyline

- `RenderMode=OVERLAY_V2_MODE_ROAD_DRAFT`.
- `roadDraft` points `(x,z)`, `y=SampleTerrainHeight(x,z)+offset`. Emit `N-1` segments for `i=1..N-1`, `a=roadDraft[i-1]`, `b=roadDraft[i]`; both endpoints use terrain height + `0.38f`. Add per-point `PushCircleLines` handles `(0.7f, draftColor, segments=16)`.
- Optional draft closing edge, current-road preview, road-width preview, road type styling, snapped segment preview, and last-point-to-cursor segment are editor additions; this shader does not infer them.
- Per-vertex `COLOR0`, suggested `(1,.48,.12,1)`; `FLAG_HOVER` / `FLAG_SELECTED` for hovered / dragged node; `DepthTest` optional.
- `CommitRoadDraft`, road width/type, intersections, terrain grading, road mesh rebuild are outside shader scope.

### Grid lines: minor + major fade by distance

- `RenderMode=OVERLAY_V2_MODE_GRID_MINOR` / `OVERLAY_V2_MODE_GRID_MAJOR`.
- Emit `LINELIST` grid packets; per-vertex `COLOR0`. Current AG3D `CreateGrid` uses `step=2`, `extent=60`, minor `(0.24,.24,.28,.55)`, major `(0.34,.34,.40,.75)`, `isMajor = fmod(coord,10)==0`, `Y=0.02`, plus X / Z axes at `Y=0.03`. Preserve separate X/Z axis lines in `MODE_SOLID`.
- Split emitted lines into minor and major draw calls; set `FLAG_GRID_FADE`; fill `GridFade`. `RenderMode` cannot vary within one `UploadLines` call.
- Fade uses world-vertex `WorldPos`, which interpolates along each line; grid lines spanning the world fade per pixel, not per line. CPU should still cull cells outside `end`.
- If matching existing `psoLineDisplay`, account for output color space; `OVERLAY_V2` itself does not apply `pow(color,2.2)` or ACES.

### Distance labels: alpha-tested quads

- `RenderMode=OVERLAY_V2_MODE_DISTANCE_LABEL`.
- Six-vertex triangle-list quad per label. Emit camera-facing or terrain-facing quad. `POSITION` + `COLOR0`; no `TEXCOORD` required. `COLOR0.rgb` tints; `COLOR0.a` participates in `clip`.
- `ExtraParams.y=alphaTest`, commonly `0.5`. `MODE_DISTANCE_LABEL` applies `clip(color.a - alphaTest)` even without `FLAG_ALPHA_TEST`. `FLAG_ALPHA_TEST` applies it to other modes.
- `VSMain` synthesizes `QuadUV` `(0,0),(1,0),(1,1),(0,1)` per six-vertex quad. Corner order must match `[v0,v1,v2,v0,v2,v3]`.
- `FLAG_LABEL_ATLAS` optional:
  - `LabelAtlas` `t1`, `LabelSampler` `s0`, clamp + linear;
  - `LabelUVScale.xy=atlasRectOffset`, `LabelUVScale.zw=atlasRectScale`;
  - `atlasUV = LabelUVScale.xy + QuadUV * LabelUVScale.zw`;
  - sample RGBA; `color.rgb *= texel.rgb`; `color.a *= texel.a`; then `clip(color.a - ExtraParams.y)`.
  - per-label atlas rectangle selection currently uses one CB rectangle per draw, not per-vertex UV. Multiple atlas glyphs / labels in one draw need an extended vertex layout or per-label draws.
- **Distance text generation is intentionally not implemented.** A future atlas path can keep `POSITION` + `COLOR0`, supply atlas rectangle per draw, or extend `LineVertex` with `TEXCOORD`; it need not alter `VSMain` `POSITION` / `COLOR0` handling.
- Pure alpha testing removes pixels below threshold; it does not preserve smooth transparent edges unless atlas alpha is authored and blended appropriately. No font rasterization, SDF, outline, shadow, or distance-number formatting is in shader.

## Optional resources + sampler

```cpp
// t0 SceneDepth (optional, read-only; used only when DepthTest / FLAG_DEPTH_TEST)
// t1 LabelAtlas  (optional; used only when MODE_DISTANCE_LABEL + FLAG_LABEL_ATLAS)
// s0 LabelSampler(optional clamp + linear; atlas only; depth uses Load)
```

Scene depth uses **`t0`**, **not** `LabelAtlas`. Label atlas uses **`t1`**. If `DepthTest=0`, `SceneDepth` need not be bound. If `FLAG_LABEL_ATLAS=0`, `LabelAtlas` / `LabelSampler` need not be bound. Root-signature registers must match these shipped `register` assignments unless editing this **new** shader. Bind transparent black / white dummy resources if a shared root signature always requires descriptors.

## Color output + blend match

`PSMain` returns `saturate(color)` after adjustments; alpha is `saturate`. There is no internal tonemap, `pow(2.2)`, FXAA, cloud ordering, or transparent-scene sorting.

Recommended overlay pipeline:

```cpp
blend.BlendEnable = TRUE;
blend.SrcBlend = D3D12_BLEND_SRC_ALPHA;
blend.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
blend.BlendOp = D3D12_BLEND_OP_ADD;
blend.SrcBlendAlpha = D3D12_BLEND_ONE;
blend.DestBlendAlpha = D3D12_BLEND_ZERO;
blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
```

- **Display-referred backbuffer** (matches inspected AG3D `psoLineDisplay`): output display-referred `[0,1]`, render target e.g. `gpu.rtvFormat`, no scene tonemap in shader.
- **Linear HDR scene target**: choose project-correct conversion. Existing AG3D `Overlay.hlsl` uses `pow(saturate(col.rgb),2.2)` unless `OVERLAY_DISPLAY_SPACE`, then `saturate`. `OVERLAY_V2` always emits clamped display-style color unless renderer adds conversion. Flag `FLAG_*` does not select color space.
- Transparent ordering is renderer responsibility. For ordinary `LINELIST`, draw grid / guides first, then opaque-ish selection / gizmo / brush, then labels; or batch separate alpha groups in project convention. Do not write depth for editor overlays unless intentionally occluding.

## Replace `UploadLines`: integration checklist

### Build + shader loading

- [ ] Keep shader at `src\Shaders\v22ui\OverlayV2.hlsl`; `ShaderDirectory() + file` means use `CreateShaderFromFile("v22ui/OverlayV2.hlsl", ...)`.
- [ ] `CreateShaderFromFile("v22ui/OverlayV2.hlsl", "VSMain", "vs_5_0", overlayV2VS, nullptr, nullptr);`
- [ ] `CreateShaderFromFile("v22ui/OverlayV2.hlsl", "PSMain", "ps_5_0", overlayV2PS, nullptr, nullptr);`
- [ ] `OverlayV2VS` / `OverlayV2PS` `ComPtr<ID3DBlob>`; on self-contained builds copy `v22ui/OverlayV2.hlsl` preserving `v22ui/`, or set `AG3D_SHADER_DIR`; executable `Shaders/` is checked. Source-tree fallback already points at `F:/AG3D/AG3dC++/src/Shaders/`.
- [ ] No CMake change: runtime shader loading. If an install/package step snapshots only `src\Shaders\*.hlsl`, extend packaging separately **only in a later authorized change**; do not edit CMake in this task.
- [ ] No `src\Editor`, `src\PCG`, `tools`, existing `src\Shaders`, `v22`, `v22fx`, `v22rh`, `ENGINE_DOCS.md`, or existing shader file changes.

### Root signature + CBV + resources

- [ ] Reuse an unused `D3D12_ROOT_PARAMETER_TYPE_CBV` at shader register **`b0`**, or create a dedicated root signature. Do **not** accidentally leave AG3D `FrameCB` at `b0`; `OverlayV2CB` layout differs. Save / restore `b0` after this draw if subsequent passes expect `FrameCB`.
- [ ] `D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT`.
- [ ] `SetGraphicsRootConstantBufferView(b0RootParam, overlayV2CBAddress);`.
- [ ] `overlayV2CB` `CreateUploadResource(... sizeof(OverlayV2CB) rounded ...)`, persistent per frame (`kFrameCount=2` recommended), map / copy, `CBV.BufferLocation`, `CBV.SizeInBytes`, `SetGraphicsRootConstantBufferView`.
- [ ] Fill `ViewProj`, `CameraPos`, `Viewport`, `Time`, `RenderMode`, `Flags`, `DepthTest`, `PulseParams`, `HoverColor`, `GridFade`, `ExtraParams`, `LabelUVScale`. Zero padding. Set `RenderMode=OVERLAY_V2_MODE_SOLID`, `Flags=0`, `DepthTest=0`, `ExtraParams.y=0.5`, `PulseParams=(2,0.25,0,0.35)`, `HoverColor=(1,1,1,1.1)` as neutral starting values.
- [ ] `Viewport=(width,height,1/width,1/height)` of the current render target.
- [ ] `ExtraParams=(lineWidthPx,alphaTest,depthBias,0)`; `lineWidthPx` is caller-side; `depthBias` only affects shader-side `DepthTest`.
- [ ] **Shader-side depth:** add `SceneDepth` SRV at `t0`, `D3D12_DESCRIPTOR_RANGE_TYPE_SRV`, bind read-only previous scene depth, set `SceneDepth` root descriptor table `register(t0)`, `FLAG_DEPTH_TEST`, or `DepthTest=1`. Do not read/write same depth subresource in one pass. `FLAG_DEPTH_REVERSED` only if projection uses reverse-Z. `D3D12_RESOURCE_STATE_DEPTH_READ` / `D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE`. Restore `D3D12_RESOURCE_STATE_DEPTH_WRITE` afterwards if required, as current `Render3D` does.
- [ ] **Fixed-function depth:** leave shader `DepthTest=0`, choose `D3D12_DEPTH_STENCIL_DESC.DepthEnable`, `DepthWriteMask=ZERO`, `DepthFunc`, and attach read-only / writable matching `DSVFormat=DXGI_FORMAT_D32_FLOAT`; `SceneDepth` need not be bound. `DepthTest` CB alone does not change PSO state.
- [ ] **Label atlas:** add SRV `t1`, clamp + linear sampler `s0`, `FLAG_LABEL_ATLAS`, `LabelUVScale`, `MODE_DISTANCE_LABEL`, `ExtraParams.y`; atlas in `D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE`. Bind dummy if shared root always requires `t1/s0`.
- [ ] `SceneDepth`, `LabelAtlas`, `LabelSampler` are optional; compilation does not require runtime bindings.

### Pipeline states

- [ ] **Line PSO:** shaders `VSMain` + `PSMain`; `overlayV2Layout`, `_countof`; `D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE`; render target + `RTVFormats[0]`, `SampleDesc.Count` matching; `SampleMask=UINT_MAX`; `DSVFormat=DXGI_FORMAT_D32_FLOAT` or `UNKNOWN` matching whether DSV is attached; `FillMode=SOLID`; `CullMode=NONE`; `FrontCounterClockwise=FALSE`; `DepthClipEnable=TRUE`; alpha blend above; `DepthWriteMask=ZERO`.
- [ ] **Quad PSO:** clone line PSO; `D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE`; same shaders / layout / render target; `CullMode=NONE`.
- [ ] **RenderTarget vs display:** use `psoLineDisplay` equivalent on backbuffer `gpu.rtvFormat`, `DSVFormat=UNKNOWN`, `DepthEnable=FALSE`, no DSV, `DepthWriteMask=ZERO`, `DepthFunc=ALWAYS`, `renderTargetState=RENDER_TARGET`, backbuffer barriers restored; **or** scene-HDR `kSceneHdrFormat`, scene depth, scene blend + color conversion. Do not accidentally create `RTVFormats[0]=kSceneHdrFormat` while rendering backbuffer `gpu.rtvFormat`.
- [ ] **`applyObject`:** call `applyObject({0,0,0},{0,0,0},{1,1,1},{1,1,1,1},{0,0,0,0},{0,0,0,0});` only if shared renderer expects `b1`; `OverlayV2` itself does not read `b1`. Existing `FrameCB`, `ObjectCB`, samplers at other registers do not need modification but `b0` must contain `OverlayV2CB` for this PSO.
- [ ] `cmd->IASetVertexBuffers(0,1,&lineView);`, `cmd->IASetPrimitiveTopology(...);`, `cmd->DrawInstanced(vertexCount,1,0,0);`.

### Replace / adapt `UploadLines`

Current path:

```cpp
void UploadLines(ID3D12GraphicsCommandList*, const std::vector<LineVertex>&);
// memcpy -> lineMapped; lineView.SizeInBytes=...;
// IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
// IASetVertexBuffers(0,1,&lineView);
// DrawInstanced(lines.size(),1,0,0);
```

- [ ] Keep `UploadLines` untouched for `psoLine` / `psoLineDisplay`; add `UploadLinesV2` rather than changing its meaning.
- [ ] `UploadLinesV2(cmd, lines, mode, flags, depthTest, topology, pso)` or per-draw `OverlayV2Draw`; verify `!lines.empty()`, `lineMapped`, `lines.size() <= lineCapacity`, byte capacity `sizeof(LineVertex)*lines.size()`, and `UINT` narrowing.
- [ ] `memcpy(lineMapped, lines.data(), sizeof(LineVertex)*lines.size());`; `lineView.SizeInBytes=UINT(sizeof(LineVertex)*lines.size());`; `lineView.StrideInBytes=sizeof(LineVertex);`.
- [ ] Upload `OverlayV2CB`; `SetPipelineState(pso);`; `SetGraphicsRootConstantBufferView(...);`; bind optional `t0/t1/s0`; `IASetPrimitiveTopology`; `IASetVertexBuffers`; `DrawInstanced`.
- [ ] `LINELIST` requires even `vertexCount`; every two `LineVertex`s form one segment. `TRIANGLELIST` quads require `vertexCount % 6 == 0`. `MODE_LINE_AA_QUAD` requires matching expanded quads + per-vertex `COLOR0` repeated as needed. `MODE_CITY_NODE_HANDLE` + `FLAG_NODE_DISC`, `MODE_DISTANCE_LABEL`, and `MODE_LINE_AA_QUAD` require matching six-vertex quads as noted.
- [ ] **Replace one combined `UploadLines(cmd, overlayLines)` call only after grouping.** Current `overlayLines` contains mixed audio, selection, sculpt, foliage, terrain, water, city, road, grid packets. `RenderMode` / `Flags` are per draw, not per `LineVertex`, so either:
  - split `overlayLines` into per-mode vectors; or
  - add `UploadLinesV2(..., mode, flags, ...)` calls per feature; or
  - render all as `MODE_SOLID` if no v2 feature is desired.
- [ ] Map existing calls without changing their contents:
  - `PushBoxLines` selection `RenderMode=OVERLAY_V2_MODE_SELECTION_OUTLINE`; `Flags |= FLAG_PULSE`, `DepthTest`, `FLAG_HOVER`, `FLAG_SELECTED` per draw.
  - sculpt `PushCircleLines` + sculpt lines `RenderMode=OVERLAY_V2_MODE_BRUSH_CIRCLE`; terrain `COLOR0=(1,.72,.25,1)`; suggested stem lines can remain `MODE_SOLID`.
  - foliage `PushCircleLines` `RenderMode=OVERLAY_V2_MODE_BRUSH_CIRCLE`; add `(0.42,.95,.36,1)` / erase `(1,.35,.28,1)`.
  - terrain paint `PushCircleLines` `RenderMode=OVERLAY_V2_MODE_BRUSH_CIRCLE`; `COLOR0=(.95,.75,.25,1)`.
  - water paint `PushCircleLines` `RenderMode=OVERLAY_V2_MODE_BRUSH_CIRCLE`; `COLOR0=(.35,.95,.55,1)`; center uses `water.level+0.08`, radius `water.paintRadius`.
  - `cityBoundary` open / closed loop `RenderMode=OVERLAY_V2_MODE_CITY_BOUNDARY`; `Y=SampleTerrainHeight(...)+0.28f`.
  - `cityBoundary` node `PushCircleLines(...,0.9f,nodeColor,16)` + stem `RenderMode=OVERLAY_V2_MODE_CITY_NODE_HANDLE`; `FLAG_SELECTED` / `FLAG_HOVER` per node draw; dragged node color `(1,.88,.18,1)`.
  - `roadDraft` polyline + `PushCircleLines(...,0.7f,draftColor,16)` `RenderMode=OVERLAY_V2_MODE_ROAD_DRAFT`.
  - `CreateGrid` minor / major split `RenderMode=OVERLAY_V2_MODE_GRID_MINOR` / `GRID_MAJOR`; `FLAG_GRID_FADE`; axes `MODE_SOLID`.
  - audio `PushCircleLines` + stem can remain `MODE_SOLID`, or use `MODE_BRUSH_CIRCLE` only if semantics should share hover/pulse.
  - water boundary `MODE_SOLID` or `MODE_CITY_BOUNDARY`, per-vertex `COLOR0=(.35,.85,1,.9)`.
- [ ] Add `MODE_DISTANCE_LABEL`, `MODE_GIZMO_TRANSLATE`, `MODE_GIZMO_ROTATE`, `MODE_GIZMO_SCALE`, `MODE_HOVER` draws when corresponding editor packets are implemented. They are not synthesized by `UploadLines`.
- [ ] Keep `overlayLines`, `overlayVisibleNodes`, `lineBuffer`, `lineView`, `lineMapped`, `lineCapacity`, `CreateLineBuffer`, `LineVertex`, `PushBoxLines`, `PushCircleLines`, `kMaxCityBoundaryNodes`, `cityBoundary*`, `roadDraft`, `applyObject` semantics intact unless a later authorized renderer change says otherwise.

### Verification after later authorized wiring

- [ ] Existing renderer compile + smoke test (not done in this shader-only task).
- [ ] Render solid line + quad; verify `POSITION` + `COLOR0` + 28-byte stride; verify `ViewProj` transpose.
- [ ] Verify per-vertex RGBA, `Time`, pulse `speed/amount/phase`, hover tint + blend, selected state.
- [ ] Verify `DepthTest=0/1`, `SceneDepth`, `DepthBias`, forward / reverse-Z, `DepthWriteMask=ZERO`, read-only depth barriers; verify no pipeline + shader double rejection surprises.
- [ ] Verify translate / rotate / scale geometry, clockwise winding, `CullMode`, axis colors, hovered / dragged axis; verify gizmo picking separately.
- [ ] Verify terrain / water / foliage brush circles, radius, projection, `+offset`, per-brush colors; verify brush hit tracking separately.
- [ ] Verify city `N=0/1/2`, open / closed, `cityBoundaryDraggedNode`, `FLAG_SELECTED`, node `visibleNodes`, `nodeStride`, last-node handling, capacity, terrain height sampling.
- [ ] Verify road `N=0/1/2`, `RoadDraft`, `CommitRoadDraft`, road type / width only in renderer; verify current last segment + optional preview.
- [ ] Verify `CreateGrid` minor / major split, `GridFade` start < end, `FLAG_GRID_FADE`, `FLT_MAX`, axes, CPU culling; compare distance scale in world units.
- [ ] Verify label six-vertex order, `QuadUV`, `ExtraParams.y`, `FLAG_ALPHA_TEST`, `MODE_DISTANCE_LABEL`, `DepthTest`, optional atlas rect + alpha, color space; no font atlas implementation in this shader.
- [ ] Verify `MODE_LINE_AA_QUAD` expanded quads, `Q`, `A`,`B`,`P`,`halfWidth`, `fwidth`, endpoint caps, perpendicular choice, DSR render resolution, `CullMode`; verify ordinary `LINELIST` fallback.
- [ ] GPU-profile 30 FPS / 33.3 ms target on RDNA 3.5 / Xbox Series S; verify 60 FPS on Series X if relevant; verify FSR 4 + Dynamic Resolution Scaling interaction separately. No frame-time or GPU memory measurement was performed for this shader-only change.

## Performance notes

- **Baseline:** `VSMain` transforms one `float3`, copies `float4`, computes synthesized `QuadUV` / `LineQ`, writes `WorldPos`. `PSMain` copies per-vertex RGBA and runs only checks for enabled `RenderMode` / `Flags`. No texture sampling, procedural noise, loop, raymarch, cloud pass, or transparency sorting in baseline `MODE_SOLID`.
- **Batch:** draw calls are likely dominant. Group packets by `RenderMode`, `Flags`, `DepthTest`, `RenderTarget`, `PrimitiveTopology`, `PipelineState`, and optional texture / sampler. Avoid switching `RenderMode` per line; emit separate contiguous vectors. Current single combined `overlayLines` upload must be split if v2 modes are used.
- **CBV:** one `OverlayV2CB` per rendered draw or per frame slice; per-mode scalar changes can share CBV slots across frames but not overwrite memory still read by in-flight GPU work. `kFrameCount=2`. Prefer per-draw dynamic offsets / ring allocator over `memcpy` contention in a production port.
- **Line lists:** cheapest ordinary output; 2 vertices / segment. No per-pixel `DistanceToSegment` cost. Hardware MSAA can antialias line rasterization if supported; no shader AA cost. Thin always-on-top UI may render after FXAA.
- **LineAA quads:** 6 vertices / segment, expanded quad, 4x-ish vertex memory vs simple line list and additional rasterized fill. PS pays analytic `DistanceToSegment` + `fwidth` + `smoothstep`; use only where shader AA / controlled width / label-style lines matter. Correct screen-space `P`, margin, and render-resolution scaling matter. FSR 4 / Dynamic Resolution Scaling means AA is generated at render resolution before upscaling; `fwidth` scales in render pixels, not output pixels. `Viewport` / `SceneDepth` match render resolution; output scaling occurs later.
- **Selection / hover:** pulse costs one `sin`, several arithmetic ops; hover costs `lerp`; selected costs multiplies. Pulse only `MODE_SELECTION_OUTLINE` / `FLAG_PULSE` draws. `Time` must advance only if pulsing. No per-vertex CPU animation needed if pulse uses shader `Time`, but CPU still supplies outline geometry.
- **Gizmos:** arrow / arc / cube packet generation happens on CPU / editor; shader pays only shared overlay cost. Batch X/Y/Z axis packets by hovered / selected state. Rotate arcs need enough segments to avoid chordal error; camera-facing arrowheads require correct `P`. No shader-specific transcendentals beyond shared pulse.
- **Brush circles:** CPU `PushCircleLines` samples trigonometry per segment per frame; reuse angle tables, rebuild only when center / radius / projection changes. `segments=48` ordinary circle, `16` node handles in current AG3D. Terrain-projected circles require terrain samples; cache or adaptive segmentation. No terrain brushing itself in shader.
- **City / road:** O(`N`) CPU packet emission. Boundary currently samples terrain per emitted endpoint and per node; repeated shared endpoints can sample twice. `nodeStride` caps handle count to `kMaxCityBoundaryNodes`, but line packets for every boundary edge still cost O(`N`); add CPU simplification / culling if needed. Guard empty `cityBoundary`; capacity checks. `RoadDraft` O(`N`) plus handles. No road rebuild triggered by shader.
- **Grid:** shader saves nothing if CPU emits invisible lines. `FLAG_GRID_FADE` saves contrast, not vertices. CPU-side cull cells by `GridFade.*.end`, camera XZ, `extent`, camera height; major / minor can have different `GridFade`. Splitting one grid into two draw calls has fixed CBV + draw-call cost; use it only when independent fade / hover / color policy is needed.
- **Distance labels:** six vertices / label; no font cost in shader. Alpha test can reject pixels but not vertex / raster work. Batch per atlas rectangle / atlas page / style; per-label atlas rectangle needs extension or per-draw CBV. Optional atlas sampling adds one sample for surviving rasterized pixels; `clip` placement after sample cannot avoid sample cost. Text rasterization / atlas upload / measurement / formatting are editor work.
- **Depth:** shader-side `SceneDepth.Load` adds one depth read per surviving fragment; fixed-function `DepthEnable` usually costs no shader instruction but requires pipeline + readable/writable depth choice. Disable `DepthTest` for always-on-top UI; slight offset / `DepthBias` is cheaper than shader rejection when fixed-function depth can do the test. `DepthWriteMask=ZERO`. `FLAG_DEPTH_REVERSED` must match project.
- **Output:** `saturate`, blend, render target, FXAA / FSR ordering are pipeline costs, not shader-internal postprocessing. Transparent overlays should not write depth. Keep clouds / transparent scene ordering untouched.
- **Budget:** target 33.3 ms (30 FPS) on RDNA 3.5 (3 TFLOPS) / Xbox Series S (4 TFLOPS); 60 FPS on Series X when selected; no frame-time measurement, renderer integration, GPU capture, or FSR 4 + Dynamic Resolution Scaling test in this task. Keep overlay fill-rate low; shader itself has no heavy per-pixel work outside opt-in features.

## Shader verification (DXC, no `-WX`)

Requested profiles are **`vs_5_0` / `ps_5_0`**. Source has no SM5.1+ feature. DXC build **1.9.0.5512** prints `warning: Promoting older shader model profile to 6.0 version.` for these legacy profiles; this is a compiler-informational warning, not an error. No `-WX` is used. **Zero errors.** Warnings do not change the requested shader model source contract.

Output directory: `F:\WinTemp\dxc_v22ui\`.

```powershell
dxc -nologo -E VSMain -T vs_5_0 `
    -Fo F:\WinTemp\dxc_v22ui\OverlayV2_VSMain.vso `
    F:\AG3D\AG3dC++\src\Shaders\v22ui\OverlayV2.hlsl

dxc -nologo -E PSMain -T ps_5_0 `
    -Fo F:\WinTemp\dxc_v22ui\OverlayV2_PSMain.pso `
    F:\AG3D\AG3dC++\src\Shaders\v22ui\OverlayV2.hlsl
```

Two verification iterations were run on the final shader state; both iterations compiled `VSMain` + `PSMain`, both exit codes `0`, no `X####` errors. First iteration recorded and fixed only source warnings; final iteration has only DXC profile-promotion warnings. This verification checks **compilation**, not pixels, renderer integration, GPU performance, actual `D3DCompile` runtime compilation, D3D12 PSO creation, alpha-test output, or FSR 4.
