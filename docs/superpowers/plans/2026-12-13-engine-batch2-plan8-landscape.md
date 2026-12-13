# Plan 8 (B-spline height-surface landscape) Implementation Plan

> **For agentic workers:** Execute task-by-task. Steps use checkbox (`- [ ]`) syntax. You never dispatch subagents or other workers.

**Goal:** A `ULandscapeComponent` that holds a grid of height control points. It rebuilds an actor-owned terrain mesh from a tensor-product cubic B-spline surface, and the editor lets you drag control points in the viewport.

**Architecture:**
- **Basis function.** A small B-spline basis function comes from spec 09. Only the basis function and its derivatives are built here; the `TBSpline` class itself is not built in this plan.
- **Mesh.** The component samples the surface on the CPU and fills its own `UMesh`. That mesh does not go through the `UMesh::Resolve` shared cache. `FinalizeGeometry` then sends it down the existing upload, BVH and draw paths, including the plan 7 bake and BLAS keys.
- **Editor.** The editor draws the control points for the selected landscape and edits them by vertical drag. It reuses the T3 picking and gizmo-priority rules.

**Tech Stack:** C++17 Win32 VS2022, the existing `UMeshComponent`, `FArchive`, `FEditorPanels`, and the ImGui/ImGuizmo viewport.

**Spec:** `docs/superpowers/specs/engine-refactor/13-bspline-landscape.md` (binding). The basis algorithm comes from `09-math-utility.md` "ComputeBasis — 가중치 길". The user's answers (2026-12-12) are in spec 13's last section:
- drag editing first;
- grid maximum 64×64;
- no collision.

## Global Constraints

- **Knots and grid:** use cubic open uniform knots `[0,0,0,0,1,…,K,K,K,K]` on X and Z. `NumX` and `NumZ` must be in [4, 64]. Index heights as `Heights[z*NumX + x]`.
- **Defaults:** `NumX` 8, `NumZ` 8, `Spacing` 1.0, `SamplesPerSpan` 8, `HeightScale` 1.0, all heights 0.
- **Surface formula:** `y(u,w) = HeightScale · Σ N_a(u) N_b(w) H[b][a]`. Only 16 terms are non-zero at any point.
- **Normals:** take them from the first-derivative basis: `n = normalize(−dy/dx, 1, −dy/dz)`, with world-space derivatives that account for `Spacing`. UVs span [0,1] over the whole grid.
- **Mesh ownership:** the mesh belongs to this actor. Rebuild it only when a landscape property changes, with no per-frame rebuild or hashing. `AssetId` is immutable and `GeometryRevision` changes on every rebuild.
- **Resizing the grid:** keep the overlapping heights.
- **Serialization:** add the property table to `Serialize(FArchive&)`. Missing keys use the defaults. Undo/PIE clones get their own mesh copy and must not share mutable state.
- **Out of scope:** collision, the sculpt brush, heightmap import and tiling.
- **Rendering:** the RT-off contract holds. Default renders of existing scenes stay byte-identical.
- **Project rules:** register new files in all six project and filter files. Build serially. Run the README GL gates and RunVulkanSmoke. Never commit the build artefacts or `.superpowers/`, and put no model names in commits.

## Review Focus

1. **Local control:** changing one interior height leaves every vertex outside its 4×4 span support bit-identical.
2. **Grid edges at 4 and 64:** the minimum 4×4 grid (a single Bézier-like patch) and the maximum 64×64 at `SamplesPerSpan` 8 work, with memory and time reported. Clamp inputs above 64 or below 4.
3. **Picking:** a dragged control point must not lose its pick to the terrain surface under it. Gizmo, control point and actor picking need a clear order. Undo restores the heights.
4. **Normals versus finite differences:** the analytic normals match the finite-difference normals, including when `Spacing` ≠ 1 and `HeightScale` ≠ 1.
5. **Interaction with plan 7:** the landscape mesh works with GPU picking, culling bounds, the RT BVH rebuild (with no stale BLAS after an edit) and tessellation, if a displacement material is assigned.

## Model assignment

| Task | Owner | Why |
|---|---|---|
| L1 Basis + component + mesh + serialization + inspector | Codex terra | CPU math and engine plumbing |
| L2 Viewport control-point drag + Bake to Mesh | Codex terra | Editor interaction, reusing T3 picking |

Review bundles are A = L1 and B = L2. Formal review is done by Claude opus. The recheck is done by opus plus terra.

---

### Task L1: B-spline basis, `ULandscapeComponent`, mesh rebuild, serialization, inspector

- [ ] Add `ComputeBasis(Knots, Span, U, Degree, OutBasis)` and `ComputeBasisDerivs` (values plus first derivatives) following spec 09, and a `FindSpan` helper.
  - The location is `FMath` or a small `BSplineBasis.h`, whichever fits the code.
  - At `U = K`, use the last span.
- [ ] Add `ULandscapeComponent : UMeshComponent`:
  - the properties and defaults above;
  - `Rebuild()` builds the vertex grid `(SpansX·S+1)×(SpansZ·S+1)` and two triangles per quad, then calls `FinalizeGeometry` and `MarkRenderStateDirty`;
  - `SetHeight(x,z,h)` and `Resize(nx,nz)`, with preservation and clamping;
  - register the serialized type name `LandscapeComponent` in the factory;
  - Add / Landscape in the editor's Add menu spawns an actor with this component.
- [ ] Inspector fields:
  - grid size, spacing, samples and scale;
  - a selected control point's height, edited by number.
- [ ] Tests (standalone or the Test matrix):
  - flat → all normals +Y;
  - local-control bit-identity outside the support;
  - corner vertices equal the corner control points;
  - C² across span boundaries, using the finite-difference second derivative within tolerance;
  - analytic normal vs finite difference, with Spacing and HeightScale ≠ 1;
  - resize preservation;
  - serialization round trip with missing keys;
  - undo and PIE clone independence;
  - a 64×64 build time and vertex count line.
- [ ] Capture: a Vulkan capture of a single hill. Save the PNG to the task folder with one line describing it.

### Task L2: Viewport control-point drag and Bake to Mesh

- [ ] Draw control points as screen-space markers when a landscape actor is selected. The selected point is highlighted.
- [ ] Picking order: a visible control point within its 9-pixel radius takes priority over gizmo axes; outside every marker radius, gizmo > the normal T3 GPU or CPU actor pick.
- [ ] Vertical drag:
  - mouse Y maps to a world height change, scaled by the distance from the camera to the point;
  - the mesh rebuilds live;
  - one undo entry is recorded per drag;
  - Escape cancels the drag.
- [ ] Bake to Mesh: write a `.mesh` through the existing `.mesh` save path into Content, so a static mesh can use it.
- [ ] Interaction with plan 7:
  - after an edit, the RT BLAS rebuilds through the revision, with no stale data (counter test);
  - the culling bounds update.
- [ ] Tests:
  - picking order;
  - drag height delta;
  - undo/redo;
  - cancel;
  - bake round trip (load the baked `.mesh`, compare vertices);
  - BLAS revision counter.

  Use the committed gate wiring.
- [ ] Hand check: this goes into the final editor check list for the screen-control worker, which tests the drag by hand.
