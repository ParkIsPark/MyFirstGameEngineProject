# 엔진 리팩토링 1묶음 (계획 1 + R0~R2 + FMath/FInterpCurve + Vulkan 준비물 + Phong 오류 수정) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.
>
> 이 저장소의 실행 규칙(사용자 전역 지침): 구현은 Codex terra 작업자가 맡고, 지휘는 Opus 스레드가 한다. 병렬로 맡긴 작업자는 **같은 작업 트리**를 쓰므로 **커밋하지 않고, 빌드·실행도 하지 않는다**. 지휘자가 합친 뒤 한 번에 빌드·확인·커밋한다. 6개 프로젝트/필터 파일(루트 `Engine`, `Test`, `Template`의 `.vcxproj`/`.filters`) 등록도 지휘자가 합칠 때 한 번에 한다(작업자는 새 파일 목록만 보고).

**Goal:** 기본 도형을 공유 `.mesh` 에셋 한 경로로 바꾸고, 엔진 루프를 `FEngineLoop`로 분리해 가변 스텝 1회 Tick·UI 프레임 분리·입력 스냅샷·자유 비행 카메라를 세우며, `FMath`·`FInterpCurve`를 추가하고 Vulkan 준비물(헤더·로더·반사)을 저장소에 넣는다.

**Architecture:** 스펙 문서가 설계를 이미 확정했다. 이 계획은 그 확정 항목을 작업자 몫으로 나누고 순서·담당 파일·확인 방법을 정한다. 설계 세부는 각 Task가 가리키는 스펙 절을 그대로 따른다.

**Tech Stack:** C++17, VS2022 Win32(32비트), OpenGL 3.3/4.3 compatibility, GLFW, GLM, Dear ImGui 1.91.5, Assimp.

**Spec:** `docs/superpowers/specs/engine-refactor/` — 00-index.md(결정 기록), 01-basic-shapes.md, 02-loop-tick-components.md(R0~R2), 09-math-utility.md, 10-vulkan-migration.md(V0 준비물).

## Global Constraints

- Win32 고정. 라이브러리는 vendored. 새 엔진 헤더·소스는 6개 프로젝트/필터 파일 모두에 등록(지휘자가 함).
- `UMesh::GenerateSphere` 정점 순서와 코스 FCG 투영 규약(`FTransform::MakeProjFCG`)은 건드리지 않는다.
- RT off는 레이 백엔드를 초기화·할당·업로드·드로우·디스패치·동기화하지 않는다.
- 메시 하나를 1/100/1000 액터가 공유하면 업로드 1회, 인스턴스당 드로우.
- `UMesh::AssetId()`는 불변. 기하 변경은 `GeometryRevision`.
- 예전 월드·`.mesh` 호환 코드를 넣지 않는다. 저장소 안 월드 파일·테스트 픽스처만 새 형식으로 다시 만든다.
- `GAME_BUILD`는 Editor/ImGui에 의존하지 않는다(`Engine/Framework/GameEngine.h:13`, `Template/Template.vcxproj:74`).
- `FLuaBindingRegistry`는 Engine.Log만. 바인딩을 늘리지 않는다.
- 테스트는 확인할 실제 동작이 있는 최소 범위만. 기존 게이트를 먼저 쓰고, 새 테스트는 아래 Task가 이름을 든 것만.
- 커밋 메시지 끝: `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`(지휘자가 커밋).

## Review Focus

- 같은 메시 파일을 임포트 경로(절대 경로)와 월드 로드 경로(`Content/...` 상대)로 열 때 에셋이 하나여야 한다 → Task 1 확인에 포함.
- 연결 프로젝트·패키지처럼 cwd에 `Engine/`이 없을 때 `/Engine/BasicShapes/*.mesh`가 풀려야 한다 → Task 1의 `FEnginePaths` 확인.
- 창을 닫는 프레임에 렌더·스왑하지 않고, 창 드래그·브레이크포인트 뒤 Δt가 0.1초로 잘려야 한다 → Task 4 확인.
- PIE 중 에디터 카메라가 월드 카메라를 덮어쓰지 않고 자유 비행 입력이 먹어야 한다 → Task 6 확인.
- `FInterpCurve::Eval`이 같은 시간 키 두 개·범위 밖 입력에서 UE와 같은 값을 줘야 한다 → Task 7 테스트에 포함.

## 병렬 구성과 담당 파일

| 단계 | 작업자 | Task | 담당 파일(이 밖은 고치지 않음) |
|---|---|---|---|
| A (병렬) | W1 | 1~3 계획 1 | `Engine/Mesh/*`, `Engine/Core/FEnginePaths.*`(새), `Engine/Import/UFbxImporter.cpp`, `Engine/Editor/FEditorAssetWorkflow.cpp`, `Engine/Editor/EditorEngine.cpp`의 스폰·`LoadMeshFile`·`LoadWorld`·Details 도형 슬라이더 부분, `Engine/Render/FRenderScene.cpp`(텍스처 로드 이동이 닿을 때만), `Tools/BakeBasicShapes/`(새), `Engine/Content/BasicShapes/`(새), 저장소 안 월드 파일·픽스처 |
| A (병렬) | W2 | 4 R0 | `Engine/Framework/FEngineLoop.*`(새), `Engine/Framework/Engine.cpp/.h`, `Engine/Framework/GameEngine.*`, `Test/main.cpp`의 `main`과 `FBounded*App` 부분, `Template/main.cpp` |
| A (병렬) | W3 | 7 FMath·FInterpCurve | `Engine/Math/`(새 폴더), `Test/MathUtilityTest.cpp`(새, 단독 main) |
| A (병렬) | W5 | 9 Phong 오류 수정 | `Engine/Render/Shaders/RasterLightingShaders.h`, `Engine/Render/Shaders/SharedLightingShaderSource.h`, `Engine/Render/Shaders/HardwareRasterShaders.h`(Phong 관련 부분만), `Engine/Render/URasterLightingPass.cpp`, `Engine/Render/UHardwareRasterizer.cpp`(셰이딩 유니폼 부분만) |
| A (병렬) | W4 | 8 Vulkan 준비물 | `include/vulkan/`, `include/vk_video/`, `ThirdParty/volk/`, `ThirdParty/SPIRV-Reflect/`(모두 새) |
| B (A 뒤) | W2 | 5~6 R1·R2 | `Engine/Framework/*`, `Engine/Editor/EditorEngine.cpp`의 ImGui 초기화·프레임·PIE Tick·카메라 덮어쓰기 부분, `Engine/Editor/FUIApplication.*`(새 또는 기존), `Engine/World/UWorld.*`, `Engine/Player/*`, `Engine/Input/FInputState.*`(새), `Test/main.cpp`의 `FBounded*App` |

- R1·R2는 `EditorEngine.cpp`를 W1과 같이 고치므로 A가 합쳐진 뒤에 맡긴다.
- 검수 묶음: 이 1묶음 전체가 정식 검수 하나(Neon). 태스크 사이에는 작업자 자체 확인(코드 읽기 수준)만.

---

### Task 1: 엔진 콘텐츠 경로와 기본 도형 굽기 (W1)

**Files:**
- Create: `Engine/Core/FEnginePaths.h`, `Engine/Core/FEnginePaths.cpp`, `Tools/BakeBasicShapes/BakeBasicShapes.cpp`(+ 짧은 build/run 메모 `Tools/BakeBasicShapes/README.md`), `Engine/Content/BasicShapes/{Cube,Plane,Sphere}.mesh`
- Modify: `EngineRoot.props` 또는 `OpenglViewer.props`(엔진 루트 매크로)

**Interfaces:**
- Produces: `namespace FEnginePaths { std::string ResolveEngineContent(const std::string& virtualPath); bool IsEngineVirtualPath(const std::string& ref); }` — `/Engine/` 접두 가상 경로를 실제 파일 경로로. 못 찾으면 빈 문자열.
- Produces: 매크로 `ENGINE_ROOT_DIR`(끝 `/` 없음, `/` 구분).

- [ ] **Step 1:** 스펙 01 설계 2·1-d·1-e대로 `ResolveEngineContent` 구현. 찾는 순서: cwd의 `Engine/Content` → exe 폴더에서 위로 올라가며 `Engine/Content` → `ENGINE_ROOT_DIR "/Engine/Content"`.
- [ ] **Step 2:** 굽기 도구: `GenerateCube(glm::vec3(1))`, `GeneratePlane(glm::vec2(5))`, `GenerateSphere(1, 28, 14)` → `SaveBinary`. 도구는 `Test/` 밖(스펙 1-e). 지휘자가 합친 뒤 한 번 실행해 `.mesh`를 만든다(작업자는 실행하지 않음).

### Task 2: 한 경로 `UMesh::Resolve` (W1)

**Files:**
- Modify: `Engine/Mesh/UMesh.cpp/.h`, `Engine/Mesh/UMeshComponent.cpp`, `Engine/Import/UFbxImporter.cpp`, `Engine/Editor/EditorEngine.cpp`(스폰 244-247, `LoadMeshFile` 385-414, 소멸자 105 delete, `LoadWorld` 212-215), `Engine/Editor/FEditorAssetWorkflow.cpp`(126 `.mesh` 분류, 275 반환 경로)

**Interfaces:**
- Consumes: Task 1 `FEnginePaths::ResolveEngineContent`.
- Produces: `static UMesh* UMesh::Resolve(const std::string& ref)` — 파일 ref는 정규화 키(가상 경로 또는 프로젝트 기준 상대 `generic_string`, 소문자)로 캐시. descriptor ref(`Cube hx hy hz`, `Plane sx sy`, `Sphere r w h`)는 절차 생성. nullptr는 캐시하지 않음. `static void UMesh::InvalidateResolved(const std::string& ref)` — 재임포트 때 키 무효화.

- [ ] **Step 1:** 스펙 01 설계 3·4·8과 1-a·1-b·1-c대로: 스폰·임포트·월드 로드 모두 `Resolve`. `meshAssets_` 제거. FBX는 `aiProcess_PreTransformVertices` 후 `MergeWithSlots`로 합치고 `parts` 해제. 모든 슬롯 텍스처 로드를 `Resolve` 직후 한 곳으로. 파일이 없으면 경고 + 같은 값 절차 생성.
- [ ] **Step 2:** 저장소 안 월드 파일·픽스처의 메시 ref를 새 형식(`/Engine/BasicShapes/Cube.mesh` 등)으로 다시 만든다. 이전 형식 분기는 넣지 않는다.
- [ ] **Step 3:** 루트 `CLAUDE.md`의 Add/Cube 문장(58행 부근)과 README 같은 설명을 새 경로로 고친다(스펙 01 설계 9).

### Task 3: 도형 파라미터 슬라이더 (W1)

**Files:**
- Modify: `Engine/Editor/EditorEngine.cpp`(1565-1585 부근 Details 도형 영역)

- [ ] **Step 1:** 스펙 01 설계 6과 권고(슬라이더 기본값 28·14)대로: 구운 에셋 액터에도 Cube·Plane·Sphere 슬라이더. 움직이면 그 액터만 descriptor ref로, 기본값으로 돌리면 구운 ref로. 드래그 중에는 미리보기 메시 하나를 고쳐 쓰고 놓을 때 `Resolve`. 파라미터 영역과 트랜스폼 영역을 나누고 툴팁("공유 메시를 바꿈 / 이 액터의 배치만 바꿈").

**Task 1~3 확인(지휘자, 합친 뒤):** 빌드 → `.\bin\Test.exe --meshrevisiontest`, `--render-performance-selftest`(1/100/1000 공유 큐브 업로드 1회), `box.fbx` 게이트(`Test/main.cpp:309-338`) → 에디터에서 세 도형 스폰 스크린샷(바꾸기 전과 비교) → 저장·다시 열기 → 같은 파일을 임포트 경로와 월드 경로로 열어 에셋 하나인지(Stats의 메시 수/업로드 수).

### Task 4: R0 `FEngineLoop`·`GuardedMain` (W2, 단계 A)

**Files:**
- Create: `Engine/Framework/FEngineLoop.h`, `Engine/Framework/FEngineLoop.cpp`
- Modify: `Engine/Framework/Engine.cpp/.h`(`Run` 274-291), `Test/main.cpp`(`main`), `Template/main.cpp`

**Interfaces:**
- Produces: `class FEngineLoop { public: int Init(Engine& engine); void Tick(); bool ShouldExit() const; void Exit(); };` `int GuardedMain(Engine& engine, int argc, char** argv);` — 예외를 잡아 정리하고 종료 코드 반환.
- Produces: `static constexpr float kMaxDeltaSeconds = 0.1f;` (`FEngineLoop.h`)

- [ ] **Step 1:** 스펙 02 R0 행과 "R0 세부(권고)"대로: 창·Δt·PollEvents·Swap을 `Engine::Run`에서 `FEngineLoop`로. 순서는 Δt(상한 0.1초) → `glfwPollEvents` → `glfwWindowShouldClose` 재확인(닫히면 렌더·스왑 안 함) → `Engine::Tick` → Swap. Game 모드 ESC·Q 종료 유지. `Test/main.cpp`와 `Template/main.cpp`의 `main`이 `GuardedMain`을 쓴다. 기존 `Engine::Run`은 `GuardedMain`으로 넘기는 얇은 래퍼만 남기거나 호출처를 모두 옮긴 뒤 지운다(호출처가 남지 않게).

**확인(지휘자):** 빌드 → `--hw-raster-selftest`, 에디터·게임 실행 스크린샷이 이전과 같음, ESC·Q 종료.

### Task 5: R1 가변 스텝 1회·Tick 순서 통일·UI 프레임 분리 (W2, 단계 B)

**Files:**
- Create/Modify: `Engine/Editor/FUIApplication.h/.cpp`(에디터 ImGui 구현), `Engine/Framework/FEngineLoop.*`(UI 인터페이스 `IUIFrame`), `Engine/Framework/Engine.cpp`, `Engine/Editor/EditorEngine.cpp`(ImGui 초기화 546-551, 프레임·PIE Tick 684-696), `Test/main.cpp`(`FBoundedEditorRenderApp`/`FBoundedGameRenderApp` 6032-6112 부근)

**Interfaces:**
- Consumes: Task 4 `FEngineLoop`.
- Produces: `class IUIFrame { public: virtual ~IUIFrame() = default; virtual void BeginFrame() = 0; virtual void EndFrame() = 0; };` — 게임은 no-op 구현, 에디터는 `FUIApplication`이 ImGui `NewFrame`/`Render`+DrawData.
- Produces: `Engine::Tick(float dt)` 한 순서: (자리) 콘솔 sink → 서브시스템 Tick → 활성 월드(게임 월드 또는 PIE 월드) `Tick(dt)` 정확히 1번 → `Render()`.

- [ ] **Step 1:** 스펙 02 R1 행, "UI 프레임 분리(차단)", "R1 가변 스텝"대로. PIE Tick을 `Render()` 밖, `Engine::Tick`의 월드 Tick 자리로. Δt는 `FEngineLoop`의 Δt(ImGui DeltaTime 아님). `ImGui::Image`·ImGuizmo는 BeginFrame/EndFrame 사이 그대로.

**확인(지휘자):** PIE에서 큐브 회전·물리가 이전과 같음(녹화나 두 시점 스크린샷), 에디터 패널·기즈모 동작, `FBounded*App` 게이트 통과.

### Task 6: R2 입력 스냅샷·자유 비행 카메라 (W2, 단계 B)

**Files:**
- Create: `Engine/Input/FInputState.h/.cpp`, `Engine/Player/ASpectatorCamera` 또는 기존 `UPlayerController`에 스펙테이터 모드(작업자 선택, 보고에 적음)
- Modify: `Engine/Framework/FEngineLoop.cpp`(PollEvents 직후 스냅샷 1회), `Engine/World/UWorld.cpp`(Tick 첫 단계 입력 소비), `Engine/Player/UPlayerController.cpp`, `Engine/Editor/EditorEngine.cpp`(1879-1883 PIE 카메라 덮어쓰기 끔)

**Interfaces:**
- Produces: `struct FInputState { bool Key(int glfwKey) const; bool KeyPressed(int glfwKey) const; glm::vec2 MouseDelta() const; bool MouseButton(int b) const; static FInputState Capture(GLFWwindow*, const FInputState& prev); };`
- Produces: `void UWorld::SetInput(const FInputState&)` 또는 `UWorld::Tick(float dt, const FInputState&)` 중 하나(작업자 선택, 보고에 적음).

- [ ] **Step 1:** 스펙 02 R2 행과 "R2 입력·카메라"대로. WASD 이동, 마우스 우클릭 드래그 회전(에디터 카메라와 같은 조작), 속도는 상수. 게임 모드·PIE에서 동작. Q 종료 유지. 폰 빙의·3인칭은 하지 않는다.

**확인(지휘자):** PIE·게임 모드에서 WASD·마우스로 카메라가 움직이는 두 시점 스크린샷.

### Task 7: `FMath`·`FInterpCurve` (W3)

**Files:**
- Create: `Engine/Math/FMath.h`(헤더 전용), `Engine/Math/InterpCurve.h`(헤더 전용: `EInterpCurveMode`, `FInterpCurvePoint<T>`, `FInterpCurve<T>`, 별칭), `Test/MathUtilityTest.cpp`(단독 `main`, `Test.vcxproj` 밖, 기존 단독 테스트 recipe 형식)

**Interfaces:**
- Produces(`FMath`, 스칼라와 `glm::vec2/3/4` 템플릿): `Lerp`, `Clamp`, `CubicInterp(P0,T0,P1,T1,A)`, `CubicInterpDerivative`, `SmoothStep(A,B,X)`, `FInterpTo(Current,Target,DeltaTime,InterpSpeed)`, `VInterpTo`, `UnwindDegrees`, `IsNearlyEqual(A,B,Tol)`, `Bezier(P0,P1,P2,P3,A)`, `EvaluateBezier(P0,P1,P2,P3,NumPoints,std::vector<T>& OutPoints) -> float`.
- Produces(`InterpCurve.h`): 스펙 09 "다음 단계: 다중 구간 곡선"·"구현 기준" 절의 이름 그대로(`InVal`, `OutVal`, `ArriveTangent`, `LeaveTangent`, `InterpMode`, `Points`, `bIsLooped`, `AddPoint`, `MovePoint`, `Reset`, `Eval`, `AutoSetTangents`; 모드 6개).

- [ ] **Step 1: 실패하는 테스트 작성** — `Test/MathUtilityTest.cpp`:
  - `CubicInterp(0,1,1,1,0)==0`, `(…,1)==1`; `CubicInterpDerivative` A=0이 T0, A=1이 T1.
  - `UnwindDegrees(190)==-170`, `UnwindDegrees(-190)==170`.
  - `FInterpTo` 30fps 30프레임과 144fps 144프레임 결과 차이 < 1e-2(같은 1초).
  - `EvaluateBezier(…, NumPoints=11, out)` → `out.size()==11`, `out.front()==P0`, `out.back()==P3`.
  - `FInterpCurveFloat`: 키 (0,0),(1,10),(2,0) Linear → `Eval(0.5)==5`, `Eval(-1)==0`, `Eval(3)==0`. 같은 시간 키 (1,10),(1,20) → `Eval(1.0)`이 UE 경로대로 앞 키 값. Constant 모드 → `Eval(0.99)==0`. `AddPoint`를 (2,·),(0,·),(1,·) 순서로 넣어도 `Points`가 시간순. `MovePoint` 뒤 모드·접선 보존. CurveAuto + `AutoSetTangents()` 뒤 양 끝 접선 0.
- [ ] **Step 2:** 스펙 09대로 구현. 식·분기는 UE 줄 번호가 스펙에 있다(`UnrealMathUtility.h`, `InterpCurve.h:331-380`, `:692-740`, `InterpCurvePoint.h:201`, `:241`, `Vector.h:2193-2242`). 클램프 접선은 `ComputeClampableFloatVectorCurveTangent`와 같은 규칙.
- [ ] **Step 3:** 단독 테스트는 지휘자가 빌드·실행한다(작업자는 실행하지 않음). 기존 glm 호출은 바꾸지 않는다.

### Task 8: Vulkan 준비물 vendoring (W4)

**결정(제 판단, 00-index에 기록):** 32비트 `vulkan-1.lib`를 넣는 대신 **volk**(MIT, 런타임에 시스템 `vulkan-1.dll` 로드)를 쓴다. Vulkan SDK 설치 없이 32비트에서 링크 문제가 없다. 헤더는 Khronos **Vulkan-Headers**, 셰이더 반사는 **SPIRV-Reflect**(소스 2개). 셰이더 컴파일러(shaderc/glslang) 32비트는 V2에서 정한다(10 문서의 (a)/(b)).

**Files:**
- Create: `include/vulkan/*`, `include/vk_video/*`(Vulkan-Headers의 `include/` 그대로), `ThirdParty/volk/{volk.h,volk.c,LICENSE.md}`, `ThirdParty/SPIRV-Reflect/{spirv_reflect.h,spirv_reflect.c,include/spirv/unified1/spirv.h,LICENSE}`, `ThirdParty/Vulkan/README.md`(출처 URL, 태그·커밋, 라이선스, 받은 날짜)

- [ ] **Step 1:** 공식 GitHub(KhronosGroup/Vulkan-Headers, zeux/volk, KhronosGroup/SPIRV-Reflect)에서 **서로 맞는 최신 Vulkan SDK 태그**(예: `vulkan-sdk-1.4.xxx.0`)를 골라 받는다. 받은 파일은 빈 임시 폴더에 풀고 필요한 파일만 복사한다. 실행 파일·스크립트는 실행하지 않는다.
- [ ] **Step 2:** 프로젝트 파일 등록·빌드 연결은 하지 않는다(V0 본 작업). `README.md`에 V0에서 할 일(volk를 C로 컴파일, `VK_NO_PROTOTYPES`, 6개 프로젝트 등록)을 적는다.

**확인(지휘자):** 파일 존재, 라이선스·출처 README, 세 저장소 태그가 같은 SDK 판.

### Task 9: 기존 Phong 셰이딩 오류 수정 (W5)

사용자 지시(2026-12-06): "기존 퐁 셰이딩에서 있는 오류 수정도 하고". 어떤 오류인지 사용자가 특정하지 않았으므로 먼저 찾는다(superpowers:systematic-debugging 방식).

- [ ] **Step 1: 코드 읽기로 후보 찾기** — Phong 경로(`URasterLightingPass` + 셰이더 소스)를 Flat·Gouraud와 비교하며 읽는다. 볼 것: 노멀 변환(비균등 스케일에서 `uNormalTransform`이 역전치인지), 보간 노멀 재정규화, 뷰 벡터·라이트 벡터 공간 일치(월드/뷰 섞임), 스페큘러 반사식(Phong `R·V` vs Blinn `N·H`)과 지수, 감쇠·다중 라이트 합산, 감마/sRGB 이중 적용, 앞뒤면(two-sided) 노멀 뒤집기, FCG 투영 부호 처리(`clip = -P·V·world`)와 월드 위치 일관성. 각 후보에 근거 줄을 붙인다.
- [ ] **Step 2: 확정된 결함만 수정** — 코드 경로로 확인되는 결함만 고친다. 추측 수정은 하지 않고 후보로 보고한다. Flat·Gouraud는 바꾸지 않는다(셰이딩 단계 구분 계약).
- [ ] **Step 3:** 빌드·실행은 하지 않는다. 보고에 결함별 근거(파일:줄), 고친 내용, 지휘자가 스크린샷으로 확인할 장면(예: 비균등 스케일 구, 근접 점광원, 높은 지수)을 적는다.

**확인(지휘자):** `--raster-lighting-selftest=lighting.ppm` → 고치기 전·후 같은 장면 스크린샷 비교(하이라이트 위치·모양·밝기).

---

## 묶음 끝 (지휘자)

1. A 단계 합치기 → 6개 프로젝트 파일 등록 → 굽기 도구 실행 → 빌드(직렬 MSBuild, `/FS`) → Task 1~4·7·8 확인.
2. B 단계(Task 5~6) 맡기기 → 합치기 → 빌드 → Task 5~6 확인.
3. 변경이 닿는 기존 테스트: `Test/RunStandaloneTests.ps1`, `Test/ScriptPackagingTest.ps1`(토폴로지 변경), README 게이트 중 위 Task가 이름을 든 것.
4. Neon 정식 검수(1묶음 전체) → 지적 수정 → 재확인(Neon+Sol) → 커밋.
