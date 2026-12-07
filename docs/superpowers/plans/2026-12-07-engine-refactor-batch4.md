# 엔진 리팩토링 4묶음 (R5 지속 FScene·프록시 + R6 FViewportClient·FSceneRenderer + 에디터 UI-A·UI-B) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.
>
> 실행 규칙(사용자 전역 지침):
> - 구현은 Codex terra, 지휘는 Opus 스레드, 커밋은 지휘자가 한다.
> - 작업자 둘: 렌더 작업자(Task 1 → Task 2)와 UI 작업자(Task 3 → Task 4). 1단계는 Task 1 ∥ Task 3, 2단계는 Task 2 ∥ Task 4다. 단계가 끝날 때마다 지휘자가 합치고 확인한 뒤 정식 검수를 받는다(검수 묶음 A = Task 1+3, B = Task 2+4).
> - 파일 경계: 1단계에서 Task 1은 `Engine/Editor/`를 고치지 않는다(에디터 쪽 FScene 붙이기 호출 몇 줄은 지휘자가 합칠 때 넣는다. Task 1은 넣을 자리와 코드를 보고서에 적는다). 2단계에서 Task 2는 `EditorEngine.cpp`의 프레임 순서·뷰포트만, Task 4는 `Engine/Editor/UI/`의 Outliner·Content Browser·Details·위젯 파일만 고친다.
> - 여섯 프로젝트·필터 파일은 두 작업자가 함께 고친다. 고치기 직전에 버스 잠금 `file:myfirstgameengineproject-vcxproj`를 잡고, 고친 뒤 바로 놓는다. 빌드는 `build:myfirstgameengineproject` 잠금으로 차례를 탄다.
> - 보고서는 UTF-8로 쓴다.

**Goal:**
- 매 프레임 월드 전체를 뽑던 렌더 장면을 지속 `FScene`과 프리미티브 프록시로 바꾼다. 바뀐 컴포넌트만 갱신한다(R5).
- 에디터·게임이 `FViewportClient`를 거쳐 하나의 `FSceneRenderer`를 부른다.
- 에디터 뷰포트 렌더를 ImGui 위젯 그리기 밖으로 뺀다(R6).

**Architecture:**
- 스펙 03의 R5·R6 행과 다음 절이 설계를 확정했다:
  - "R5 전제(차단)"
  - "에디터 뷰포트 렌더를 UI 밖으로"
  - "R6 이름·계약(차단)"
  - "R5 FScene 프록시 저장"
  - "렌더 명령 인터페이스를 R5에 먼저 도입"
  - "프리미티브 추가·갱신 경로"
- 렌더 스레드(R7.5), draw 명령 캐시·인스턴싱(R7), 패스 분할(R6a)은 이번 묶음에 넣지 않는다.

**Tech Stack:** C++17, VS2022 Win32, OpenGL 3.3/4.3 compatibility, Dear ImGui.

**Spec:** `docs/superpowers/specs/engine-refactor/03-scene-renderer-threads.md`, `02-loop-tick-components.md`("Push식 dirty 등록"), `11-editor-ui.md`(UI-A·UI-B), `00-index.md`. 시안 이미지: `.superpowers/sdd/2026-12-07-engine-refactor-batch4/design/01_main_editor.png`, `02_raytracing_menu_open.png`, `03_notes_card.png`, 구현 값 `docs/superpowers/specs/engine-refactor/11-editor-ui-tokens.md`(색·탭·위젯 치수·크기, 이 값이 스펙 11 목표 12보다 자세하면 이쪽을 따른다), Figma https://www.figma.com/design/ZBIX9vPsOwc4jUTjNS7qhA.

## Global Constraints

- **언리얼 이름과 관계:**
  - `FScene`, `FPrimitiveSceneProxy`, `FPrimitiveSceneInfo`(필드 `PackedIndex`)
  - `UPrimitiveComponent::CreateSceneProxy()`, `UPrimitiveComponent::SceneProxy`(컴포넌트는 프록시 포인터만 든다)
  - `FScene::AddPrimitive`, `RemovePrimitive`, `UpdatePrimitiveTransform`
  - `EnqueueRenderCommand(const char* name, F&& cmd)`
  - `FViewportClient`, `FSceneRenderer`
- **렌더 명령:** `EnqueueRenderCommand`는 지금은 `cmd()`를 즉시 실행한다. 람다는 값으로 캡처한다: 프록시 포인터, 행렬 값. 게임 객체를 참조로 캡처하지 않는다.
- **PackedIndex:** 추가는 배열 끝에 넣는다. 제거는 swap-remove하고, 자리를 옮긴 프록시의 `PackedIndex`를 갱신한다. 이 번호는 렌더 쪽만 안다. 3묶음의 dirty 목록 인덱스와는 별개다.
- **FScene 소유:** 활성 월드(에디터 월드 또는 PIE·게임 월드)에만 붙인다. Undo/Redo 스냅샷·클립보드·복제 월드에는 붙이지 않는다. `SetEditorWorld`, `OnPlay`/`OnStop`, 게임 월드 로드에서 교체·정리한다. FScene이 없는 월드는 지금처럼 `ExtractRenderScene`으로 즉시 추출한다(테스트·교육용 경로 폴백).
- **처리 경로:** 3묶음의 `UActorComponent::DoDeferredRenderUpdates`를 `UPrimitiveComponent`가 오버라이드한다.
  - RenderState: 프록시 제거 + 재생성
  - Transform만: `UpdatePrimitiveTransform`(새 행렬 + 이전 행렬)
  - 모두 `EnqueueRenderCommand`를 거친다.
  - 공유 `Material` 실시간 편집은 setter를 거치지 않으므로 리비전 비교로 잡는다. 프록시가 만들어질 때 리비전을 기록하고, 프레임 끝에 다르면 RenderState로 처리한다.
- **이번 묶음의 프록시 범위:**
  - 메시 컴포넌트만 프록시를 만든다(`UMeshComponent::CreateSceneProxy`). Shape 콜라이더는 렌더하지 않으므로 프록시를 만들지 않는다(nullptr).
  - 광원과 환경은 지금처럼 프레임마다 월드에서 읽어 어댑터가 채운다. 개수가 적어서 프록시화의 이득이 없다(제 판단, R7 이후 재검토).
- **어댑터:** R5에서는 `FSceneRenderer`(지금의 `UWorldRenderer`)가 FScene → `FRenderScene` 어댑터로 읽는다. 하위 패스(UHardwareRasterizer 등)는 바꾸지 않는다. `FRenderScene`의 메시 순서와 objectIdentity는 `PackedIndex` 순서를 따른다.
- **CLAUDE.md "Normal rendering contract" 유지:**
  - 에디터와 게임이 각각 렌더러를 정확히 한 번 부른다.
  - RT off에서 레이 백엔드는 0회다.
  - 정상 프레임에서 CPU 브리지 카운터는 0이다.
  - 텔레메트리용 readback은 없다.
  - R6에서 이름이 바뀌는 곳은 CLAUDE.md와 테스트 문자열을 함께 고친다.
- 커밋 메시지 끝: `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.

## Review Focus

- 같은 프레임에 액터 추가·삭제가 섞여도 남은 프록시가 제 행렬로 그려지는가(PackedIndex 갱신). → Task 1 테스트
- 정지 장면에서 프록시 추가·삭제·행렬 갱신이 0이고, 하나를 옮기면 행렬 갱신 1·재생성 0인가. 재질 교체 시 그 프록시만 재생성 1인가. → Task 1 테스트
- PIE 시작·정지, 월드 열기, Undo/Redo 뒤 FScene이 활성 월드에만 붙어 있고, 빠진 월드의 프록시가 남지 않는가. → Task 1 확인
- 공유 재질을 Details에서 실시간 편집했을 때 다음 프레임 화면에 반영되는가. → Task 1 확인(화면)
- 에디터 프레임에서 월드 렌더가 ImGui NewFrame~Render 밖에서 정확히 1회이고, 뷰포트 크기를 바꾼 다음 프레임에 맞춰지며, 기즈모·피킹이 렌더에 쓴 카메라와 일치하는가. → Task 2 확인
- UI를 옮긴 뒤에도 기존 기능(Play/Pause/Stop, Play (Window), Undo/Redo, Add Actor, 기즈모, Shading, RT 토글, 컴포넌트 추가, 에셋 드래그 앤 드롭, 스크립트·머티리얼 Details, Build Log)이 그대로 동작하는가. → Task 3·4 확인(화면 + 기존 에디터 테스트)
- Flat·Gouraud를 고르면 RT 메뉴가 비활성이고 렌더 요청이 RT off가 되며, Phong으로 돌아오면 저장된 RT 설정이 그대로 살아나는가. → Task 3 테스트
- dock 배치를 바꾸고 재시작해도 배치가 유지되고, Reset Layout이 시안 배치로 돌아가며, `imgui.ini`가 Game·패키지에 들어가지 않는가. → Task 3 확인

## 구성

| Task | 담당 파일(주) | 검수 묶음 |
|---|---|---|
| 1 R5 | 새 `Engine/Render/FScene.h/.cpp`, `FPrimitiveSceneProxy.h/.cpp`, `RenderCommand.h`. `Engine/Physics/UPrimitiveComponent.*`, `Engine/Mesh/UMeshComponent.*`, `Engine/World/UWorld.*`(FScene 포인터, 붙이기·떼기), `Engine/Render/UWorldRenderer.*`(어댑터), `Engine/Framework/Engine.*`·`GameEngine.*`(FScene 소유·교체 도우미), 새 `Test/FSceneTest.cpp`(자체 main). `Engine/Editor/`는 고치지 않음 | A |
| 3 UI-A | `Engine/Editor/External/imgui/**`(docking 판 교체), 새 `Engine/Editor/External/fonts/**`(Inter·Lucide + 라이선스), 새 `Engine/Editor/UI/*`(테마·위젯·툴바·메뉴바·하단 탭·상태바, 패널 분리), `Engine/Editor/EditorEngine.*`, `Engine/Editor/DeveloperSettingsPanel.cpp`(테마만), `Template/Package.ps1`(글꼴 복사), `.gitignore`(에디터 레이아웃 ini) | A |
| 4 UI-B | `Engine/Editor/UI/FEditorOutliner.*`, `FEditorContentBrowser.*`, `FEditorDetailsPanel.*`, `FEditorWidgets.*`(추가 위젯) | B |
| 2 R6 | 새 `Engine/Framework/FViewportClient.h/.cpp`(또는 Editor/Game 쪽에 나눔). `UWorldRenderer` → `FSceneRenderer` 이름 변경(파일·클래스·호출부). `EditorEngine.cpp`의 Render/DrawUI/DrawViewport 순서, `GameEngine.cpp`의 Render, `Test/WorldRendererRoutingTest.cpp` 문자열 검사, `CLAUDE.md`, `README.md`, `docs/rendering/hardware-raster-ray-effects.md`의 이름 | B |

---

### Task 1: 지속 FScene과 프리미티브 프록시 (R5)

**Interfaces (Produces):**
```cpp
template<class F> void EnqueueRenderCommand(const char* Name, F&& Cmd);   // 지금은 즉시 실행

class FPrimitiveSceneProxy {            // 컴포넌트 값의 렌더용 사본. 게임 객체를 소유하지 않는다
public:
    virtual ~FPrimitiveSceneProxy();
    FPrimitiveSceneInfo* GetPrimitiveSceneInfo() const;
};
class FMeshSceneProxy : public FPrimitiveSceneProxy { /* mesh 포인터(공유 에셋), 해석된 재질 슬롯·오버라이드, uvTiling, 기록한 재질 리비전 */ };
struct FPrimitiveSceneInfo { FPrimitiveSceneProxy* Proxy; int32_t PackedIndex; };

class FScene {
public:
    void AddPrimitive(UPrimitiveComponent* Component);        // 게임 쪽: CreateSceneProxy → Enqueue("AddPrimitive")
    void RemovePrimitive(UPrimitiveComponent* Component);     // Enqueue("RemovePrimitive"), swap-remove
    void UpdatePrimitiveTransform(UPrimitiveComponent* Component); // Enqueue("UpdateTransform") 새 행렬 + 이전 행렬
    // 렌더 쪽 병렬 배열: Proxies, PrimitiveTransforms, PrevPrimitiveTransforms, NormalTransforms (인덱스 = PackedIndex)
    struct FStats { uint64_t adds = 0, removes = 0, transformUpdates = 0, renderStateRecreates = 0; };
    const FStats& Stats() const;   // 누적
};
// UPrimitiveComponent
virtual FPrimitiveSceneProxy* CreateSceneProxy();   // 기본 nullptr
FPrimitiveSceneProxy* SceneProxy = nullptr;
// UWorld
void SetScene(FScene* Scene);   // 붙일 때 모든 프리미티브 AddPrimitive, 뗄 때 모두 RemovePrimitive
FScene* GetScene() const;       // 없으면 nullptr (기존 UScene& GetScene()과 이름이 겹치면 GetRenderScene()으로 한다)
```

- [ ] **Step 1:** `Test/FSceneTest.cpp`(자체 main, Engine.lib 링크, `RunStandaloneTests.ps1`이 찾는다). GL 없이 돈다. 검사 항목:
  - (a) A·B·C 추가 → B 제거 → 남은 A·C의 PackedIndex가 0·1이고, 각 행렬이 자기 컴포넌트 월드 행렬이다
  - (b) 정지 상태로 `SendAllEndOfFrameUpdates` 3회 → adds·removes·transformUpdates 증가 0
  - (c) 하나만 이동 → transformUpdates +1, renderStateRecreates +0, 이전 행렬 = 이동 전 행렬
  - (d) 메시 교체(`MarkRenderStateDirty`) → 그 컴포넌트만 renderStateRecreates +1
  - (e) 공유 Material의 런타임 리비전 변경 → 그 재질을 쓰는 프록시만 재생성
  - (f) 같은 프레임에 스폰·파괴를 섞은 뒤에도 (a)와 같은 일관성이 유지된다
- [ ] **Step 2:** 위 인터페이스를 구현한다.
  - 등록 시점: 액터 BeginPlay 또는 Spawn(월드에 FScene이 있을 때), 컴포넌트 Adopt, `UWorld::SetScene`
  - 해제 시점: 컴포넌트 소멸, Destroy(2묶음 지연 삭제와 맞춘다), `SetScene(nullptr)`
  - 프록시는 FScene이 소유한다
- [ ] **Step 3:** `UWorldRenderer::Render`는 월드에 FScene이 있으면 어댑터로 `FRenderScene`을 만들고, 없으면 `ExtractRenderScene`을 쓴다. 에디터·게임 엔진은 활성 월드에 FScene을 붙인다(Global Constraints의 소유 규칙).
- [ ] **Step 4:** 빌드와 확인(빌드 잠금):
  - 기존 게이트 전부(특히 `--render-performance-selftest`의 bounded Editor/Game 실제 경로), `RunStandaloneTests.ps1`, `ScriptPackagingTest.ps1`
  - 에디터 화면 증거(백버퍼 캡처, 임시 훅은 끝나면 제거):
    - (a) 액터 추가 다음 프레임에 보인다
    - (b) 액터 삭제 뒤 다른 액터가 제자리에 그려진다
    - (c) 공유 재질 색을 Details에서 바꾸면 다음 프레임에 반영된다
    - (d) PIE 시작·정지 뒤 장면이 같다

### Task 2: FViewportClient와 FSceneRenderer (R6)

**Interfaces (Produces):**
```cpp
class FViewportClient {
public:
    virtual ~FViewportClient();
    virtual void Draw(FSceneRenderer& Renderer) = 0;   // 월드 렌더 1회
};
// FEditorViewportClient: 에디터 뷰포트 렌더 타깃(viewportTarget_)에 그린다. 크기는 직전 프레임 Viewport 창 크기.
//   그 프레임 렌더에 쓴 카메라를 UI 단계(기즈모·피킹)에 넘긴다.
// FGameViewportClient: 백버퍼에 그린다.
// FSceneRenderer: UWorldRenderer의 새 이름. 공개 함수와 Stats는 그대로 둔다.
```

- [ ] **Step 1:** `UWorldRenderer` → `FSceneRenderer` 이름을 바꾼다. 파일 이름, 6개 프로젝트 등록, 호출부, 테스트, 문서를 함께 고친다. 옛 이름의 별칭은 남기지 않는다.
- [ ] **Step 2:** 에디터 프레임 순서를 바꾼다:
  1. World.Tick
  2. SendAllEndOfFrameUpdates
  3. `FEditorViewportClient::Draw`(뷰포트 렌더)
  4. UI: BeginFrame → DrawUI(Viewport 창은 `ImGui::Image`로 그 타깃을 붙이기만) → EndFrame
  - 게임은 `FGameViewportClient::Draw` 뒤에 UI 없음.
  - `Test/WorldRendererRoutingTest.cpp`의 "렌더러를 정확히 한 번 부른다" 검사는 새 구조에 맞게 바꾼다. 검사 의미는 유지한다.
- [ ] **Step 3:** 빌드와 확인:
  - 기존 게이트 전부, 독립 테스트, 패키징
  - 에디터 화면 증거:
    - (a) 뷰포트 창 크기를 바꾼 뒤 화면이 늘어나지 않고 맞춰진다
    - (b) 기즈모 드래그와 클릭 선택이 정확하다
    - (c) PIE와 Play(Window)가 같은 장면을 보여 준다
  - 프레임 안 렌더 호출 위치는 로그나 카운터로 확인한다.

### Task 3: 에디터 UI-A — docking·테마·툴바·RT 메뉴·메뉴바·하단 탭·상태바 (스펙 11 UI-A)

**Interfaces (Produces, Task 4가 씀):**
```cpp
// Engine/Editor/UI/FEditorTheme.h
namespace EditorTheme {
    void Apply();                                   // 색·둥근 모서리·간격 (스펙 11 목표 12의 값)
    void LoadFonts();                               // Inter 12px 본문 + Lucide 아이콘 병합 + 한글 범위(malgun.ttf, 있으면). 실패 시 기본 글꼴
    ImFont* Body(); ImFont* Bold(); ImFont* Icons();
}
// Engine/Editor/UI/FEditorWidgets.h  (Task 4가 같은 파일에 더한다)
namespace EditorWidgets {
    bool IconButton(const char* lucideGlyph, const char* tooltip, bool active = false, bool enabled = true);
    bool Segmented(const char* id, const char* const* labels, int count, int* current, const bool* enabled = nullptr);
    void SectionHeader(const char* label, const char* rightText, bool* open);   // Details 접히는 섹션 머리
}
// Engine/Editor/UI/ 패널 클래스: 생성자에서 EditorEngine&를 받고 Draw()만 공개한다.
class FEditorToolbar; class FEditorMenuBar; class FEditorBottomTabs; class FEditorStatusBar;
class FEditorOutliner; class FEditorContentBrowser; class FEditorDetailsPanel;   // 1단계는 기존 코드를 그대로 옮긴 상태
```

- [ ] **Step 1 (ImGui docking 교체):** 공식 저장소 github.com/ocornut/imgui의 `v1.91.5`와 `v1.91.5-docking` 태그 소스 묶음을 `.superpowers/sdd/2026-12-07-engine-refactor-batch4/downloads/`에 받는다(사용자 허락 2026-12-07). 지금 `Engine/Editor/External/imgui/`를 `v1.91.5` 원본과 비교해 로컬 수정이 있으면 목록을 보고서에 적고 docking 판에 옮긴다. 그다음 같은 파일 구성(`backends/` 포함, 지금 쓰는 백엔드 파일만)을 docking 판으로 바꾼다. ImGuizmo가 그대로 빌드되는지 확인한다. 받은 묶음은 저장소에 넣지 않는다.
- [ ] **Step 2 (글꼴):** Inter(github.com/rsms/inter 공식 릴리스)와 Lucide 아이콘 글꼴(github.com/lucide-icons/lucide 공식 릴리스의 lucide-font)을 받아 `Engine/Editor/External/fonts/`에 `Inter-Regular.ttf`·`Inter-SemiBold.ttf`·`lucide.ttf`와 각 라이선스 파일(OFL·ISC)을 넣는다. `Template/Package.ps1`이 이 폴더를 패키지에 복사하게 하고 `ScriptPackagingTest`가 통과하는지 본다. 글꼴 파일이 없을 때 기본 글꼴로 대체되는지 한 번 확인한다.
- [ ] **Step 3 (패널 분리, 동작 그대로):** `EditorEngine.cpp`의 DrawToolbar·DrawMenuBar·DrawBuildLog·DrawStatusBar·DrawOutliner·DrawDetails(및 Draw*Details)·DrawContentBrowser를 위 패널 클래스로 옮긴다. 이 단계에서는 모양·동작을 바꾸지 않는다. 새 파일은 여섯 프로젝트·필터 파일에 등록한다(잠금). `GAME_BUILD`(Game 구성)에서는 컴파일되지 않게 한다(지금 Editor 전용 파일과 같은 방식). 빌드 + `RunStandaloneTests.ps1`로 기존 에디터 테스트가 그대로 통과하는지 본다.
- [ ] **Step 4 (docking 배치):** `io.ConfigFlags |= ImGuiConfigFlags_DockingEnable`, 메인 창 `DockSpaceOverViewport`. 고정 좌표(`SetNextWindowPos/Size`) 배치를 지우고, 레이아웃 ini가 없을 때와 `Window > Reset Layout` 때 `DockBuilder`로 시안 배치(왼쪽 Outliner 260px, 오른쪽 Details 320px, 아래 Content Browser|Build Log 탭 236px, 가운데 Viewport, 위 툴바 고정)를 만든다. 레이아웃 ini 경로는 `Config/EditorLayout.ini`(gitignore), Game과 패키지에 넣지 않는다. 멀티 뷰포트는 켜지 않는다.
- [ ] **Step 5 (모양·툴바·메뉴):** 스펙 11 목표 1·2·3·5·6·11·12를 구현한다.
  - 툴바 세 묶음(왼쪽 저장·Undo/Redo·Add Actor·Gizmo 세그먼트·Local, 가운데 Play/Pause/Stop·Play in Window, 오른쪽 Shading 세그먼트·`Ray Tracing · <백엔드|Off> ▾`·Render Settings)
  - RT 메뉴(02 시안 그대로: Hardware Raster always on 비활성 체크, Enable Ray Tracing, 효과 4개, Backend 세그먼트, Render Settings...)
  - Shading 세그먼트 Flat/Gouraud/Phong/PBR(PBR 비활성 + 툴팁). `shadingModel < 2`(Flat·Gouraud)이면 RT 버튼과 메뉴 RT 칸 비활성 + 툴팁, 그리고 렌더 요청에 넘기는 `FRenderFeatures`의 `rayTracing`을 false로 넘긴다(저장된 값은 그대로)
  - Depth 토글과 FPS는 이번 단계에서는 상태바 옆 임시 자리에 둔다(뷰포트 바는 UI-C). ImGui Demo는 `Window` 메뉴로
  - 메뉴바 File·Edit·Window(Build Log, Render Settings, Developer Settings, ImGui Demo, Reset Layout)·Build·Help(About: 버전·라이선스 목록), 가운데 월드 이름·경로, 오른쪽 "Unsaved changes"(PushUndo 때 켜고 저장·열기 때 끔)
  - 하단 탭 Content Browser | Build Log(배지 OK/FAIL/Running)
  - 상태바: 모드 · 선택 · `Hardware Raster | RT On (Compute) | requested Auto`(실제 백엔드는 렌더러 `Stats().activeRayBackend`) · 빌드 상태 · FPS
- [ ] **Step 6 (테스트):** 렌더 요청 RT off 규칙을 검사로 고정한다. 기존 에디터 테스트 파일(`ScriptEditorWorkflowTest.cpp` 등 EditorEngine을 띄우는 곳) 하나에 최소로 더한다: Flat → 렌더 요청 `rayTracing == false`이고 월드의 `renderFeatures.rayTracing`은 원래 값 유지, Phong → 원래 값으로 요청.
- [ ] **Step 7 (확인, 빌드 잠금):** 빌드, `RunStandaloneTests.ps1`, `ScriptPackagingTest.ps1`, 생성 프로젝트 Editor·Game 구성 빌드. 화면 증거(백버퍼 캡처, 임시 훅은 끝나면 제거)를 `.superpowers/sdd/2026-12-07-engine-refactor-batch4/task3-evidence/`에: (a) 기본 배치 전체(01 시안과 비교) (b) RT 메뉴 연 상태(02 시안과 비교) (c) Flat 선택 시 RT 비활성 (d) 패널 하나를 끌어 다른 패널의 탭으로 붙인 상태 (e) 재시작 뒤 배치 유지, Reset Layout 뒤 기본 배치 (f) Play→Pause→Stop, Undo/Redo, Add Actor가 동작한 뒤 화면.

### Task 4: 에디터 UI-B — World Outliner·Content Browser·Details (스펙 11 UI-B)

**Interfaces:** Task 3의 `EditorTheme`, `EditorWidgets`, 패널 클래스. `FEditorWidgets`에 `Vec3Row(const char* label, float* xyz, float speed)`(빨/초/파 막대), `FilterChip(const char* label, ImU32 color, bool* on)`, `AssetTile(...)`, `TreeRow(...)`를 더한다.

- [ ] **Step 1 (Outliner):** 스펙 11 목표 8. 검색·필터·열 머리(Label/Type)·종류별 Lucide 아이콘·눈 토글·선택 줄 파란색·하단 "N actors · M selected"·Add 버튼(기존 Add Actor). 눈 토글은 에디터 전용 숨김 집합(저장 안 함)에 넣고, 뷰포트에서 실제로 빼는 것은 UI-C에서 한다(이번에는 집합과 아이콘 상태까지). 다른 액터의 비루트 컴포넌트에 붙은 자식 액터도 계층에 보인다(3묶음 R-B3와 같은 규칙).
- [ ] **Step 2 (Content Browser):** 스펙 11 목표 7. 왼쪽 폴더 트리, 경로, 색 칩 필터(All/World/Mesh/Material/Texture/Script), 에셋 검색, 타일 아래 종류별 색 띠, New·Import·새로고침은 지금 있는 기능만 연결. 기존 드래그 앤 드롭(에셋 → 뷰포트·Details 슬롯)은 그대로 동작해야 한다.
- [ ] **Step 3 (Details):** 스펙 11 목표 9. 이름 칸 + 종류·에셋 경로 한 줄 + 컴포넌트 트리(루트·자식, Add) + 속성 검색(라벨 부분 일치로 행을 거름) + 잠금 + 섹션을 한 화면에 쌓기(Transform·Mesh·Material·Physics·Light·Script, 시안 순서, 각각 접힘). 섹션 머리 오른쪽 글자는 시안대로(Mesh 삼각형 수, Script Enabled 등). 기존 Draw*Details의 편집 기능(메시 생성 파라미터, 머티리얼 편집, 콜라이더 상대 트랜스폼, 라이트, 스크립트 경로·순서·Enabled, 컴포넌트 추가·제거)은 전부 유지한다.
- [ ] **Step 4 (확인, 빌드 잠금):** 빌드, `RunStandaloneTests.ps1`(특히 ScriptEditorBoot·ScriptEditorWorkflow·ScriptErrorIsolation). 화면 증거를 `task4-evidence/`에: (a) 세 패널이 있는 전체 화면(01 시안과 비교) (b) Outliner 검색 결과 (c) Content Browser 칩 필터 하나만 켠 상태 (d) Details 속성 검색과 섹션 접힘 (e) 에셋을 뷰포트로 끌어 놓은 결과 (f) 스크립트 컴포넌트 Details 편집 뒤 저장·다시 열기.

