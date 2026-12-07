# 15묶음: Vulkan V3 (리소스·디스크립터·실제 래스터 경로) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 실제 `UHardwareRasterizer`의 DepthPrePass와 BasePass(G-buffer)를 Vulkan RHI 위에서 돌린다. 그리고 기준 장면 1~3의 G-buffer와 깊이가 GL과 같음을 보인다.

**Architecture:** 먼저 렌더 경로에 박혀 있는 GL 전용 부분을 RHI 뒤로 옮긴다. 대상은 `FOpenGLDevice` 하드코딩, G-buffer FBO 이름, 메시 VAO와 GL 이름, `NativeHandle` 기반 식별이다. 이 단계에서 GL 화면은 그대로여야 한다. 그다음 Vulkan에 텍스처·샘플러, 단계별 descriptor set과 슬롯 UBO 링, 파라미터 레이아웃, 래스터 셰이더 SPIR-V를 넣는다. 끝으로 같은 장면을 두 백엔드로 그려 G-buffer 첨부를 비교하는 게이트를 만든다.

**Tech Stack:** C++17 Win32, Vulkan 1.3 (volk, dynamic rendering, sync2), glslc + `Scripts/RemapVulkanBindings.cpp`, OpenGL 3.3/4.3.

**Spec:** `docs/superpowers/specs/engine-refactor/10-vulkan-migration.md` (V3 행, 텍스처 포맷 표, 검증 기준), `docs/superpowers/specs/engine-refactor/07-rhi.md` ③-3 디스크립터·③-7 메시 GPU 자원.

## Global Constraints

- Win32 32비트 고정. 새 엔진 헤더·소스는 6개 프로젝트·필터 파일(루트 Engine, Test, Template의 `.vcxproj`/`.filters`)에 모두 등록한다.
- 직렬 MSBuild, `$env:_CL_='/FS'`, `/m:1 /nr:false`.
- 기본 백엔드는 OpenGL로 유지한다. GL 경로의 화면과 카운터 계약(루트 `CLAUDE.md`)은 바뀌지 않는다.
- descriptor set은 단계별이다(VS 0, FS 1, GS 2, CS 3). 셰이더 소스에는 set과 binding을 적지 않는다(14묶음 결정).
- 디스크립터: 슬롯(frames in flight 2)마다 풀 1개, 드로우마다 단계별 set 할당, 그 슬롯 펜스가 끝나면 풀 리셋. 상수는 슬롯마다 UBO 링 버퍼(07 ③-3).
- 텍스처 포맷 대응(10 표):
  - `SRGBA8` → `R8G8B8A8_SRGB`
  - `RGBA16F`/`RGBA32F` → `R16G16B16A16_SFLOAT`/`R32G32B32A32_SFLOAT`
  - `RGB16F` → `R16G16B16A16_SFLOAT`(4채널로 올림)
  - `Depth24` → `D32_SFLOAT`
  - `RG32UI` → `R32G32_UINT`
  - `RGB8` → `R8G8B8A8_UNORM`
- validation 경고 0이 모든 Vulkan 확인의 조건이다.
- 비교 게이트(10 검증 기준): 채널별 평균 절대 차이 0.05/255 이하, 8/255 초과 픽셀 0.1% 이하. 정수 첨부(RG32UI)는 완전 일치.
- "통계용 리드백 금지"를 유지한다. 이번 리드백은 비교 게이트 전용 동기 경로이며, V7에서 비동기 `ReadbackTexture`로 바뀐다.
- Unreal 소스 클론은 읽기 전용, 5.9만 본다.

## Rulings (계획 작성 시 결정)

1. **V3 "기준 장면 1~3이 GL과 같음"의 뜻**: 라이팅·합성은 V4이므로, 비교 대상은 실제 `UHardwareRasterizer` 경로(DepthPrePass + BasePass)의 G-buffer 색 첨부 8개와 깊이다. 최종 화면이 아니다. 장면 2(PrePass EQUAL)와 장면 3(음수 스케일, 양면, cull/winding)을 실제 경로로 검증하기 위해서다. 틀렸을 때의 비용은 V4에서 최종 화면 비교를 다시 하는 것뿐이다.
2. **Vulkan 셰이더 소스**: GL은 지금처럼 `HardwareRasterShaders.h` 문자열(GLSL 330, 낱개 유니폼)을 쓴다. Vulkan은 `Shaders/Vulkan/`에 450 파일을 따로 둔다. 낱개 유니폼은 단계별 유니폼 블록 하나로 묶되, **멤버 이름은 GL 유니폼 이름과 같게** 한다. 그래야 `FShaderParameterField` 이름이 그대로 연결된다.
   - 스펙 48행의 "같은 소스, 매크로"는 V2에서 이미 파일 분리로 바뀌었다.
   - 두 소스가 어긋나는 위험은 Task 2의 이름 대응 검사가 잡는다.
   - GL 제거(V8) 때 GL 쪽 문자열을 지운다.
3. **Vulkan 파라미터 연결**: 기존 가상 경계(`FRHIDevice::BuildShaderParameterLayout` + `FRHICommandList::SetParameters`)를 Vulkan에서 구현한다. `SetUniform(location, …)`의 위치 기반 경로는 Vulkan에서 지원하지 않는다(이 경로는 호출자가 없다).
   - 한 필드가 여러 단계에 있으면(예: `uShadingModel`) 모든 단계의 블록에 쓴다.
   - `FShaderParameterBinding::location`은 Vulkan에서 그 파이프라인의 멤버 표 색인으로 쓴다.
4. **식별자**: `ResourceIdentity` 해시와 메시 자원의 GL 이름 의존을 없앤다. `FRHITexture`/`FRHIBuffer`에 비가상 `std::uint64_t ResourceId() const`(생성 순서로 증가하는 전역 카운터)를 둔다. `NativeHandle()`은 GL 전용 코드에만 남긴다.
5. **메모리 서브할당(VMA)은 미룬다**: 이번 묶음은 자원마다 `vkAllocateMemory`다. 기준 장면 1~3의 자원 수에서는 한도에 걸리지 않는다. V4 전체 패스에서 다시 판단한다.
6. **비교용 리드백**: `FRHIDevice::DebugReadbackTexture(FRHITexture&, std::vector<std::uint8_t>&, std::string& error) -> bool`. 동기식이고 테스트·게이트 전용이다. 행 순서는 위에서부터다.
7. **Forward·PointShadow 셰이더**는 V4로 미룬다. V3는 지연(deferred) 경로의 Depth와 Base만 다룬다. Vulkan에서 forward 모드나 섀도가 요청되면 그 패스는 건너뛰고 진단을 한 번 남긴다.

8. **Vulkan 장치 소유(실행 중 결정)**: Vulkan 장치는 프로세스에 하나이고 Engine이 소유한다(V1의 선택 규칙). 장면 렌더러는 그 장치를 비소유 `FRHIDevice&`로 받는다. `FVulkanDevice::CreateCommandList()`는 Engine이 연 현재 프레임 커맨드 버퍼에 기록한다. `CreateRHIDevice(Vulkan)`은 nullptr과 그 이유를 돌려준다(팩터리는 GL 전용). `FSceneRenderer`가 외부 장치를 받는 연결은 Task 3이 한다. 이렇게 정한 이유: 장치를 따로 만들면 프레임 커맨드 버퍼를 공유할 수 없다.

9. **정수 첨부 비교(실행 중 결정)**: 장면 2의 RG32UI가 cube 모서리 3픽셀에서 달랐다(GL과 Vulkan의 커버리지·정밀도 차이). 그래서 정수 첨부는 "완전 일치"를 버리고 다음 기준을 쓴다.
   - GL 기준 이미지의 실루엣 경계(3×3 이웃에 다른 ID가 있는 픽셀)에서만 불일치를 허용한다.
   - 경계 불일치는 0.1% 이하여야 한다.
   - 경계 밖 불일치는 0이어야 한다.
   - 음성 대조는 내부 픽셀을 바꿔 실패하는지 본다.

## Review Focus

1. **업로드 뒤 메시를 편집하는 경우**(`GeometryRevision` 변경): Vulkan에서 다시 업로드하고, 진행 중인 프레임이 쓰던 버퍼는 지연 해제해야 한다(validation 0). → Task 2 확인.
2. **창·뷰포트 크기 변경**: G-buffer를 다시 만들고, 이전 이미지는 펜스 뒤에 해제해야 한다. 크래시·validation 경고가 없어야 한다. → Task 2 확인.
3. **디퓨즈 텍스처가 없는 재질**(`uHasDiffuseTexture=false`): Vulkan descriptor는 항상 유효해야 하므로 기본 1×1 텍스처를 바인딩한다. → Task 2 확인, Task 3 장면 1이 이 경우다.
4. **공유 메시 큐브 100개**: 업로드는 한 번, 인스턴스 입력으로 그리는 draw도 하나여야 한다. → Task 3 장면 2를 공유 메시로 구성한다.
5. **렌더 스레드 On/Off와 두 GPU(NVIDIA/AMD)**: 결과가 같아야 한다. → Task 3 게이트 매트릭스.

---

## 묶음과 담당

| 묶음 | 태스크 | 담당 | 병렬 |
|---|---|---|---|
| A | Task 1 렌더 경로 GL 분리 | W-U | 단독(공유 헤더를 바꿈) |
| B | Task 2 Vulkan 리소스·디스크립터·래스터 셰이더 | W-R | Task 3과 병렬 |
| B | Task 3 G-buffer 비교 게이트 | W-U | Task 2와 병렬. 빌드·실행 확인은 합친 뒤 |

검수는 묶음 A가 끝날 때, 묶음 B가 끝날 때 한다(Neon 정식 검수, 재확인은 Neon과 Sol).

---

### Task 1: 렌더 경로의 GL 전용 부분을 RHI 뒤로 (묶음 A)

**Files:**
- Modify: `Engine/RHI/FRHIDevice.h`, `Engine/RHI/RHIResources.h`, `Engine/RHI/OpenGL/FOpenGLDevice.*`, `Engine/RHI/OpenGL/FOpenGLCommandList.*`
- Modify: `Engine/Render/FSceneRenderer.*` (`:8-9`, `:45`, `:70`, `:93`, `:255`, `:310`, `:380`, `:406`)
- Modify: `Engine/Render/UHardwareRasterizer.*` (`:165-228`, `:252`, `:282-302`, `:382-401`, `:432-450`, `:485`, `:550`, `:602`)
- Modify: `Engine/Render/UHardwareGBuffer.*`, `Engine/Render/FGPUMeshResource.h`, `Engine/Render/UGPUMeshCache.*`, `Engine/Mesh/FMeshRenderData.*`
- Modify: `Engine/RHI/Vulkan/FVulkanDevice.*` (새 순수 가상 함수의 자리 구현만. 실제 구현은 Task 2)
- Test: 기존 `Test/RenderGraphTest.cpp`와 실제 GL 게이트(README)

**Interfaces:**
- Produces (Task 2·3이 쓴다):
  - `virtual std::unique_ptr<FRHICommandList> FRHIDevice::CreateCommandList() = 0;`
  - `virtual bool FRHIDevice::DebugReadbackTexture(FRHITexture&, std::vector<std::uint8_t>& out, std::string& error) = 0;` 행 순서는 위에서부터. 바이트 배열은 텍스처 포맷의 원래 텍셀 크기를 따른다.
  - `std::uint64_t FRHITexture::ResourceId() const`, `std::uint64_t FRHIBuffer::ResourceId() const` (Ruling 4)
  - `std::unique_ptr<FRHIDevice> CreateRHIDevice(ERHIBackend, std::uint64_t generation, std::string& error)`. Vulkan은 Task 2가 채우기 전까지 nullptr과 오류를 돌려준다.
  - `FSceneRenderer`, `FHardwareWorldRenderExecutor`, `UHardwareRasterizer`는 `FRHIDevice&`와 `device.CreateCommandList()`만 쓴다.
  - `UHardwareGBuffer`는 첨부를 `FRHITexture*`로 노출한다(`ColorTexture(i)`, `DepthTexture()`). `GeometryPass`는 `FRHIRenderPassDesc`의 colors와 depth만 채운다(`framebuffer` 필드 미사용).
  - 메시 업로드 어댑터는 백엔드 중립이다(`FRHIMeshUploadAdapter`). `FGPUMeshResource`는 GL 이름(`vao`, `vertexBuffer`, `indexBuffer`)을 갖지 않는다. draw 루프는 `FMeshRenderData`의 버퍼가 있는지로 판단한다.

- [ ] **Step 1: 장치 선택을 한곳으로**
  - `CreateRHIDevice`를 `Engine/RHI/RHIDeviceFactory.h/.cpp`(새 파일, 6개 프로젝트 파일 등록)에 둔다.
  - `FSceneRenderer.cpp`의 `make_unique<FOpenGLDevice>` 2곳, `make_unique<FOpenGLCommandList>` 2곳, 멤버 타입(`:45`, `:380`)을 RHI 타입으로 바꾼다.
  - `UHardwareRasterizer.cpp:252, :432-450`의 하드코딩 오버로드를 지우고 호출자를 옮긴다.
  - 엔진이 쓰는 백엔드는 `ResolveRHIBackend` 결과를 따른다. 단, 이 태스크에서 장면 렌더러는 GL이 아니면 아직 만들지 않는다(V1/V2의 Vulkan 창 경로는 그대로).
- [ ] **Step 2: G-buffer와 FBO**
  - `UHardwareGBuffer.cpp`의 FBO 생성·바인딩·`glDrawBuffers`·`glClearBuffer*`·`glActiveTexture/glBindTexture`를 없앤다.
  - 첨부는 RHI 텍스처, 지우기는 `FRHIColorAttachment::load=Clear`와 clear 값, 샘플링은 `SetParameters`의 Texture 필드로 한다.
  - GL 장치는 `BeginRenderPass`에서 첨부 집합(텍스처 `ResourceId` 목록)을 키로 FBO를 캐시한다. 텍스처가 파괴되면 그 FBO를 지운다.
  - `glGetIntegerv`로 장치 한도를 읽는 부분(`:86-88`)은 `FRHIDevice`의 한도 조회로 옮긴다.
  - 상태 저장·복원(`:157-172`)은 GL 장치 안으로 옮기거나, 필요 없음을 확인하고 지운다.
  - `FRenderTarget`(최종 타깃)은 V4 범위라 건드리지 않는다.
- [ ] **Step 3: 메시 자원**
  - `FOpenGLMeshUploadAdapter`를 `FRHIMeshUploadAdapter`로 바꾼다. 만든 장치의 `CreateBuffer`/`UpdateBuffer`만 쓰고, 세대는 `device.ContextGeneration()`을 쓴다.
  - VAO 생성(`:188-190`, `:225`)을 지운다. 주석 `:186-187`의 "legacy lifecycle contract"를 확인하는 테스트가 있으면 그 테스트의 기대를 RHI 버퍼 기준으로 고친다. 카운터 의미(업로드 1회 등)는 유지한다.
  - draw 루프의 `!resource.vao` 검사(`:485`, `:550`, `:602`)를 바꾼다.
- [ ] **Step 4: 식별자** — `ResourceIdentity`(`:382-386`)와 `FSceneRenderer.cpp:223` 외의 식별 용도를 `ResourceId()`로 바꾼다. `:223`의 ImGui 표시는 GL 텍스처 이름이 필요하므로 그대로 두고, Vulkan에서는 쓰지 않는다(V5).
- [ ] **Step 5: GL 구현**
  - `FOpenGLDevice::CreateCommandList`를 구현한다.
  - `FOpenGLDevice::DebugReadbackTexture`를 구현한다. `glGetTexImage`로 읽고, 행을 위에서부터로 뒤집는다.
  - Vulkan은 "not implemented" 오류를 돌려주는 자리 구현만 둔다.
- [ ] **Step 6: 확인** (`build`·`screen` 잠금)
  - 빌드한다.
  - `Test/RunStandaloneTests.ps1`과 `Test/ScriptPackagingTest.ps1`을 돌린다.
  - README의 실제 GL 게이트 가운데 hardware raster 게이트와 공유 메시 1/100/1000 게이트를 돌린다. 업로드와 draw 카운터가 변경 전과 같아야 한다.
  - 기본 장면 스크린샷을 변경 전후로 찍어 직접 비교한다. 차이 0이어야 한다.
  - 증거는 `task1-evidence/`에 둔다.
- [ ] **Step 7: 보고** — `task-1-report.md`에 쓴다. 커밋하지 않는다.

### Task 2: Vulkan 리소스·디스크립터·래스터 셰이더 (묶음 B)

**Files:**
- Create: `Engine/RHI/Vulkan/FVulkanTexture.h/.cpp`(이미지·뷰·샘플러 캐시·업로드·밉), `Engine/RHI/Vulkan/FVulkanDescriptors.h/.cpp`(슬롯 풀·UBO 링·파라미터 레이아웃)
- Modify: `Engine/RHI/Vulkan/FVulkanDevice.*`, `Engine/RHI/Vulkan/FVulkanShader.*`, `Engine/RHI/RHIDeviceFactory.cpp`(Vulkan 분기)
- Create: `Shaders/Vulkan/HardwareRaster.vert.glsl`, `HardwareRaster.geom.glsl`, `HardwareRaster.frag.glsl`, `HardwareDepth.vert.glsl`. 그리고 `Shaders/Vulkan/manifest.json`에 항목을 추가한다.
- Modify: `Scripts/CompileVulkanShaders.ps1`(geom 단계가 없으면 추가)
- Test: `Test/VulkanRHITest.cpp`, `Test/VulkanShaderReflectionTest.cpp`

**Interfaces:**
- Consumes: Task 1의 `CreateCommandList`, `DebugReadbackTexture`, `ResourceId`, `CreateRHIDevice`.
- Produces:
  - `CreateRHIDevice(ERHIBackend::Vulkan, …)`는 장면 렌더러용 `FVulkanDevice`를 돌려준다.
  - `FShaderType` 이름 `FDepthShader`와 `FBaseShader`의 SPIR-V 이름은 각각 `HardwareDepth`와 `HardwareRaster`다(파이프라인 `shaderName`).

- [ ] **Step 1: 셰이더** — 위 4개 파일을 `HardwareRasterShaders.h`의 Vertex/Geometry/Fragment와 같은 계산으로 옮긴다(Ruling 2).
  - 블록 이름은 단계별로 `VSParams`, `GSParams`, `FSParams`다. 멤버 이름은 GL 유니폼 이름(`uViewProjection`, `uShadingModel`, `uPointLightCount`, `uPointLightPositions`, `uPointLightSources`, `uEye`, `uHasDiffuseTexture`, `uRepeatDiffuseTexture`)이다.
  - 샘플러는 `uDiffuseTexture`다.
  - `bool` 멤버는 `int`로 둔다(std140 크기). `vec3` 배열은 std140 16바이트 stride를 따른다.
  - 클립 보정은 기존처럼 CPU에서 한다(셰이더에서 부호를 뒤집지 않는다).
- [ ] **Step 2: 이름 대응 검사**
  - `VulkanShaderReflectionTest`에 다음을 추가한다. `FDepthShader::Fields()`와 `FBaseShader::Fields()`의 모든 이름이 해당 SPIR-V 반사 표의 블록 멤버나 샘플러로 존재한다는 단언이다.
  - 실패 메시지에는 빠진 이름을 적는다.
- [ ] **Step 3: 텍스처·샘플러**
  - `CreateTexture`는 포맷 표(Global Constraints), 초기 데이터 staging 업로드, `generateMipmaps`일 때 `vkCmdBlitImage` 밉 체인을 지원한다.
  - 렌더 타깃이나 깊이 용도의 이미지도 만든다.
  - 샘플러는 (min, mag, addressU, addressV, anisotropy) 키로 캐시한다. anisotropy는 장치 한도로 자른다. `UpdateTextureAnisotropy`도 구현한다.
  - 기본 1×1 흰 텍스처를 장치가 소유한다(Review Focus 3).
  - 레이아웃 전환은 이번에는 최소로 한다. 텍스처마다 현재 레이아웃을 기록하고, `BeginRenderPass` 첨부와 셰이더 읽기 바인딩 직전에 sync2 배리어를 넣는다. RDG 배리어는 V4다.
  - 텍스처 파괴는 기존 버퍼와 같은 지연 해제 규칙(serial)을 따른다.
- [ ] **Step 4: 디스크립터와 파라미터**
  - `BuildShaderParameterLayout`은 반사 표에서 필드마다 대상 목록을 만든다. 대상은 (단계, 블록 binding, 바이트 오프셋, 크기) 또는 (단계, 샘플러 binding)이다. 반사 표에 없는 필드는 오류로 처리한다.
  - `FVulkanCommandList::SetParameters`는 단계별 블록 그림자 메모리에 값을 쓴다. 같은 필드가 여러 단계에 있으면 모두에 쓴다.
  - draw 직전에 다음을 한다.
    - 슬롯 UBO 링에서 범위를 잡아 복사한다.
    - 슬롯 풀에서 단계마다 set 하나를 할당하고 갱신한 뒤 바인딩한다.
    - 필요한 단계만 바인딩한다(Depth는 VS만).
  - 풀과 링이 모자라면 그 슬롯 안에서 새 풀이나 블록을 늘린다. 펜스가 끝나면 슬롯 전체를 리셋한다.
  - `SetInstanceInput`(인스턴스 정점 입력, `divisor`), `DrawIndexedInstanced`, 8개 색 첨부(RG32UI 포함) dynamic rendering, `colorWriteMask`, `ERHIDepthCompare::Equal`을 지원한다.
  - 장치 생성 시 `geometryShader` 기능을 켠다. 지원하지 않으면 장치 선택 단계에서 거르고, 남는 GPU가 없으면 GL로 폴백하며 이유를 남긴다.
- [ ] **Step 5: V3 후속(`task-3-report.md:45`)과 Neon 14묶음 T 권고 4·5 잔여**(`review-batch14-T-neon.md`)
  - BeginFrame 이후 버퍼 갱신을 현재 프레임에 반영한다. 연속 transfer write 사이에는 배리어를 넣는다.
  - 이름 없는 UBO의 이름 정책: 인스턴스 이름이 없으면 블록 타입 이름을 쓴다.
  - `GeometryLimits`의 정수 상한.
  - 스왑체인 대체 포맷과 파이프라인 포맷을 일치시킨다.
  - pipeline cache 파일을 GPU별로 분리한다(파일 이름에 vendorID·deviceID·pipelineCacheUUID 해시).
  - Neon 권고 잔여 항목은 그 파일을 읽고 이 묶음 범위에 드는 것만 처리한다. 나머지는 보고에 "V4 이월"로 적는다.
- [ ] **Step 6: DebugReadbackTexture** — 이미지 → `vkCmdCopyImageToBuffer` → 호스트 가시 버퍼 → 펜스 대기 → 행 순서를 위에서부터로 맞춘다. 깊이(D32)는 float 바이트 그대로 돌려준다.
- [ ] **Step 7: 확인** (`build`·`screen` 잠금)
  - 빌드한다.
  - `RunStandaloneTests.ps1 -Name VulkanRHITest`와 `-Name VulkanShaderReflectionTest`를 돌린다. `VulkanRHITest`에는 두 경우를 추가한다.
    - 텍스처를 만들고 업로드하고 리드백해서 바이트가 일치하는지.
    - 활성 프레임에서 텍스처를 파괴했을 때 지연 해제가 되는지.
  - `Test/RunVulkanSmoke.ps1`을 돌린다.
  - Review Focus 1·2는 Task 3 게이트를 돌릴 때 함께 확인한다. 편집 후 재업로드와 크기 변경을 게이트 실행 중에 한 번씩 일으킨다.
- [ ] **Step 8: 보고** — `task-2-report.md`에 쓴다. 커밋하지 않는다.

### Task 3: G-buffer 비교 게이트 (묶음 B)

**Files:**
- Create: `Test/RunRHIGBufferComparison.ps1`
- Modify: `Test/main.cpp`(`--rhi-gbuffer-compare` 모드), `Test/RunVulkanSmoke.ps1`(새 게이트 호출 추가)
- Modify: `docs/rendering/vulkan-notes.md`

**Interfaces:**
- Consumes: Task 1의 `CreateRHIDevice`, `FRHIDevice::DebugReadbackTexture`, `UHardwareGBuffer::ColorTexture(i)/DepthTexture()`, 그리고 `FSceneRenderer`를 장치 하나로 구성하는 경로.
- Produces: `Test.exe --rhi=<gl|vulkan> --rhi-gbuffer-compare --scene=<1|2|3> --thread=<0|1> --output-dir=<dir>`. 첨부마다 `gbuffer<i>.bin`, `depth.bin`과 같은 이름의 `.png`(사람이 보는 용도)를 쓰고 종료 0으로 끝난다.

- [ ] **Step 1: 장면 구성** (코드로 만든다. 월드 파일을 커밋하지 않는다)
  - 장면 1: 큐브 하나, 디퓨즈 텍스처 없음.
  - 장면 2: 공유 Cube 메시로 서로 겹친 큐브 100개(깊이 순서, PrePass EQUAL, 업로드 1회).
  - 장면 3: 음수 스케일 액터와 양면 재질 물체.
  - 카메라는 고정, 크기는 320×240.
- [ ] **Step 2: 모드 구현** — 지정한 백엔드로 장치를 만들고 `FSceneRenderer`의 DepthPrePass와 BasePass까지 실행한다. 그 뒤 G-buffer 8개 첨부와 깊이를 `DebugReadbackTexture`로 받아 파일로 쓴다. Vulkan 장치를 만들 수 없으면 `SKIP: <이유>`를 출력하고 종료 0으로 끝낸다(14묶음 `VulkanRHITest` 규칙. 단, 장치 생성 뒤의 실패는 실패로 둔다).
- [ ] **Step 3: 비교 스크립트** — `RunRHIGBufferComparison.ps1`은 다음 매트릭스를 돈다.
  - 장면 1~3
  - 스레드 0/1
  - GPU: `r.Vulkan.Device`로 NVIDIA와 AMD
  
  GL 결과를 기준으로 Vulkan 결과를 첨부마다 비교한다.
  - float 첨부: Global Constraints의 게이트.
  - RG32UI: 완전 일치.
  - 깊이: 선형화한 뒤 같은 게이트.
  
  첨부마다 평균 차이와 초과 픽셀 비율을 출력한다. 하나라도 넘으면 종료 1이다. 음성 대조로, 장면 1의 Vulkan 결과를 일부러 한 픽셀 바꿔 넣은 비교가 실패하는지 한 번 확인한다.
- [ ] **Step 4: 문서** — `docs/rendering/vulkan-notes.md`에 게이트 사용법과 V3 범위(지연 경로 Depth/Base만, Forward·섀도는 V4)를 적는다.
- [ ] **Step 5: 확인** — 이 태스크는 빌드·실행을 하지 않는다. Task 2와 합친 뒤 지휘자가 맡긴 쪽이 `build`·`screen` 잠금을 잡고 게이트 전체를 돌린다. 결과 PNG를 직접 본다.
- [ ] **Step 6: 보고** — `task-3-report.md`에 쓴다. 커밋하지 않는다.

### 묶음 B 합친 뒤 확인 (지휘자)

- 직렬 빌드, `RunStandaloneTests.ps1`, `RunVulkanSmoke.ps1`(새 게이트 포함), README의 GL 게이트(GL 경로 무변경).
- 장면 2와 3의 G-buffer albedo·normal PNG는 GL과 Vulkan을 나란히 놓고 직접 본다.
- 커밋은 묶음 A와 묶음 B를 각각 경로를 지정해 한다(`git commit -m … -- <paths>`).
