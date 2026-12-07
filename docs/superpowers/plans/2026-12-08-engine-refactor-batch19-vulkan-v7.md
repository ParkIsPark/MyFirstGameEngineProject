# 19묶음: Vulkan V7 (비동기 리드백·스크린샷) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 동기 `DebugReadbackTexture`와 종료 때만 되는 `--vk-capture`를, 두 백엔드에서 같은 모양으로 동작하는 비동기 `FRHIDevice::ReadbackTexture(target, callback)`와 백버퍼 캡처 하나로 바꾸고, 모든 이미지 비교 게이트가 이 경로로 GL과 Vulkan에서 통과하게 한다.

**Architecture:** Vulkan은 프레임 안(또는 프레임 밖이면 즉시 제출)에서 `vkCmdCopyImageToBuffer`를 기록하고, 그 제출의 serial이 완료되면 렌더 스레드의 펌프 지점에서 콜백을 부른다. GL은 `glGetTexImage`/`glReadPixels`로 바로 읽되 콜백은 같은 펌프 지점에서 부른다. 행 순서는 항상 위에서부터다.

**Tech Stack:** C++17 Win32, Vulkan 1.3(synchronization2), OpenGL 3.3/4.3, stb_image_write.

**Spec:** `docs/superpowers/specs/engine-refactor/10-vulkan-migration.md` "리드백 (V7)", "검증 기준". 조사: `.superpowers/sdd/v7-prep/readback-survey.md`.

## Global Constraints

- 루트 `CLAUDE.md` "통계용 리드백 금지"를 유지한다. 요청이 없는 정상 프레임은 리드백 일을 하나도 하지 않는다(스테이징 버퍼 생성·복사·펜스 대기 0).
- 행 순서는 두 백엔드 모두 "위 행부터". RGB8·RGB16F는 지금처럼 3채널로 다시 묶어 돌려준다. Depth24는 [0,1] float32. 큐브는 6층을 층 순서대로 이어 붙인다(지금 Vulkan과 같음, GL도 지원).
- Vulkan 레이아웃 전환은 추적되는 `ERHIAccess`/`Transition` 경로로 하고 복사 뒤 원래 상태로 되돌린다. 에디터 뷰포트 텍스처는 ShaderRead로 끝난다. synchronization validation 경고 0.
- 새 파일은 6개 프로젝트·필터 파일에 모두 등록한다. 빌드는 직렬 MSBuild + `/FS`, 확인은 `Test/RunStandaloneTests.ps1`, `Test/ScriptPackagingTest.ps1`.
- 스크린샷은 엔진 함수와 명령줄 인자만 만든다. 메뉴·단축키·Lua 바인딩은 만들지 않는다(Lua는 Engine.Log만).
- 커밋 제외: 실행 파일, 오브젝트, 테스트 이미지, `.spv`, `imgui.ini`, `demo_cube.obj`, `docs/index.bleve/`.

## 결정 (Rulings)

- R1 범위: 스펙 "검증 기준"의 "기존 실제 GL 게이트(README)는 GL 백엔드에서 계속 돈다"에 따라 `--hw-raster-selftest`, `--raster-lighting-selftest`, `--ray-effects-selftest`, `--ray-compute-init-selftest`, `--render-performance-selftest`의 GL 상태 검사(약 350개)는 옮기지 않는다. V7의 "테스트의 이미지 비교"는 두 백엔드를 받는 비교 게이트(Final·GBuffer·Ray·Editor·Cube 비교, 렌더 스레드 증거 캡처)다. V8 메모: 이 GL 전용 게이트는 `--rhi` 처리가 없으므로 기본값을 Vulkan으로 바꿀 때 GL을 명시적으로 강제해야 한다.
- R2 API 하나: `DebugReadbackTexture`는 지운다. 블로킹이 필요한 호출자는 `ReadbackTexture` 뒤 `FlushReadbacks()`를 부른다. 복사 구현은 백엔드마다 하나만 둔다.
- R3 콜백 스레드: 콜백은 렌더 스레드(GL 컨텍스트·Vulkan 제출을 가진 스레드)에서 불린다. 게임 스레드 소비자는 렌더 명령으로 요청하고 `std::promise`/결과 슬롯으로 받으며, 필요하면 렌더 명령 flush로 기다린다.
- R4 수명: 요청이 기록되면 결과 바이트는 요청이 가진 스테이징 버퍼에 있으므로, 그 뒤 대상 텍스처를 지우거나 크기를 바꿔도 결과는 유효하다(텍스처 해제는 이미 serial 지연). 스왑체인 재생성과 장치 종료는 GPU idle을 기다린 뒤 남은 요청을 펌프해 정상 결과로 콜백한다. 기록 전에 실패한 요청(형식 미지원, 정의되지 않은 레이아웃 등)은 `ok=false`와 이유로 다음 펌프에서 콜백한다. 콜백은 요청마다 정확히 한 번 불린다.
- R5 백버퍼: `BackbufferTexture()`는 Vulkan만 실제 텍스처를 준다. 그래서 화면 캡처는 별도 진입점 `RequestBackbufferReadback(callback)`으로 하고, 그 프레임 Present 직전 이미지를 읽는다(Vulkan: 스왑체인 이미지(오프스크린이면 복사된 뒤), GL: 스왑 직전 `glReadPixels` 기본 프레임버퍼 후 행 뒤집기). 결과는 RGBA8, BGRA면 R/B를 바꾼다.

## Review Focus

1. 프레임 도중(`begun`) 요청이 블로킹 제출 없이 기록되고 다음 펌프에서 완료된다 → Task 1 VulkanRHITest.
2. 같은 방향 오류는 GL↔Vulkan 비교로 잡히지 않는다: 위아래·좌우가 다른 알려진 이미지로 백엔드마다 절대 행 순서를 확인한다 → Task 1.
3. 요청 없는 정상 프레임 100개에서 리드백 카운터(요청·스테이징 생성·복사) 0 → Task 1.
4. 요청 뒤 대상 텍스처를 바로 지워도 결과가 맞고 콜백이 한 번 불린다 → Task 1.
5. 에디터 비교·크기 변경 스모크가 새 백버퍼 캡처로 바뀐 뒤에도 뷰포트 텍스처가 ShaderRead로 끝나고 sync validation 0 → Task 3.

---

### Task 1: 비동기 ReadbackTexture (두 백엔드)

**Files:**
- Modify: `Engine/RHI/FRHIDevice.h`, `Engine/RHI/RHIResources.h`(결과 구조체를 둘 곳이 여기면)
- Modify: `Engine/RHI/Vulkan/FVulkanDevice.{h,cpp}`, `Engine/RHI/OpenGL/FOpenGLDevice.{h,cpp}`
- Test: `Test/VulkanRHITest.cpp`

**Interfaces (Produces):**
```cpp
struct FRHIReadbackResult {
    bool ok = false; std::string error;
    std::uint32_t width = 0, height = 0, layers = 1;
    ERHIPixelFormat format{};
    std::vector<std::uint8_t> bytes; // rows top-first, layer-major
};
using FRHIReadbackCallback = std::function<void(FRHIReadbackResult&&)>;
struct FRHIReadbackStats { std::uint64_t requests=0, stagingAllocations=0, copies=0, completed=0, failed=0, pending=0; };
// FRHIDevice
virtual bool ReadbackTexture(FRHITexture&, FRHIReadbackCallback) = 0;      // false => callback still fires once with ok=false
virtual bool RequestBackbufferReadback(FRHIReadbackCallback) = 0;           // Task 3 uses it; Task 1 declares it, GL/Vulkan may return false+callback until Task 3
virtual void PumpReadbacks() = 0;   // render thread; fires completed callbacks
virtual void FlushReadbacks() = 0;  // render thread; outside a frame: submit/wait, then pump all
virtual FRHIReadbackStats ReadbackStats() const { return {}; }
```
`DebugReadbackTexture`는 Task 2에서 지운다(Task 1 동안은 남겨 두되 새 구현을 쓰지 않는다).

- [ ] **Step 1: VulkanRHITest에 실패하는 검사 추가**
  - `ReadbackOrder`: 4x2 RGBA8, 행0 = (255,0,0),(0,255,0),(0,0,255),(255,255,255), 행1 = 행0의 역순. 업로드 → `ReadbackTexture` → `FlushReadbacks` → bytes[0..3]==(255,0,0,255), bytes[16..19]==(255,255,255,255). GL 장치가 있는 실행에서도 같은 검사를 돈다.
  - `ReadbackMidFrame`: 프레임 begin 뒤 렌더 타깃에 지우기 색 (0.25,0.5,0.75,1) → 요청 → end/present. 요청 직후 `stats.copies`가 1 늘고 블로킹 제출 수(immediate submit 카운터)가 늘지 않는다. 다음 프레임 begin의 펌프에서 콜백, 값 (64,128,191,255)±1.
  - `ReadbackOutlivesTexture`: 요청 기록 뒤 텍스처 `reset()` → Flush → ok, 콜백 1회.
  - `ReadbackIdle`: 요청 없는 100프레임에서 `requests/stagingAllocations/copies` 변화 0.
  - 기존 RGB8/RGB16F 3채널, Depth float, RG32UI, 큐브 6층 검사는 `ReadbackTexture`로 바꿔 같은 기대값을 유지한다.
- [ ] **Step 2: 빌드 후 `--vulkan-rhi-selftest` 실패 확인** (미구현 링크/검사 실패).
- [ ] **Step 3: Vulkan 구현.** 프레임 안이면 현재 커맨드 버퍼에 Transition(→TransferSrc) + 복사 + 원래 상태로 Transition, 요청을 그 프레임의 retire serial과 함께 대기열에 둔다. 프레임 밖이면 즉시 제출 커맨드에 기록하고 그 제출 serial로 둔다(Flush만 기다린다). `PumpReadbacks`는 `CompletedFrameSerial()` 이하 요청을 매핑·재포장(4→3채널)·콜백·스테이징 해제(지연 큐). 프레임 begin에서 펌프한다. 스테이징 버퍼는 요청 때만 만든다. 스왑체인 재생성·종료는 idle 대기 뒤 펌프(R4).
- [ ] **Step 4: GL 구현.** `glGetTexImage` + 행 뒤집기를 지금 코드에서 옮기고 결과를 대기열에 넣어 다음 `PumpReadbacks`/`FlushReadbacks`에서 콜백한다. 큐브는 6면을 층 순서대로. GL 펌프 지점은 렌더 스레드 프레임 시작(디바이스 쪽 프레임 훅이 없으면 `FlushReadbacks`와 렌더러 프레임 시작에서 부른다).
- [ ] **Step 5: 확인.** NVIDIA·AMD에서 `--vulkan-rhi-selftest`(sync validation 켬) 통과, 경고 0. GL에서 `ReadbackOrder` 통과. 직렬 빌드 0.
- [ ] **Step 6: 보고서 작성(커밋은 지휘자).**

### Task 2: 호출자 이전, DebugReadbackTexture 제거

**Files:** `Engine/Render/FSceneRenderer.cpp:509-510`, `Test/main.cpp`(7559 ray-scene-capture, 7801 final-compare, 7270~ gbuffer-compare), `Test/VulkanRHITest.cpp`, `Test/RenderGraphTest.cpp:29`(스텁), `Engine/RHI/*Device.{h,cpp}`

**Interfaces:** Consumes Task 1 API. Produces: `DebugReadbackTexture` 없음.

- [ ] **Step 1:** 각 호출자를 `ReadbackTexture` + `FlushReadbacks`(또는 프레임 펌프)로 바꾼다. 결과 bytes는 지금과 같은 레이아웃이어야 하므로 `.bin` 비교 기준은 바뀌지 않는다.
- [ ] **Step 2:** `DebugReadbackTexture` 선언·구현·스텁을 지운다. `grep DebugReadbackTexture` 결과 0(문서의 역사 기록 제외).
- [ ] **Step 3: 확인.** `Test/RunRHIFinalComparison.ps1`, `Test/RunRHIGBufferComparison.ps1`, `Test/RunRHIRayComparison.ps1` 통과(기존 기준 그대로, 두 GPU, 렌더 스레드 On/Off). standalone·packaging 통과.
- [ ] **Step 4: 보고서(커밋은 지휘자).**

### Task 3: 백버퍼 캡처(스크린샷)와 비교 게이트 통일

**Files:** `Engine/RHI/Vulkan/FVulkanDevice.cpp`(Present, `CaptureLastPresented`, `__argv` 스캔 691), `Engine/RHI/OpenGL/FOpenGLDevice.cpp`, `Engine/Framework/FEngineLoop.cpp:148-158`, `Engine/Engine.{h,cpp}`(498 VulkanCapture), `Test/main.cpp`(7140~7230 cube-compare, 7827~7940 editor-compare, 6903 render-thread evidence), `Test/RunRHICubeComparison.ps1`, `Test/RunRHIEditorComparison.ps1`, `Test/RunRHIEditorResizeSmoke.ps1`, `Test/RunVulkanSmoke.ps1`, `docs/rendering/vulkan-notes.md`, `CLAUDE.md`, `README.md`(인자 목록이 있으면)

**Interfaces:**
```cpp
// Engine
void Engine::RequestScreenshot(const std::string& pngPath); // game thread; queues render command, writes PNG on completion, logs path or error
```
- 명령줄 `--capture=<png>`(백엔드 공통, 마지막 프레임). `--vk-capture=<png>`는 같은 동작의 별칭으로 남긴다.

- [ ] **Step 1:** `RequestBackbufferReadback` 구현(R5). Vulkan은 슬롯별 상시 readback 버퍼와 `captureRequested` 인자 스캔을 없애고 요청이 있을 때만 스테이징을 만든다. GL은 스왑 직전 `glReadPixels(GL_RGBA, GL_UNSIGNED_BYTE)` + 뒤집기.
- [ ] **Step 2:** `Engine::RequestScreenshot`과 `--capture`/`--vk-capture` 처리. 종료 경로의 `CaptureVulkan`·`CaptureLastPresented`를 이것으로 바꾼다.
- [ ] **Step 3:** `Test/main.cpp`의 cube-compare GL `glReadPixels`(7214)와 뒤집기, editor-compare GL 경로(7930), 렌더 스레드 증거 캡처(6903)를 백버퍼 리드백으로 바꾼다. 스크립트는 두 백엔드에 같은 `--capture`를 넘긴다.
- [ ] **Step 4: 확인.** `RunRHICubeComparison.ps1`, `RunRHIEditorComparison.ps1`, `RunRHIEditorResizeSmoke.ps1`(뷰포트 ShaderRead·descriptor 수명 그대로), 이어서 전체 `RunVulkanSmoke.ps1` 종료 0, sync validation 0. 캡처 PNG 하나씩(GL·NVIDIA·AMD 에디터)을 증거로 남기고 지휘자가 직접 본다.
- [ ] **Step 5:** 문서(`vulkan-notes.md` V7 절, `CLAUDE.md` 백엔드 문단의 리드백·캡처 문장) 갱신. 보고서(커밋은 지휘자).

## 묶음·병렬

- 묶음 A = Task 1. 묶음 B = Task 2 + Task 3. 정식 검수는 묶음 끝마다(Neon), PR 없음.
- Task 2와 3은 `Test/main.cpp`·장치 파일을 같이 고치므로 순서대로(2 → 3) 한다. Task 1은 B+C(V6) 검수 수정이 커밋된 뒤 시작한다(`FVulkanDevice.cpp` 충돌 방지).
