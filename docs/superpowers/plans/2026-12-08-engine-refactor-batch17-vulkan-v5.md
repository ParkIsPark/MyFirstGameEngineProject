# 17묶음: Vulkan V5 (에디터 ImGui를 Vulkan으로) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `--rhi=vulkan`으로 띄운 에디터가 GL 에디터와 같이 동작한다. 패널, 뷰포트 장면, 기즈모, 도킹, 창·뷰포트 크기 변경, 최소화가 모두 되어야 하고, 렌더 스레드 On/Off와 두 GPU에서 validation 경고가 0이어야 한다.

**Architecture:**
- ImGui 렌더러를 `imgui_impl_opengl3`와 `imgui_impl_vulkan`(저장소와 같은 1.91.5-docking 판) 중에서 백엔드에 맞게 고른다.
- Vulkan에서 ImGui는 스왑체인 이미지(`BackbufferTexture()`)에 그리는 마지막 RHI 패스다. dynamic rendering을 쓰고, 프레임 커맨드 버퍼를 넘겨받아 기록한다.
- 에디터 뷰포트는 V4의 `FSceneRenderer`(Engine 소유 장치)로 RHI 텍스처에 그리고, 그 텍스처를 `ShaderRead`로 둔다. ImGui에는 `GetUITextureHandle`이 돌려주는 descriptor set으로 넘긴다.

**Tech Stack:** C++17 Win32, Vulkan 1.3(dynamic rendering, sync2), Dear ImGui 1.91.5-docking(`imgui_impl_glfw`·`imgui_impl_opengl3`·`imgui_impl_vulkan`), OpenGL 3.3/4.3.

**Spec:** `docs/superpowers/specs/engine-refactor/10-vulkan-migration.md`(V5 행, "ImGui 백엔드 (V5)", 검증 기준·기준 장면 10), `07-rhi.md`("뷰포트", ③-8 UV 규약), `11-editor-ui.md`.

## Global Constraints

- Win32 32비트 고정이다. 새 헤더·소스는 6개 프로젝트·필터 파일(루트 Engine, Test, Template의 `.vcxproj`/`.filters`)에 모두 등록한다. 직렬 MSBuild(`/FS`, `/m:1 /nr:false`)를 쓴다.
- 기본 백엔드는 GL이다. GL 에디터·게임 화면과 카운터 계약(루트 `CLAUDE.md`)은 바이트 단위로 바뀌지 않는다. Vulkan SDK가 없어도 GL 빌드는 성공해야 한다(새 번역 단위가 Vulkan 헤더를 쓰면, V1~V4가 이미 쓰는 방식을 그대로 따른다).
- ImGui 백엔드는 `.superpowers/sdd/2026-12-07-engine-refactor-batch4/downloads/imgui-docking/imgui-1.91.5-docking/backends/imgui_impl_vulkan.{h,cpp}`를 쓴다. 이 다운로드의 `imgui_impl_glfw.cpp` 해시가 저장소 사본과 같다. 이 파일은 고치지 않고 그대로 가져온다(사용하는 정의는 프로젝트 설정으로 준다). 라이선스와 출처는 유지한다.
- RT off 계약은 유지한다. Vulkan 에디터에서 레이 효과는 V6 전까지 꺼져 있고, 진단을 한 번 남긴다.
- validation 경고는 0이어야 하고, 게이트는 레이어 활성을 강제한다(V3·V4 게이트와 같은 방식).
- 통계용 리드백은 금지한다.

## Rulings

1. **ImGui 백엔드 선택**:
   - `FUIApplication`이 Engine의 RHI 종류를 보고 OpenGL3 또는 Vulkan 렌더러를 고른다. `imgui_impl_glfw`는 GL이면 `InitForOpenGL`, Vulkan이면 `InitForVulkan`으로 초기화한다.
   - ImGui의 Vulkan 연결 코드는 새 파일 `Engine/Editor/FImGuiVulkanRenderer.{h,cpp}`에 둔다. `FVulkanDevice.cpp`에는 넣지 않는다.
   - multi-viewport(`ImGuiConfigFlags_ViewportsEnable`)는 쓰지 않는다. 지금 GL에서도 꺼져 있고, 켜면 백엔드가 스왑체인을 따로 만든다.
2. **ImGui 패스**:
   - Vulkan에서 ImGui는 프레임의 마지막 패스로 `BackbufferTexture()`에 LOAD로 그린다.
   - 프레임 커맨드 버퍼는 `FVulkanDevice`의 좁은 접근자(현재 프레임 커맨드 버퍼, 렌더 패스 밖임을 보장)로 넘겨받는다. 기록이 끝나면 RHI 커맨드 리스트가 캐시한 파이프라인·디스크립터 상태를 무효화한다.
   - ImGui는 자기 descriptor pool을 쓴다(`FREE_DESCRIPTOR_SET_BIT`, 슬롯 풀과 분리). 백엔드의 `MinImageCount`/`ImageCount`는 실제 스왑체인과 frames in flight(2)를 만족해야 한다.
   - 글꼴 아틀라스 업로드는 장치 스레드에서 한다.
3. **텍스처 핸들**:
   - Vulkan의 `GetUITextureHandle(FRHITexture&)`는 `ImGui_ImplVulkan_AddTexture`로 만든 descriptor set 값(64비트)이다.
   - 등록은 렌더 타깃을 만들거나 다시 만들 때 장치 스레드에서 하고, 값은 텍스처에 캐시한다. 게임 스레드는 캐시된 값만 읽는다.
   - 이전 set은 프레임 슬롯 serial이 지난 뒤 `RemoveTexture`로 해제한다. 복사된 draw data가 아직 참조할 수 있기 때문이다.
   - `ImTextureID`는 1.91.5 기본값인 `ImU64`다. `EditorEngine.cpp:1264`의 `(intptr_t)` 캐스트(Win32에서 32비트로 잘림)는 없앤다.
4. **UV**: `ImGui::Image`의 UV는 RHI가 준다(`FRHIDevice::UITextureUV()` → `{uv0, uv1}`). GL은 지금 값 `(0,1)-(1,0)` 그대로이고, Vulkan은 렌더 타깃 방향에 맞춘 값이다.
5. **뷰포트 타깃**:
   - `FRenderTarget::TextureViewport`는 장치를 받는다. `FRenderTarget.cpp:27`처럼 자기 `FOpenGLDevice`를 만들지 않는다.
   - 뷰포트 색 텍스처의 RDG 최종 접근은 `ShaderRead`다.
6. **에디터 전용 동작**:
   - Vulkan에서는 Developer Settings override(레거시 GL 실행기)와 RT를 끄고, 이유를 진단으로 남긴다.
   - `Play (Window)`는 현재 실제로 쓰는 `--rhi`를 자식 프로세스에 넘긴다.
   - 최소화 중에도 ImGui의 NewFrame/Render 짝이 맞아야 한다. 그리지 않은 프레임의 draw data는 버린다.
7. **Vulkan 사용 불가 이유를 값으로 돌려준다**(16묶음 SKIP 분류를 세 번 고친 근본 원인 정리):
   - `FVulkanDevice::Initialize`가 `EVulkanInitResult { Ok, Unavailable /*로더·드라이버·확장 없음, GPU 0*/, RequestedDeviceNotFound, Failed }`를 돌려준다.
   - Engine과 테스트의 SKIP 판단은 메시지 문자열이 아니라 이 값으로 한다.
   - 16묶음 B 수정 3(공용 SKIP 헬퍼, G-buffer 비교 SKIP)은 이 묶음 A의 정식 검수에 넣는다.
8. **기준 장면 10의 범위**: 게임 UI(08)는 아직 구현되지 않았으므로 범위 밖이다. 에디터 ImGui 화면만 본다.
9. **에디터 화면 비교 기준은 미리 정하지 않는다**(16묶음 Ruling 9의 교훈):
   - 뷰포트 영역은 장면 기준(평균 0.05/255, 8/255 초과 0.1%)을 쓴다.
   - UI 영역은 먼저 GL과 Vulkan의 차이를 재고, 그 수치로 지휘자가 기준을 정한다.

## Review Focus

1. **뷰포트 패널 크기 변경(렌더 스레드 On)**:
   - 이전 descriptor set이 해제된 뒤에 복사된 draw data가 그 set을 쓰면 안 된다(validation 0).
   - 연속 리사이즈 10회 뒤에도 set 누수가 없어야 한다(등록·해제 카운트가 같음). → Task 3.
2. **창 크기 변경과 최소화·복원**: ImGui 프레임 짝, 스왑체인 재생성, 장면 타깃 재생성. → Task 2, Task 3.
3. **렌더 스레드 On/Off와 두 GPU**: 같은 에디터 화면이 나와야 한다. → Task 3 매트릭스.
4. **Developer override를 켠 설정, RT를 켠 월드를 Vulkan 에디터로 열 때**: 크래시 없이 진단을 남기고 공용 경로로 그린다. → Task 2.
5. **Vulkan을 쓸 수 없는 환경**: 에디터는 GL로 되돌아가고, 게이트는 SKIP하며 이유를 값으로 남긴다. → Task 2.

---

## 묶음과 담당

| 묶음 | 태스크 | 담당 | 병렬 |
|---|---|---|---|
| A | Task 1 ImGui Vulkan 렌더러 | W-R | Task 2와 병렬 |
| A | Task 2 에디터 Vulkan 루프·뷰포트·Vulkan 초기화 이유 | W-U2 | Task 1과 병렬 |
| B | Task 3 에디터 Vulkan 게이트·문서 | W-U2 | 단독 |

파일 경계:
- **Task 1(W-R)**:
  - `Engine/Editor/External/imgui/backends/imgui_impl_vulkan.{h,cpp}`(새로 가져옴), `Engine/Editor/FImGuiVulkanRenderer.{h,cpp}`(새 파일), `Engine/Editor/FUIApplication.{h,cpp}`.
  - `FVulkanDevice.{h,cpp}` 중 프레임 커맨드 버퍼 접근자와 `GetUITextureHandle`·`UITextureUV`의 Vulkan 구현만.
  - 6개 프로젝트·필터 파일 전부. 새 파일 등록은 W-R 한 사람만 한다.
- **Task 2(W-U2)**:
  - `Engine/Framework/{Engine,FEngineLoop,EditorEngine 연결부}`, `Engine/Editor/EditorEngine.{h,cpp}`, `Engine/Render/FRenderTarget.*`, `FSceneRenderer.*`, `Engine/RHI/FRHIDevice.h`(`UITextureUV` 선언과 GL 기본 구현).
  - `FVulkanDevice.{h,cpp}` 중 `Initialize`의 결과 값만. `Test/main.cpp`의 SKIP 헬퍼, `Test/RunRHI*.ps1`.
- 같은 파일 `FVulkanDevice.cpp`는 서로 다른 함수만 고친다. 고치기 직전에 다시 읽는다.

모든 brief에 넣는 진행 규칙: 한 차례에 "단계 하나 완료 → 빌드 → 그 단계의 selftest"까지 하고 멈추며, 단계마다 보고 파일을 저장한다.

---

### Task 1: ImGui Vulkan 렌더러 (묶음 A, W-R)

**Interfaces:**
- Produces:
  - `class FImGuiVulkanRenderer { bool Init(FVulkanDevice&, std::string& diag); void Shutdown(); void NewFrame(); bool Render(ImDrawData*, FVulkanDevice&); std::uint64_t RegisterTexture(FRHITexture&); void ReleaseTexture(std::uint64_t, std::uint64_t retireSerial); }`
  - `FUIApplication`은 백엔드에 따라 렌더러를 고르고, 지금의 `DrawUI` 경로(렌더 스레드 On이면 draw data를 복사해서 넘김)는 그대로 둔다.
  - `FVulkanDevice`: `VkCommandBuffer CurrentFrameCommandBuffer()`(활성 프레임이고 렌더 패스 밖), `void InvalidateCachedCommandState()`, `GetUITextureHandle`(set을 캐시하고, 새로 만들면 이전 set을 serial 지연 해제), `UITextureUV()`.
- [ ] **Step 1**: `imgui_impl_vulkan`(1.91.5-docking)을 가져와 6개 프로젝트에 등록한다. SDK 없는 GL 빌드와 Vulkan 빌드가 둘 다 성공해야 한다.
- [ ] **Step 2**: `FImGuiVulkanRenderer`를 만든다(Ruling 2). 초기화 정보는 dynamic rendering과 스왑체인 색 포맷 `BGRA8 UNORM`이다. 글꼴은 장치 스레드에서 올린다. 스왑체인을 다시 만들면 `ImGui_ImplVulkan_SetMinImageCount`를 갱신한다.
- [ ] **Step 3**: `FUIApplication`의 백엔드를 분기한다(Ruling 1). 텍스처 등록·해제를 구현한다(Ruling 3).
- [ ] **Step 4: 확인**(build·screen 잠금):
  - 빌드한다.
  - `VulkanRHITest`에 검사 하나를 추가한다. 텍스처 하나를 등록하고, ImGui draw list로 그 텍스처를 그리고, 스왑체인 대신 오프스크린 타깃(같은 BGRA8 포맷)을 리드백해 색을 확인하고, 해제한다(validation 0).
  - GL `--hw-raster-selftest`와 GL 에디터 스크린샷 한 장으로 GL 경로가 바뀌지 않았는지 본다.
- [ ] **Step 5**: 보고는 `task-1-report.md`에 쓴다. 커밋하지 않는다.

### Task 2: 에디터 Vulkan 루프·뷰포트·Vulkan 초기화 이유 (묶음 A, W-U2)

**Interfaces:**
- Consumes: Task 1의 `FUIApplication` 렌더 진입점(Vulkan이면 현재 프레임에 기록).
- Produces:
  - Vulkan 에디터 프레임 순서: `BeginFrame` → 뷰포트 장면(`FSceneRenderer`, `viewportTarget_`) → UI 빌드·ImGui 패스 → `PresentRendered`.
  - `FRenderTarget::TextureViewport(FRHIDevice&, w, h, generation)`.
  - `FRHIDevice::UITextureUV()`의 선언과 GL 구현.
  - `EVulkanInitResult`.
- [ ] **Step 1**: `FRenderTarget::TextureViewport`가 장치를 받게 하고(Ruling 5), GL 쪽을 바이트 동일하게 유지한다. → 빌드 → GL `--hw-raster-selftest`, GL 에디터 스크린샷.
- [ ] **Step 2**: Vulkan 에디터 루프를 만든다. 지우기만 하던 동작을 없애고, 프레임 순서·`ShaderRead` 최종 접근·UV·캐스트 수정(Ruling 3·4)·최소화 시 프레임 짝(Ruling 6)을 넣는다. Task 1이 아직이면 ImGui 호출 자리만 두고, 뷰포트 장면을 `--vk-capture`로 확인한다.
- [ ] **Step 3**: 에디터 전용 동작(Ruling 6)을 넣는다. override와 RT는 진단을 남기고 끄며, `Play (Window)`에 `--rhi`를 넘긴다.
- [ ] **Step 4**: `EVulkanInitResult`를 넣고, Engine 폴백과 테스트 SKIP을 이 값으로 바꾼다(Ruling 7). 확인할 경우는 드라이버 없음(`VK_DRIVER_FILES`)이면 SKIP, 요청 GPU 없음이면 SKIP, 정상이면 통과다.
- [ ] **Step 5: 확인**(Task 1을 합친 뒤에도 할 수 있으면 한다):
  - 빌드한다.
  - `bin/Test.exe --rhi=vulkan`으로 에디터를 띄워 `--vk-capture`로 캡처하고 직접 본다. 패널, 뷰포트 장면, 기즈모가 보여야 한다.
  - `RunVulkanSmoke.ps1`을 돌린다.
  - GL 18장 바이트 비교를 한다.
- [ ] **Step 6**: 보고는 `task-2-report.md`에 쓴다. 커밋하지 않는다.

### Task 3: 에디터 Vulkan 게이트·문서 (묶음 B, W-U2)

- [ ] **Step 1: 에디터 비교 모드** `Test.exe --rhi=<gl|vulkan> --editor-compare --thread=<0|1> --output-dir=<dir>`
  - 코드로 만든 월드(장면 2·6 수준)와 고정 카메라, 고정 창 크기(1280×800 요청, 실제 프레임버퍼 크기는 기록)를 쓴다.
  - 고정 패널 레이아웃(레이아웃 ini를 쓰지 않음)과 선택된 액터 하나(기즈모 표시)를 둔다.
  - 3프레임 뒤의 전체 창을 `editor.png`/`editor.bin`으로 쓰고, 뷰포트 영역의 사각형을 함께 기록한다.
- [ ] **Step 2: 스크립트** `Test/RunRHIEditorComparison.ps1`
  - 구조는 V4 게이트와 같다: 레이어를 강제하고, 요청 GPU별로 `EVulkanInitResult`에 따라 SKIP하고, 음성 대조를 둔다.
  - 뷰포트 영역은 장면 기준으로 비교한다.
  - UI 영역은 먼저 수치만 출력한다(Ruling 9). 지휘자가 그 수치로 기준을 정한 뒤 스크립트에 넣는다.
  - `RunVulkanSmoke.ps1`에서 호출한다.
- [ ] **Step 3: 리사이즈·최소화 스모크**(Review Focus 1·2):
  - Vulkan 에디터, 렌더 스레드 On, 두 GPU에서 돌린다.
  - 뷰포트 패널 크기를 코드로 10번 바꾸고, 창 크기 변경 1회와 최소화·복원 1회를 넣는다.
  - validation 0, descriptor set 등록·해제 수 일치, 마지막 캡처를 직접 본다.
- [ ] **Step 4**: `docs/rendering/vulkan-notes.md`와 루트 `CLAUDE.md`의 Vulkan 문단을 V5 상태로 고친다(에디터가 Vulkan으로 뜬다는 것, 게임 UI(08)는 아직 없다는 것).
- [ ] **Step 5**: 보고는 `task-3-report.md`에 쓴다.

### 합친 뒤 확인 (지휘자)

- 빌드, 독립 테스트 전체, ScriptPackaging, `RunVulkanSmoke.ps1`(V2~V5 게이트), GL 18장 바이트 비교를 한다.
- GL·NVIDIA·AMD 에디터 캡처를 나란히 놓고 직접 본다. 커밋은 경로를 지정해서 한다.
