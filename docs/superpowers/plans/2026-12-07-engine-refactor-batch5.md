# 엔진 리팩토링 5묶음 (R6a 패스 분할·PrePass + 에디터 UI-C) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 하드웨어 경로 렌더러를 이름 있는 패스 목록으로 실행하고 깊이 PrePass를 넣는다. 에디터 뷰포트에는 상단 바, FPS 겹침, 스냅, 최대화, 눈 숨김 반영을 얹는다.

**Architecture:** 두 작업을 병렬로 진행한다.

- **R6a(Task 1):**
  - `FSceneRenderer`의 하드웨어 실행기를 `ERenderPass` 목록 순서대로 패스 함수 하나씩 부르는 구조로 바꾼다.
  - 순서는 `DepthPrePass → HardwareGBuffer(=BasePass, 깊이 EQUAL·쓰기 끔) → RasterLighting → RayTracedEffects(RT 켬일 때만) → Composite`다.
  - 뷰 단위 옵션 `FSceneViewOptions`(숨길 액터 집합)를 `Render`에 받아 추출 단계에서 거른다.
- **UI-C(Task 2):** 에디터 쪽에서 뷰포트 위에 겹치는 바와 오버레이를 그린다. 눈 숨김 집합은 이 옵션으로 렌더러에 넘긴다.
- RDG(R6b)와 RHI(R6r)는 다음 묶음이다. 이번에는 그래프나 RHI 없이 패스 경계만 만든다.

**Tech Stack:** Win32 VS2022 C++17, OpenGL 3.3/4.3 compatibility, GLSL 330, Dear ImGui v1.91.5-docking, ImGuizmo.

**Spec:**
- `docs/superpowers/specs/engine-refactor/06-render-graph.md`: R6a, PrePass
- `docs/superpowers/specs/engine-refactor/11-editor-ui.md`: 목표 10·11, UI-C
- `docs/superpowers/specs/engine-refactor/11-editor-ui-tokens.md`
- 결정 기록: `00-index.md`

## Global Constraints

- **프로젝트 등록:** 새 엔진 헤더·소스는 여섯 프로젝트·필터 파일(루트 Engine, Test, Template의 `.vcxproj`/`.filters`)에 모두 등록한다. 등록은 버스 잠금 `file:myfirstgameengineproject-vcxproj`를 잡고 한다.
- **RT off 계약:** 레이 백엔드를 초기화·할당·업로드·드로우·디스패치·동기화하지 않는다. 포워드(Flat·Gouraud) 모드는 실행 시 RT off로 취급한다. 저장값은 유지한다.
- **정상 프레임:** 텔레메트리용 리드백(`glReadPixels`, 쿼리 결과 대기 등)을 넣지 않는다. 오버드로우 계측은 selftest 게이트 안에서만 한다.
- **에디터 전용 상태:** Outliner 눈 숨김, 스냅 값, 최대화, Show 토글은 월드·프로젝트 파일에 저장하지 않는다. Game 산출물(`GAME_BUILD`)에도 들어가지 않는다.
- **ImGui 경계:** `FSceneRenderer::Render`는 ImGui 프레임 밖에서 프레임당 한 번만 부른다(R6 계약).
- **셰이딩:** 스펙큘러는 Blinn-Phong N·H를 유지한다. Flat·Gouraud·Phong의 단계 구분을 유지한다.
- **좌표·투영:** 투영 규칙(FCG signed-negative near/far)과 회전 단위(도)를 바꾸지 않는다.
- **빌드:** 직렬 MSBuild에 `_CL_=/FS`를 쓴다. 잠금은 `build:myfirstgameengineproject`, 화면은 `screen`이다.
- **커밋:** 작업자는 커밋하지 않는다. 같은 작업 트리를 함께 쓴다.

## Review Focus

1. **결과 이미지 동일성:** 패스 분할과 PrePass 뒤에도 Flat·Gouraud·Phong의 결과 이미지가 이전과 같아야 한다. 같은 정점 변환을 쓰지 않으면 EQUAL 테스트에서 구멍이 생긴다.
2. **Translucent 재질:** Translucent는 PrePass에 넣지 않는다. 이전처럼 보이는지 확인한다.
3. **눈 숨김:** 숨긴 액터는 렌더(래스터와 RT)·피킹·기즈모에서 빠진다. 다시 켜면 다음 프레임에 돌아온다. PIE 전후로 숨김 상태가 유지된다.
4. **입력 가로채기:** 상단 바나 FPS 오버레이 위에서 클릭·휠을 써도 카메라 조작이나 피킹이 일어나지 않는다.
5. **최대화 왕복:** 최대화를 켰다 끄면 dock 레이아웃이 그대로 돌아온다. 크기 0 프레임 건너뛰기 계약도 유지된다.

---

## 파일 경계

| Task | 담당(수정 가능) | 손대지 않음 |
|---|---|---|
| 1 R6a | `Engine/Render/**`(FSceneRenderer, FRenderPipelinePlan, UHardwareRasterizer, UHardwareGBuffer, FRenderScene, 셰이더 소스 헤더, 새 `FSceneView.h`), `Test/**` 중 렌더 테스트, 여섯 프로젝트 파일(잠금) | `Engine/Editor/**`, `Engine/Framework/FViewportClient.h` |
| 2 UI-C | `Engine/Editor/**`(EditorEngine, UI/*), 필요하면 여섯 프로젝트 파일(잠금) | `Engine/Render/**` |

Task 2는 Task 1이 만드는 `FSceneViewOptions`와 `Render` 매개변수를 쓴다. Task 1은 아래 Interfaces를 **맨 먼저** 만든다. 빌드가 되면 Task 2 작업자에게 버스 `send`로 알린다. Task 2는 그 전까지 렌더러에 기대지 않는 부분(상단 바·스냅·최대화·FPS·입력 차단)을 먼저 한다.

검수 묶음: **C = Task 1 + Task 2**. 둘 다 끝나면 지휘자가 합쳐 확인하고 정식 검수를 받는다.

---

### Task 1: R6a. 렌더러를 패스로 나누기 + 깊이 PrePass

**Files:**
- Create: `Engine/Render/FSceneView.h`
- Modify:
  - `Engine/Render/FSceneRenderer.h/.cpp`(실행기를 패스 함수로 분할)
  - `Engine/Render/FRenderPipelinePlan.h/.cpp`(`DepthPrePass` 추가)
  - `Engine/Render/UHardwareRasterizer.h/.cpp`(PrePass 그리기, BasePass 깊이 상태)
  - `Engine/Render/Shaders/HardwareRasterShaders.h`(`invariant gl_Position`, 깊이 전용 프로그램)
  - `Engine/Render/FRenderScene.h/.cpp`(숨김 필터)
- Test: 기존 `Test/WorldRendererRoutingTest.cpp`, `RenderPerformanceInvariantTest`, README의 실제 GL 게이트(`--hw-raster-selftest`, `--raster-lighting-selftest`, `--ray-effects-selftest`, `--render-performance-selftest`)

**Interfaces:**
- Produces(맨 먼저 만들 것):
  ```cpp
  // Engine/Render/FSceneView.h
  #include <unordered_set>
  class AActor;
  struct FSceneViewOptions
  {
      std::unordered_set<const AActor*> hiddenActors; // 에디터 뷰에서만 숨김. 저장하지 않음.
  };
  ```
  `FSceneRenderer::Render(UWorld&, const ACamera&, FRenderTarget&, const FRenderFeatures&, const FRenderQuality&, const FBackendSelection&, std::uint64_t expectedContextGeneration = 0, const FSceneViewOptions* viewOptions = nullptr)`. `nullptr`이면 지금과 같다.
- Produces: `enum class ERenderPass { DepthPrePass, HardwareGBuffer, RasterLighting, RayTracedEffects, Composite }`. `BuildRenderPipelinePlan`은 하드웨어 경로에서 `DepthPrePass`를 `HardwareGBuffer` 앞에 넣는다.
- Consumes: R5 `FScene` 어댑터(`FRenderScene` 추출), R6 `FViewportClient`.

- [ ] **Step 1: FSceneView.h를 만들고 Render 매개변수를 넣는다.**
  - `ExtractRenderScene`과 FScene 어댑터 양쪽에서 `hiddenActors`에 든 액터의 메시 인스턴스를 뺀다.
  - 빼는 일은 추출 단계에서 하므로 래스터와 레이 효과 입력 모두에서 빠진다.
  - 빌드한 뒤 Task 2 작업자에게 send로 알린다.
- [ ] **Step 2: 기존 테스트에 검사를 더한다.**
  - 대상은 `WorldRendererRoutingTest`의 GL 없는 주입 실행기 경로다. `hiddenActors`에 넣은 액터는 `request.scene` 메시 인스턴스에 없고, 다른 액터는 남는지 검사한다.
  - 계획(`passPlan`)에 대해서는 `DepthPrePass`가 `HardwareGBuffer` 바로 앞에 있는지, RT 끔이면 `RayTracedEffects`가 없는지 검사한다.
  - 실행해 실패를 확인한다.
- [ ] **Step 3: 패스 분할.**
  - 하드웨어 실행기의 `Execute`를 `passPlan`을 순회하는 루프로 바꾼다. 각 `ERenderPass`마다 멤버 함수 하나(`RunDepthPrePass`, `RunBasePass`, `RunLighting`, `RunRayEffects`, `RunComposite`)를 부른다.
  - 실패 처리, 진단, 통계 증가는 지금 위치의 의미를 그대로 둔다.
- [ ] **Step 4: PrePass.**
  - 불투명(`EMaterialBlendMode::Opaque`) 인스턴스만 깊이 전용 프로그램(정점 셰이더만, 컬러 쓰기 끔)으로 `SceneDepth`에 쓴다. 클리어하고 LESS, 쓰기 켬.
  - BasePass는 불투명에 대해 깊이 테스트 `EQUAL`, 깊이 쓰기 끔으로 그린다.
  - Translucent는 지금과 같은 깊이 상태로 그린다.
  - 두 패스는 같은 정점 변환 코드와 `invariant gl_Position`을 쓴다.
  - 불투명 인스턴스는 카메라 거리 기준 앞에서 뒤로 정렬한다. 정렬은 그리기 순서만 바꾸고, 인스턴스 데이터와 업로드 횟수는 바꾸지 않는다(CLAUDE.md의 "cube 1/100/1000 → 업로드 1회, 인스턴스당 드로우 1회" 계약 유지).
- [ ] **Step 5: 확인.**
  - 빌드, RunStandaloneTests, README 실제 GL 게이트 전부를 돌린다.
  - 결과 이미지 동일성: 이전 커밋(`2b06bc5`) 빌드와 새 빌드로 같은 장면의 Flat·Gouraud·Phong·Depth View를 백버퍼로 캡처해 픽셀 차이를 낸다(허용치는 보고에 적는다). 장면은 겹친 불투명 구 여럿 + Translucent 하나다.
  - 오버드로우: selftest 안에서만 `GL_SAMPLES_PASSED` 쿼리로 BasePass 샘플 수를 PrePass 전후로 비교한다.
  - RT 켬(Phong)에서 레이 효과도 그대로인지 캡처한다.
- [ ] **Step 6: 문서.** `CLAUDE.md`의 렌더링 계약 문단과 `docs/rendering/hardware-raster-ray-effects.md`에 PrePass와 패스 순서를 한 줄씩 반영한다.

### Task 2: UI-C. 뷰포트 상단 바·FPS 겹침·스냅·최대화·눈 숨김 반영

**Files:**
- Modify: `Engine/Editor/EditorEngine.h/.cpp`(뷰포트 창, 피킹, 기즈모, `RenderViewport`가 `FSceneViewOptions`를 넘김), `Engine/Editor/UI/FEditorPanels.*`, `FEditorWidgets.h`, `FEditorTheme.h`
- Test: 기존 `ScriptEditorBootTest`, `ScriptEditorWorkflowTest`, `ScriptErrorIsolationTest`, RunStandaloneTests

**Interfaces:**
- Consumes: Task 1의 `FSceneViewOptions`와 `Render(..., viewOptions)`.
- Produces: 없음(에디터 내부).

- [ ] **Step 1: 뷰포트 상단 바(11-editor-ui.md 목표 10, 토큰 문서 값)**
  - 구성: ≡ 메뉴, Perspective 드롭다운(Perspective만 활성, 나머지는 비활성 표시), `Lit · <셰이딩>` 표시, Depth View 토글(기존 체크박스를 이리로 옮김).
  - Show 드롭다운: Colliders(기존 `DrawColliders`), Light icons(라이트 위치에 Lucide 전구를 ImGui 오버레이로), Grid(XZ 평면 격자를 ImGui 오버레이로, `DrawColliders`와 같은 투영 사용).
  - 그리드 스냅 0.5와 회전 스냅 15°: 켜고 끄는 토글이 있고 ImGuizmo snap 값으로 넘긴다.
  - 최대화 버튼.
  - 아래쪽 도움말 글자(RMB+WASD/QE Fly 등).
- [ ] **Step 2: FPS 겹침**
  - 뷰포트 오른쪽 위에 FPS와 프레임 ms를 그린다.
  - 상태바 FPS와 같은 값을 쓴다.
- [ ] **Step 3: 최대화**
  - 뷰포트 dock 창이 메인 dock 영역을 다 덮게 한다.
  - 다시 누르면 원래 dock 배치로 돌아온다(레이아웃 ini를 망가뜨리지 않는다).
  - 뷰포트 크기 변화는 기존 "직전 프레임 콘텐츠 크기" 경로를 그대로 탄다.
- [ ] **Step 4: 입력 차단**
  - 상단 바, 드롭다운, FPS, 도움말 위에 마우스가 있으면 카메라 조작, 피킹, 기즈모 시작을 하지 않는다.
- [ ] **Step 5: 눈 숨김 반영**(Task 1의 Step 1 알림을 받은 뒤)
  - `RenderViewport`가 숨김 집합으로 `FSceneViewOptions`를 채워 넘긴다.
  - 피킹은 숨긴 액터를 건너뛴다.
  - 숨긴 액터가 선택돼 있으면 기즈모를 그리지 않는다. 선택은 유지한다.
  - PIE 화면에는 적용하지 않는다. 에디터 뷰에서만 숨긴다(스펙 목표 8).
- [ ] **Step 6: 확인**
  - 빌드, RunStandaloneTests, 지정 스크립트 테스트 세 개를 돌린다.
  - 백버퍼 캡처로 다음을 남긴다.
    - 상단 바 전체
    - Show 각 토글 켬/끔
    - 스냅이 켜진 기즈모 이동 값(0.5 단위)
    - 최대화 켬/끔
    - 눈 숨김 전후(뷰포트에서 사라짐)와 숨긴 위치 클릭 시 선택 안 됨
    - 상단 바 위 클릭 시 선택·카메라가 바뀌지 않음
  - 시안 `01_main_editor.png`와 나란히 비교한 소감을 보고에 적는다.

---

## 검수와 마무리

- 두 Task가 끝나면 지휘자가 한 트리에서 빌드하고 핵심 화면을 직접 본다. 그다음 묶음 C 정식 검수(Neon)를 받고, 지적을 고친 뒤 재확인(Neon 해결 + Sol 회귀)을 거쳐 커밋한다.
- UI-A·B·C가 다 끝나므로, 커밋 뒤 사용자에게 UI 구조도·그래프 보고서(11-editor-ui.md "끝난 뒤 보고")를 낸다.
- 다음 묶음은 R6r(RHI) → R6b(RDG, Phong 경로만) → R6c다.
