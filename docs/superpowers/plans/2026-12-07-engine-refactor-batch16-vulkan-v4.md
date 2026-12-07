# 16묶음: Vulkan V4 (RDG 배리어·전체 패스·게임 창) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** RT off 일반 렌더링의 모든 패스를 Vulkan에서 돌린다. 대상은 섀도 큐브, 지연 라이팅, 합성, 표시, Forward 배경과 BasePass다. 기준 장면 1~8의 최종 이미지가 GL과 같아야 하고, 게임 창(`--game`)이 Vulkan으로 장면을 그려야 한다.

**Architecture:**
1. 남은 GL 전용 패스 코드를 RHI 뒤로 옮긴다. 대상은 `URasterLightingPass`, `UHybridPresentationPass`, `FRenderTarget`의 FBO·텍스처·상태와, 패스마다 따로 만드는 `FOpenGLDevice`다. 이 단계에서 GL 화면은 바이트 단위로 같아야 한다.
2. 이와 병렬로 RDG가 계산해 둔 접근 전이를 RHI 배리어로 내보낸다. Vulkan에는 큐브 텍스처와 섀도 경로를 넣는다.
3. 남은 셰이더를 Vulkan으로 옮기고, 실제 루프(게임 창)를 Vulkan 장면 렌더러에 연결한다.
4. 최종 이미지 비교 게이트를 만든다.

**Tech Stack:** C++17 Win32, Vulkan 1.3(dynamic rendering, sync2), glslc + 단계별 set 리매퍼, OpenGL 3.3/4.3.

**Spec:** `docs/superpowers/specs/engine-refactor/10-vulkan-migration.md`(V4 행, 텍스처 포맷 표, 검증 기준과 기준 장면 목록), `07-rhi.md` ③, `06-render-graph.md`.

## Global Constraints

- Win32 32비트 고정이다. 새 헤더·소스는 6개 프로젝트·필터 파일에 모두 등록한다.
- 빌드는 직렬 MSBuild(`/FS`, `/m:1 /nr:false`)로 한다.
- 기본 백엔드는 GL이다. GL 화면과 카운터 계약(루트 `CLAUDE.md`)은 바이트 단위로 바뀌지 않는다.
- RT off 계약을 유지한다. 레이 백엔드의 초기화·할당·업로드·드로우·디스패치·동기화는 없어야 한다.
- descriptor set은 단계별(VS 0, GS 2, FS 1)로 두고, 소스에는 set·binding을 적지 않는다. 슬롯 풀·UBO 링을 쓴다(15묶음).
- 포맷 표(10):
  - HDR 환경맵 `RGB16F`는 Vulkan에서 `R16G16B16A16_SFLOAT`로 올린다.
  - 깊이는 `D32_SFLOAT`이다.
  - 스왑체인은 `B8G8R8A8_SRGB`를 우선한다. 단, 표시 셰이더가 sRGB를 직접 적용하면 `_UNORM`으로 GL 기본 프레임버퍼와 같은 밝기를 맞춘다.
- 모든 Vulkan 확인에서 validation 경고가 0이어야 하고, 게이트는 레이어 활성을 강제한다(15묶음 게이트와 같은 방식).
- 비교 게이트 기준:
  - float 출력은 채널별 평균 절대 차이 0.05/255 이하, 8/255 초과 픽셀 0.1% 이하.
  - 정수 ID는 Ruling 9(15묶음)를 따른다.
- 통계용 리드백은 금지한다. 비교용 `DebugReadbackTexture`만 쓴다.

## Rulings

1. **V4 최종 이미지 비교 대상**: 표시(Present) 직전의 LDR 결과, 즉 노출·ACES·sRGB를 적용한 뒤의 값이다. 오프스크린 타깃에 그려 `DebugReadbackTexture`로 읽는다. 스왑체인 자체는 비교하지 않는다(V7 리드백 범위). 기준 장면은 10 목록의 1~8이고, 9(RT)는 V6, 10(UI)은 V5다.
2. **배리어 방식**: RDG `Compile()`이 이미 계산하는 텍스처별 이전 접근을 실행 중에 쓴다. 패스를 실행하기 직전에 `FRHICommandList::Transition(FRHITexture&, ERHIAccess before, ERHIAccess after)`를 부른다.
   - `ERHIAccess`는 `RenderTarget`, `DepthWrite`, `DepthRead`, `ShaderRead`, `TransferSrc`, `TransferDst`, `Present`, `Undefined`다.
   - GL 구현은 아무것도 하지 않는다.
   - Vulkan 구현은 sync2 이미지 배리어다. 15묶음의 텍스처별 레이아웃 추적은 RDG 밖 자원(외부 텍스처, 업로드)의 안전망으로 남긴다. RDG가 다루는 자원은 RDG가 넣는 배리어가 우선한다.
   - 버퍼는 RDG가 다루지 않으므로 이번 범위가 아니다.
3. **표시 패스**: 지금의 `Present`는 셰이더 맵 밖의 GL 프로그램이다. 이것을 셰이더 맵의 `FPresentShader`로 옮기고 RHI로 그린다. 대상은 RHI 텍스처다.
   - GL: 기본 프레임버퍼 또는 뷰포트 타깃.
   - Vulkan: 스왑체인 이미지 또는 비교용 오프스크린.
   - 스왑체인 이미지는 `FRHIDevice::BackbufferTexture()`(현재 프레임의 스왑체인 이미지를 감싼 `FRHITexture*`, Vulkan 전용, GL은 nullptr)로 얻는다.
4. **HDR 환경맵**은 RHI `CreateTexture`(`RGB16F`, REPEAT/CLAMP, Linear)로 올린다. `FPixelUnpackGuard`는 GL 장치 안으로 들어간다. 레거시 `USkyHDRI`(Deprecated 경로)는 건드리지 않는다.
5. **패스별 `FOpenGLDevice` 생성 제거**: `URasterLightingPass`와 `UHybridPresentationPass`는 렌더러의 `FRHIDevice&`를 받는다.
6. **에디터는 V5**: V4에서 Vulkan 실제 루프는 게임 창(`--game`, Template의 Game 구성)만 다룬다. 에디터를 Vulkan으로 띄우면 지금처럼 지우기만 한다.
7. **동기 텍스처 업로드 정리(15묶음 이월)**: 활성 프레임이면 프레임 커맨드 버퍼에 기록하고 staging을 슬롯 serial로 해제한다. 프레임 밖(초기화)에서는 지금의 즉시 제출을 유지한다.
8. **VMA는 계속 미룬다**: 기준 장면 1~8의 자원 수(대략 수십 개)는 `maxMemoryAllocationCount`(보통 4096)보다 훨씬 작다. 필요해지는 시점은 V6 레이 버퍼다.
9. **(실행 중 추가) 필터된 float 환경맵 장면의 평균 기준**: 장면 7에서 AMD만 채널 평균 차이가 약 0.1/255로 0.05/255를 넘었다(8/255 초과 픽셀은 0). 분리 실험 결과, textureLod 0으로 고정하면 AMD 결과가 바뀌지 않았다. 같은 수동 선형 보간을 쓰면 두 GPU는 서로 기준 안에 들어왔다. 따라서 원인은 하드웨어 선형 필터 구현의 반올림 차이다. 두 GPU 모두 `subTexelPrecisionBits=8`을 보고하고 최대 차이는 1/255(1 LSB)이므로, 이 차이는 명세가 허용하는 범위 안이다. 결정은 다음과 같다.
   - GL은 바꾸지 않는다(바이트 동일 계약).
   - 필터된 float 환경맵을 샘플하는 장면에만 평균 기준을 0.25/255로 둔다.
   - 8/255 초과 픽셀 0.1% 이하 기준과 음성 대조는 그대로 둔다.
   - 잘못된 판정이었다면, 실제 셰이더 결함이 평균 0.25/255 아래에 숨을 수 있다. 다만 8/255 초과 픽셀 기준이 큰 결함은 여전히 잡는다.

## Review Focus

1. **창 크기 변경과 최소화**(게임 창, Vulkan): 스왑체인과 장면 타깃을 다시 만들고, 이전 자원은 지연 해제한다. validation 0. → Task 4.
2. **라이트가 0개이거나, 섀도를 만드는 라이트가 없는 장면**: 섀도 큐브가 없어도 라이팅 셰이더의 `uShadowCube` descriptor가 유효해야 한다(기본 1×1 큐브). → Task 2, Task 4의 장면 6 변형.
3. **HDR 파일이 없거나 깨진 경우**: 기본 하늘색으로 계속 그리고 진단을 남긴다. 두 백엔드가 같아야 한다. → Task 1, Task 4.
4. **렌더 스레드 On/Off와 두 GPU**에서 최종 이미지가 같아야 한다. → Task 4 매트릭스.
5. **Forward 모드(Flat/Gouraud)와 DepthView**: Vulkan에서도 GL과 같은 패스 순서여야 한다. → Task 4 장면 4.

---

## 묶음과 담당

| 묶음 | 태스크 | 담당 | 병렬 |
|---|---|---|---|
| A | Task 1 남은 패스의 GL 분리 | W-U | Task 2와 병렬 |
| A | Task 2 RDG 배리어, Vulkan 큐브·섀도, 업로드 정리 | W-R | Task 1과 병렬 |
| B | Task 3 남은 셰이더의 Vulkan 이전 | W-R | Task 4와 병렬 |
| B | Task 4 게임 창 연결, 최종 이미지 게이트 | W-U | Task 3과 병렬. 실행 확인은 합친 뒤 |

검수는 묶음 A가 끝날 때와 묶음 B가 끝날 때 한다. 15묶음 B 수정 3(게이트의 요청 GPU별 SKIP)은 묶음 A 검수에 넣는다.

파일 경계:
- Task 1(W-U): `Engine/Render/URasterLightingPass.*`, `UHybridPresentationPass.*`, `FRenderTarget.*`, `FSceneRenderer.*`, `Engine/RHI/OpenGL/*`, `Engine/Render/Shaders/FShaderType.*`(새 `FPresentShader`), `Shaders`의 GL 헤더, `Engine/Editor/EditorEngine.cpp`(ImGui 텍스처 핸들 조회만), `Engine/Framework/GameEngine.cpp`.
- Task 2(W-R): `Engine/Render/RDG/*`, `Engine/RHI/FRHICommandList.h`(`Transition` 추가), `Engine/RHI/RHIDefinitions.h`(`ERHIAccess`), `Engine/RHI/Vulkan/*`, `UHardwareRasterizer.cpp`의 `RenderPointShadow`.
- 두 사람이 모두 닿는 `FOpenGLCommandList`는 W-R이 `Transition` no-op 한 줄만 추가하고, 나머지는 W-U가 맡는다.

---

### Task 1: 남은 패스의 GL 분리 (묶음 A, W-U)

**Interfaces:**
- Produces:
  - `URasterLightingPass`와 `UHybridPresentationPass`는 렌더러의 `FRHIDevice&`를 받고 RHI 텍스처만 쓴다. GL FBO 이름과 `FOpenGLExternalTexture`는 패스 코드에서 사라진다.
  - `FPresentShader`(GLSL 330 GL 헤더, `HybridPresentationShaders.h`의 표시 셰이더를 옮김. 필드 `uHDRInput`, `uExposureEV`, `uDepthView`)와 `FRHIDevice::BackbufferTexture()`.
  - `FRenderTarget`은 색·깊이 `FRHITexture*`를 노출하고, GL FBO는 장치 캐시를 쓴다. 에디터의 `ImGui::Image`는 `FRHIDevice::GetUITextureHandle(FRHITexture&) -> std::uint64_t`(GL은 텍스처 이름, Vulkan은 V5)로 얻는다.
- [ ] **Step 1**: `URasterLightingPass`의 텍스처·FBO·HDR 업로드를 RHI로 옮긴다(Ruling 4·5). 출력은 RDG의 렌더 패스 첨부다(`pass.framebuffer` 사용 제거).
- [ ] **Step 2**: `UHybridPresentationPass`
  - `CompositeHDR`의 첨부·입력을 RHI로 옮긴다.
  - `Present`는 셰이더 맵의 `FPresentShader`로 그린다(Ruling 3). `FStateGuard`의 GL 상태 저장·복원은 GL 장치 안으로 옮기거나, 필요 없음을 확인하고 지운다.
  - HDR 씬 컬러는 RHI 텍스처로 만든다.
- [ ] **Step 3**: `FRenderTarget`과 `FSceneRenderer`
  - `RequiresOpenGLTargetBinding`, `target.Begin/End`, 외부 GL 텍스처 래핑(`:267-333` 근처)을 RHI 외부 텍스처 등록으로 바꾼다.
  - 레이 효과 객체를 생성하는 코드(`:448-452`)는 그대로 둔다(RT off 계약상 생성만 하고 쓰지 않음).
- [ ] **Step 4: 확인** (`build`·`screen` 잠금)
  - 빌드한다.
  - 독립 테스트 전체와 ScriptPackaging을 돌린다.
  - `--hw-raster-selftest`, `--raster-lighting-selftest`, `--ray-effects-selftest`, `--render-performance-selftest`, `--render-thread-selftest`를 돌린다.
  - 15묶음과 같은 GL 9장면 × 스레드 On/Off 캡처가 15묶음 커밋(`85bc29f`) 결과와 바이트 차이 0이어야 한다.
  - 에디터 뷰포트 스크린샷 한 장을 직접 본다.
  - 실제 GL 이름의 생성·삭제 계측이 변경 전과 같은 의미인지 확인한다.
- [ ] **Step 5**: 보고는 `task-1-report.md`에 쓴다. 커밋하지 않는다.

### Task 2: RDG 배리어, Vulkan 큐브·섀도, 업로드 정리 (묶음 A, W-R)

**Interfaces:**
- Produces:
  - `enum class ERHIAccess`
  - `virtual void FRHICommandList::Transition(FRHITexture&, ERHIAccess before, ERHIAccess after) = 0;`
  - RDG 실행은 각 패스 직전에 그 패스의 접근으로 `Transition`을 부른다. 외부 등록 자원의 초기 접근과 최종 접근은 등록할 때 지정한다(`RegisterExternalTexture(..., ERHIAccess initial, ERHIAccess final)`).
- [ ] **Step 1**: RDG
  - `Compile()`의 전이 표를 실행용으로 저장한다.
  - `ERDGAccess`(Read/Write/DepthRead/DepthWrite)를 `ERHIAccess`로 대응시킨다.
  - 마지막 사용 뒤에는 외부 자원의 최종 접근으로 전이한다.
  - 기존 RDG 테스트(`RenderGraphTest`)에 전이 순서를 단언하는 검사를 추가한다. 테스트 대역 커맨드 리스트가 호출을 기록하게 한다.
- [ ] **Step 2**: Vulkan `Transition`은 sync2 `vkCmdPipelineBarrier2`로 구현한다. 접근별로 stage, access, layout을 대응시키는 표를 하나 둔다. 렌더 패스 안에서 호출되면 패스를 끝냈다가 다시 시작하지 말고 진단하고 실패한다(RDG는 패스 사이에서만 부른다).
- [ ] **Step 3**: 큐브 텍스처
  - Vulkan에서 `cube=true`를 지원한다(6 layer, `CUBE_COMPATIBLE`, 큐브 뷰와 면별 2D 뷰).
  - `FRHIDepthAttachment::cubeFace`로 면 하나에 렌더링한다.
  - 기본 1×1 깊이 큐브를 장치가 소유한다(Review Focus 2).
- [ ] **Step 4**: `FPointShadowShader`의 Vulkan SPIR-V(`Shaders/Vulkan/PointShadow.vert.glsl`)를 만들고, `shaderName`을 지정하고, `RenderPointShadow`의 Vulkan 생략(`SkipVulkanUnsupported`)을 해제한다.
- [ ] **Step 5**: 동기 텍스처 업로드를 정리한다(Ruling 7).
- [ ] **Step 6: 확인** (잠금)
  - 빌드한다.
  - `RenderGraphTest`, `VulkanRHITest`를 돌린다. `VulkanRHITest`에 두 경우를 추가한다.
    - 큐브 6면 깊이 렌더 → 리드백 → 면별 값 확인
    - 프레임 안에서 텍스처를 업로드한 뒤 같은 프레임에 샘플
  - `RunVulkanSmoke.ps1`(15묶음 G-buffer 게이트 포함)을 돌린다.
  - GL 게이트 `--hw-raster-selftest`와 `--render-performance-selftest`를 돌린다(`Transition` no-op 확인).
- [ ] **Step 7**: 보고는 `task-2-report.md`에 쓴다. 커밋하지 않는다.

### Task 3: 남은 셰이더의 Vulkan 이전 (묶음 B, W-R)

**Files:** `Shaders/Vulkan/`에 다음 SPIR-V 소스를 만든다. `RasterLighting.vert/.frag`, `Composite.vert/.frag`(퍼뮤테이션 `GI_ON` 0/1), `Present.vert/.frag`, `HardwareForward.frag`(VS·GS는 HardwareRaster를 재사용), `ForwardBackground.vert/.frag`. 그리고 `manifest.json`에 등록하고, `FShaderType.cpp`에서 각 타입에 `shaderName`을 지정한다.

- [ ] **Step 1**: GL 소스와 같은 계산으로 옮긴다(15묶음 Ruling 2: 단계별 블록, 멤버 이름은 GL 이름과 같게, `bool`은 `int`).
  - `samplerCube uShadowCube`와 `usampler2D uIdentity`를 포함한다.
  - `uIdentity`는 셰이더가 쓰지 않으므로 반사에서 빠진다. 이 경우 `BuildShaderParameterLayout`은 "셰이더에 없는 필드는 무시"로 처리한다. 지금 정책은 오류이므로, 반사에서 제거된 미사용 필드만 무시하도록 바꾸고 진단을 한 번 남긴다.
- [ ] **Step 2**: 이름 대응 검사(`VulkanShaderReflectionTest`)를 새 셰이더 전부로 넓힌다.
- [ ] **Step 3**: `UHardwareRasterizer`의 forward 생략을 해제한다. 셰이더 맵의 Vulkan 가용성 규칙은 15묶음 그대로다.
- [ ] **Step 4: 확인**: 빌드, `VulkanShaderReflectionTest`, `VulkanRHITest`. 전체 장면 실행은 Task 4 게이트로 확인한다.
- [ ] **Step 5**: 보고는 `task-3-report.md`에 쓴다.

### Task 4: 게임 창 연결과 최종 이미지 게이트 (묶음 B, W-U)

- [ ] **Step 1: 실제 루프 연결**
  - Vulkan 백엔드에서 `FEngineLoop`와 `Engine`이 매 프레임 `BeginFrame` → `FSceneRenderer` 실행(Engine 소유 장치) → Present 패스가 스왑체인 이미지(`BackbufferTexture()`)에 그림 → 제출·표시 순서로 돌게 한다. 렌더 스레드 On/Off 계약을 지킨다.
  - 에디터는 지우기만 하는 지금 동작을 유지한다(Ruling 6). 게임 창(`--game`)만 장면을 그린다.
  - 크기 변경과 최소화 때 장면 타깃도 다시 만든다(Review Focus 1).
- [ ] **Step 2: 비교 모드** `Test.exe --rhi=<gl|vulkan> --rhi-final-compare --scene=<1..8> --thread=<0|1> --output-dir=<dir>`
  - 장면을 코드로 구성하고 320×240으로 그린다. Present 직전의 LDR 결과를 오프스크린으로 받아 `final.bin`과 `final.png`로 쓴다(Ruling 1).
  - 장면 구성:
    - 1~3: 15묶음 장면과 같다.
    - 4: Flat, Gouraud, Phong을 각각 그린다(세 하위 장면 4a/4b/4c).
    - 5: 체커 텍스처, UV 타일링, sRGB.
    - 6: 포인트 라이트 여러 개와 섀도. 변형 6b는 섀도 라이트가 없는 경우다.
    - 7: HDR 환경맵(`Test/Fixtures`의 작은 HDR. 없으면 테스트에서 생성). 변형 7b는 HDR 파일이 없는 경우다.
    - 8: 공유 큐브 1000개. 업로드 1회와 인스턴스 draw 1회를 단언한다.
- [ ] **Step 3: 스크립트** `Test/RunRHIFinalComparison.ps1`
  - 15묶음 게이트와 같은 구조를 쓴다: 레이어 강제, 요청 GPU별 SKIP, 첫 성공 GPU에서 레이어 음성 대조, 내부 픽셀 음성 대조.
  - 매트릭스는 장면 1~8(하위 장면 포함) × 스레드 0/1 × NVIDIA/AMD이고, 비교 기준은 Global Constraints를 따른다.
  - `RunVulkanSmoke.ps1`에서 호출한다.
- [ ] **Step 4: 게임 창 스모크**
  - `bin/Test.exe --rhi=vulkan --game <임시 월드>`(월드 파일은 커밋하지 않는다)를 120프레임 돌린 뒤 `--vk-capture`로 스왑체인을 캡처한다.
  - 같은 실행에서 크기 변경 1회와 최소화 1회를 일으키고 validation 0을 확인한다.
  - 캡처 PNG를 직접 본다.
- [ ] **Step 5**: `docs/rendering/vulkan-notes.md`와 루트 `CLAUDE.md`의 Vulkan 문단을 V4 상태로 고친다.
- [ ] **Step 6: 확인**: 이 태스크는 GL 쪽 비교 모드만 직접 돌린다. 전체 매트릭스와 게임 창 스모크는 Task 3을 합친 뒤 지휘자가 지정한 쪽이 돌린다.
- [ ] **Step 7**: 보고는 `task-4-report.md`에 쓴다.

### 합친 뒤 확인 (지휘자)

- 빌드, 독립 테스트 전체, ScriptPackaging, GL 게이트 전부, GL 9장면 바이트 차이 0.
- `RunVulkanSmoke.ps1`(G-buffer 게이트와 최종 이미지 게이트 포함), 게임 창 스모크.
- 장면 4~7의 GL/NVIDIA/AMD 최종 이미지를 나란히 놓고 직접 본다.
- 커밋은 경로를 지정해서 한다.
