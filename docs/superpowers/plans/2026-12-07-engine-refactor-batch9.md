# 엔진 리팩토링 9묶음 (R6.5 메시 섹션 + R7 인스턴싱·draw 명령 캐시) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 메시를 머티리얼 섹션 표로 정리하고(R6.5), 래스터 패스가 섹션 단위 draw 명령을 캐시해 같은 (메시, 섹션, 텍스처) 인스턴스를 instanced draw 하나로 그리게 한다(R7).

**Architecture:**
- `UMesh`는 `FinalizeGeometry`에서 삼각형을 머티리얼 슬롯 순으로 안정 정렬(인덱스와 `triMaterial`을 함께)하고 `sections`(`firstIndex`, `indexCount`, `materialSlot`)를 만든다. 패스는 매 드로우마다 슬롯 구간을 훑던 코드를 버리고 섹션을 돈다.
- `FMeshDrawCommand`(패스별: 파이프라인 변형 키, 메시 렌더 데이터, 섹션, diffuse 텍스처, 반투명 여부)를 프록시가 `FScene`에 추가·재생성될 때 굽는다. FScene이 없는 월드(테스트·폴백)는 같은 빌더로 그 프레임에 만든다.
- 매 프레임: 보이는 명령을 배치 키 (AssetId, 섹션, 텍스처, 파이프라인 변형)로 정렬·병합하고, 인스턴스 데이터(model, normal transform, objectIdentity, materialIdentity, 스칼라 머티리얼)를 프레임 인스턴스 버퍼에 써서 `DrawIndexedInstanced` 한 번으로 그린다.
- 인스턴스 데이터는 **인스턴스 정점 속성(divisor 1)**으로 넘긴다. GL 3.3 코어 기능이라 GLSL 330 계약과 GL33/GL43 모두 같은 경로다.

**Tech Stack:** Win32 VS2022 C++17, OpenGL 3.3/4.3 compatibility, GLSL 330.

**Spec:** `docs/superpowers/specs/engine-refactor/03-scene-renderer-threads.md` R6.5, R7, "R7 배칭 단위·계약", "R7 draw 명령 캐시". 결정 기록 `00-index.md`(2026-12-04 draw 명령 캐시, 2026-12-07 9묶음 판단).

## 이번 묶음 판단 (00-index에 기록)

1. **인스턴스 데이터는 SSBO가 아니라 인스턴스 정점 속성.** 스펙은 "GL43 SSBO + instanced, GL33은 인스턴스당 드로우"였다. `glVertexAttribDivisor`·`glDrawElementsInstanced`는 GL 3.3 코어라 GLSL 330 그대로 두 경로를 하나로 만들 수 있고, 430 분기와 GL33 별도 경로가 필요 없다. Vulkan의 instance-rate 정점 입력과도 같다. 대가: GPU 컬링·간접 드로우로 갈 때 SSBO(GPUScene)로 다시 옮겨야 한다(Vulkan 단계).
2. **인스턴스 버퍼는 프레임마다 보이는 인스턴스를 그리는 순서대로 채운다.** 스펙의 "슬롯 = `PackedIndex`" 지속 버퍼는 컬링·정렬 뒤 순서와 맞지 않아 간접 인덱스가 필요하다. 1000개 × 약 150바이트 업로드는 무시할 만하다. 대가: 지속 GPUScene은 Vulkan 단계로 미룬다. `PackedIndex`는 명령 캐시의 키로 쓴다.
3. **예전 `.mesh`(버전 1)도 읽는다.** 스펙은 호환 없음을 허용했지만, 사용자 Content의 `.mesh`를 못 읽게 되면 데이터를 잃는다. 버전 1은 읽을 때 섹션을 만들고, 저장은 버전 2만 한다. BasicShapes는 다시 굽는다.
4. **반투명은 배치하지 않는다.** 뒤→앞 순서가 필요하므로 인스턴스마다 instanceCount 1. 불투명만 병합.

## Global Constraints

- **결과 동일:** Flat·Gouraud·Phong·Depth·RT, 섀도 켬/끔 모두 직전 커밋(`cae3709`) 이미지와 픽셀 차이 0. 삼각형 순서가 바뀌는 메시는 깊이 동률 픽셀에서 차이가 날 수 있으므로, 차이가 나면 위치와 원인을 report에 적고 지휘자 판단을 받는다.
- **셰이딩 단계 구분 유지**(CLAUDE.md), Blinn-Phong N·H, FCG 투영 규약 그대로. GLSL 330 유지.
- **계측 의미:** `hardwareDrawCalls`/`IndexedDrawCalls`는 BasePass의 실제 GL 드로우 호출 수(instanced 하나 = 1). 새 `instancesDrawn`(BasePass 인스턴스 합)을 추가. 같은 메시·재질 큐브 1/100/1000 → BasePass 드로우 1, `instancesDrawn` = 1/100/1000, geometry 업로드 1회. `shadowDrawCalls`도 같은 규칙(면당 배치 수). `culledInstances` 의미 유지.
- **업로드 계약:** geometry 업로드 1회 유지. 인스턴스 버퍼 업로드는 별도 계측(`instanceBufferUploads`, 프레임당 패스당 최대 1회)으로 보이고 geometry 업로드 수에 넣지 않는다.
- **명령 캐시:** 정지 장면에서 명령 재생성 0, 트랜스폼만 바뀐 액터는 재생성 0, 재질 교체·메시 교체·GeometryRevision 변경 프록시만 재생성. 계측 `drawCommandRebuilds`.
- **레이 백엔드·CPU 피킹:** 삼각형 순서가 바뀌어도 `triMaterial`을 함께 정렬하고 GeometryRevision을 올리므로 BLAS·피킹은 그대로 맞아야 한다. 레이 백엔드 내부는 바꾸지 않는다.
- **RT off 계약, 6묶음 RHI·7묶음 RDG 계약 유지.** 패스는 `FRHICommandList`로만 그린다.
- **CLAUDE.md "인스턴스마다 indexed draw 1회" 문구와 해당 테스트는 Task 3에서 함께 고친다**(스펙 R7 배칭 계약).
- **새 파일**은 여섯 프로젝트·필터 파일 모두에. 직렬 MSBuild + `_CL_=/FS`, 잠금 `build:myfirstgameengineproject`, `screen`, `file:myfirstgameengineproject-vcxproj`. 작업자는 커밋하지 않는다.

## Review Focus

1. **섹션 정렬과 다른 소비자:** 정렬 뒤 레이 백엔드의 삼각형 슬롯, CPU 피킹의 `getNormalAt`/`getUVAt`, 저장·다시 읽기가 같은 결과(머티리얼이 엉뚱한 면에 붙지 않음).
2. **혼합 인스턴스:** 같은 메시에 재질 오버라이드가 다른 액터, 음수 스케일 액터, 양면 재질이 섞이면 배치가 갈리고 각각 맞는 컬링·재질로 그려진다.
3. **반투명 순서:** 반투명 인스턴스는 뒤→앞 순서가 유지된다.
4. **액터 추가·삭제·이동이 섞인 프레임:** swap-remove 뒤에도 남은 프록시가 제 행렬·제 재질로 그려지고, 명령 재생성은 바뀐 프록시만.
5. **G-buffer identity:** 인스턴스 속성으로 넘긴 `objectIdentity`/`materialIdentity`가 정수 그대로 G-buffer에 써진다(정수 속성은 `glVertexAttribIPointer`, 셰이더 `flat` 전달).
6. **캐시된 명령의 수명:** 컨텍스트 세대 변경, 디바이스 재생성, 메시 지연 해제, 텍스처 지연 해석 뒤에도 끊긴 GPU 객체를 쓰지 않는다(명령은 GPU 포인터가 아니라 식별자를 들고, GPU 객체는 그릴 때 해석). 기즈모로 스케일을 -1로 바꾸면(트랜스폼만 변경) 다음 프레임 컬링이 바로 뒤집힌다.

## 인스턴스 속성 배치 (Task 2·3 공통, 고정)

GL 3.3이 보장하는 정점 속성은 16개다. 메시 3개 + 인스턴스 12개 = 15개로 맞춘다.

| 위치 | 형 | 내용 |
|---|---|---|
| 0~2 | vec3, vec3, vec2 | position, normal, uv (기존) |
| 3~6 | mat4 열 4개 | model |
| 7~9 | vec3 × 3 | normal transform (기존 셰이더가 쓰는 행렬과 수치가 같아야 함. 지금 uniform이 mat4면 그 왼쪽 위 3x3 열, 셰이더 안 계산 방식은 바꾸지 않는다) |
| 10 | uvec2 (정수) | objectIdentity, materialIdentity |
| 11 | vec4 | albedo.rgb, shininess |
| 12 | vec4 | ambient.rgb, mirrorFactor |
| 13 | vec4 | specular.rgb, uvTiling.x |
| 14 | vec4 | emissive.rgb, uvTiling.y |

- Task 2는 시작할 때 이 장치의 `GL_MAX_VERTEX_ATTRIBS`를 조회해 report에 적는다(16 미만이면 멈추고 보고).
- 기본 셰이더는 VS+GS+FS다. GS·FS가 읽는 인스턴스 값은 VS에서 `flat` varying으로 내보내고 GS가 정점마다 다시 내보낸다. 포워드 셰이더 문자열 조립과 `RenderPerformanceInvariantTest`의 "Before + evaluator + After" 동일성 검사가 이 변경에 맞아야 한다.
- 노멀 행렬을 셰이더에서 새로 계산해 칸을 아끼지 않는다(픽셀 차이 0 조건).

---

## 파일 경계와 순서

| Task | 담당 | 파일 | 병렬 |
|---|---|---|---|
| 1 메시 섹션 | W-U | `Engine/Mesh/UMesh.h/.cpp`, `Engine/Render/FRenderScene.h/.cpp`(섹션 포인터), `Tools/BakeBasicShapes/`, `Engine/Content/BasicShapes/*.mesh`, `UHardwareRasterizer.cpp`의 슬롯 구간 스캔 3곳을 섹션 순회로 교체, 관련 테스트. **`Test/main.cpp`는 Task 1만 고친다** | Task 2와 병렬 |
| 2 RHI 인스턴싱 | W-R | `Engine/RHI/*`(버퍼 용도 Instance·동적 갱신, 속성 divisor·정수 플래그, 두 번째 정점 스트림, `DrawIndexedInstanced`), `Engine/RHI/OpenGL/*`, `FOpenGLStateScope`(divisor·바인딩 복원), `Test/RenderGraphTest.cpp` 등 RHI 가짜 디바이스 테스트. 실제 GL 검사는 증거 생성기(`.superpowers/sdd/.../task2-evidence/`)로, `Test/main.cpp`는 건드리지 않는다 | Task 1과 병렬 |
| 3 명령 캐시 + instanced 패스 | W-R | 새 `Engine/Render/FMeshDrawCommand.h/.cpp`, `FScene`/`FPrimitiveSceneProxy`, `UHardwareRasterizer`, 셰이더(`HardwareRasterShaders.h`, `FShaderType.*`), `FSceneRenderer`(계측), 테스트, CLAUDE.md·렌더링 가이드 | Task 1·2 뒤 |

검수 묶음: **J = Task 1 + 2**, **K = Task 3**.

---

### Task 1: 메시 섹션 표 (W-U)

**Interfaces — Produces:**
- `struct FMeshSection { uint32_t firstIndex; uint32_t indexCount; uint32_t materialSlot; };`
- `const std::vector<FMeshSection>& UMesh::Sections() const;` (FinalizeGeometry가 채움, 빈 메시면 빈 벡터, 단일 재질이면 섹션 1개)
- `FRenderMeshInstance`에 `const FMeshSection* sections; uint32_t sectionCount;` (메시 소유, 빌린 포인터)

- [ ] `FinalizeGeometry`: `triMaterial`이 있으면 삼각형을 슬롯 기준 **안정** 정렬(인덱스 3개와 `triMaterial`을 함께), 같은 슬롯 연속 구간마다 섹션 하나. 이미 정렬돼 있으면 순서 불변. 슬롯 범위 밖 값은 `materialForTri`와 같이 0으로.
- [ ] `.mesh` 버전 2: 버전 1 끝에 섹션 표(sn, 그 뒤 섹션마다 u32 3개). 읽을 때 버전 1은 섹션을 만들고, 버전 2는 섹션 표가 인덱스·슬롯과 맞는지 확인(안 맞으면 로드 실패). 저장은 버전 2만. BasicShapes 다시 굽기(README 절차).
- [ ] `MergeWithSlots`·FBX/OBJ 경로는 FinalizeGeometry를 거치므로 따로 고칠 것 없음을 확인. `MergeWithSlots` 뒤 FinalizeGeometry가 불리는지 확인하고, 안 불리면 부른다.
- [ ] `UHardwareRasterizer`의 슬롯 구간 스캔(depth·base·shadow 3곳)을 섹션 순회로 교체. `ValidMesh`의 매 패스 전체 인덱스 스캔은 GeometryRevision 기준 캐시로(결과 같음).
- [ ] **규칙:** 섹션과 유효성 캐시는 `MarkGeometryDirty`(FinalizeGeometry 포함) 때 다시 만든다. `indices`·`triMaterial`을 직접 고친 뒤 `MarkGeometryDirty`/`FinalizeGeometry`를 부르지 않는 것은 지원하지 않는다(CLAUDE.md "edits call MarkGeometryDirty/FinalizeGeometry"). 그렇게 고치는 기존 테스트가 있으면 그 테스트에 Finalize 호출을 넣는다.
- 테스트: 기존 `mesh_material_test`, `GPUMeshCacheTest`, `CullingDataTest`, `Test/main.cpp:1952-1997`(슬롯 큐브 identity 201/202) 통과. 기대값이 "구간 3개"처럼 정렬 전 순서에 묶여 있으면 섹션 2개로 고치고 이유를 report에. 새 테스트는 하나만: 섞인 `triMaterial = {1,0,1,0}` 메시의 정렬 결과(섹션 2개, 각 삼각형의 정점·슬롯 짝 유지), v1→v2 저장·다시 읽기 동일.
- 확인: 5모드 픽셀 차이 0(다중 재질 큐브 장면 포함), 다중 재질 FBX(있는 샘플 또는 MergeWithSlots 큐브)의 BasePass 드로우 = 섹션 수, GL 게이트 4종, 레이 효과 게이트 이미지 동일.

### Task 2: RHI 인스턴싱 (W-R)

**Interfaces — Produces:**
- `ERHIBufferUsage::Instance`, `FRHIBufferDesc`(또는 기존 생성 인자)에 동적 여부 → GL은 `GL_DYNAMIC_DRAW`/`GL_STREAM_DRAW`, 갱신은 크기가 늘 때만 재할당하고 아니면 `glBufferSubData`(orphan 허용).
- `FRHIVertexAttribute`에 `uint32_t divisor`(0=정점, 1=인스턴스)와 `bool integer`(→ `glVertexAttribIPointer`).
- `FRHICommandList::SetInstanceInput(FRHIBuffer& instanceBuffer, const FRHIVertexLayout& layout, uint32_t firstInstanceByteOffset)` — 정점 입력과 별도 바인딩. 위치는 정점 레이아웃과 겹치지 않는 번호(4부터).
- `FRHICommandList::DrawIndexedInstanced(uint32_t indexCount, uint32_t firstIndex, uint32_t instanceCount)` → `glDrawElementsInstanced`. `SetVertexInput`는 이전에 켠 인스턴스 속성의 divisor를 0으로 되돌린다.
- mat4 속성은 열 4개(위치 4칸)로 표현.
- [ ] `FOpenGLStateScope`가 바뀐 속성의 divisor·활성 상태를 저장·복원(외부 상태 오염 없음, 기존 hostile-state 테스트 방식에 한 줄 추가).
- 테스트: RHI 단위(가짜 디바이스) 기존 테스트 통과 + 실제 GL 작은 검사 하나(인스턴스 3개 삼각형을 인스턴스 오프셋으로 그려 픽셀 3곳 확인, 정수 속성 값이 그대로 전달). 빌드·실행은 잠금 문장대로.

### Task 3: draw 명령 캐시 + instanced 패스 (W-R, Task 1·2 뒤)

**Interfaces — Consumes:** Task 1 `Sections()`·`FRenderMeshInstance::sections`, Task 2 인스턴스 입력·`DrawIndexedInstanced`.
**Produces:**
- `struct FMeshDrawCommand { EMeshPass pass; uint64_t assetId; const UMesh* mesh; FMeshSection section; const Material* material(텍스처 해석용 식별자); bool twoSided; bool translucent; uint32_t instanceSlot; }` (이름·필드는 작업자 판단으로 조정 가능, report에 최종 형태)
  - **GPU 객체 포인터(`FMeshRenderData*`, `FRHITexture*`, 파이프라인)는 캐시하지 않는다.** 그릴 때 메시 캐시·텍스처 해석·파이프라인 변형으로 얻는다(컨텍스트 세대·디바이스 재생성·지연 해제 안전).
  - **컬링 변형(행렬식 부호)은 캐시하지 않는다.** 배치 키를 만들 때 그 프레임의 model 행렬로 계산한다(트랜스폼만 바뀌어도 바로 반영, 재생성 0 유지).
- `FMeshDrawCommandBuilder::Build(const FRenderMeshInstance&, ...)`: 인스턴스 하나의 패스별(Depth, Base, Shadow) 명령 목록. FScene 프록시 추가·`RecreatePrimitive` 때 호출해 캐시, FScene 없는 월드는 그 프레임에 호출.
- 프레임 인스턴스 데이터 행: model(mat4), normal transform(mat3 또는 mat4 열 3개), objectIdentity(uint), materialIdentity(uint), 스칼라 머티리얼(albedo, ambient, specular, emissive, shininess, mirror, uvTiling).
- [ ] 패스 람다: 보이는 명령을 (변형, AssetId, 섹션, 텍스처)로 정렬해 병합, 인스턴스 데이터를 패스당 한 번 업로드, 배치마다 `DrawIndexedInstanced`. 반투명은 뒤→앞, instanceCount 1.
- [ ] 셰이더: 인스턴스 값을 uniform 대신 속성으로(정수 identity는 `flat`). 조명·뷰·투영·섀도는 uniform 그대로. 포워드(Flat·Gouraud)·디퍼드·깊이·섀도 모두.
- [ ] `GeometryRevision` 변경이 프록시 재생성을 하지 않던 문제: 명령이 섹션을 들고 있으므로 리비전이 바뀌면 그 프록시 명령을 다시 굽는다(리비전 비교).
- [ ] 계측: `hardwareDrawCalls` 의미(실제 GL 호출 수), `instancesDrawn`, `shadowDrawCalls`, `instanceBufferUploads`, `drawCommandRebuilds`를 `FSceneRenderer::Stats()`로.
- [ ] 테스트·문서 갱신: `Test/main.cpp:5966-6004`(드로우 1, instancesDrawn = count), `:6185/:6194/:6200`, `:6286`, `RenderPerformanceInvariantTest`의 셰이더·소스 문자열 검사(실제 계약에 맞게 고치고, 바꾼 검사 목록을 report에), CLAUDE.md의 "one indexed BasePass draw per instance" 문장, `docs/rendering/hardware-raster-ray-effects.md`.
- 확인: 5모드·섀도 켬/끔 픽셀 차이 0, 1/100/1000 큐브의 드로우·인스턴스·업로드 수치, Review Focus 1~6 장면(혼합 오버라이드·음수 스케일·양면이 한 장면에, 스케일 -1 전환 전후), 정지 장면 `drawCommandRebuilds` 0·이동 0·재질 교체 1 — **이 재생성 검사는 FScene을 붙인 경로(`Test/main.cpp:6286` 방식)에서** 한다(성능 픽스처는 FScene이 없어 매 프레임 빌더만 탄다), GL 게이트 4종, 에디터 스크린샷.
