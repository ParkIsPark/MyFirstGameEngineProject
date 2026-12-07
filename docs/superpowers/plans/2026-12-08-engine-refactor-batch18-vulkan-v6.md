# 18묶음: Vulkan V6 (레이 효과 컴퓨트 백엔드) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Vulkan에서 RT on 장면(그림자·반사·GI·유리)을 컴퓨트로 그린다. 결과는 GL 4.3 컴퓨트 백엔드와 같아야 한다. RT off 계약과 카운터 계약은 두 백엔드에서 그대로 유지한다.

**Architecture:**
- 스펙 (a)안을 따른다. 지금 `UGL43RayTracingBackend`의 GLSL 430 컴퓨트를 Vulkan GLSL(`Shaders/Vulkan/RayEffects.comp.glsl`)로 옮기고, `FRaySceneCache`의 패킹(vec4 텍셀, float 인덱스 포함)은 그대로 쓴다.
- 새 `UVulkanRayTracingBackend`가 같은 `IRayTracingBackend`를 구현한다. RHI의 새 컴퓨트 기능(storage buffer·storage image·compute pipeline·dispatch·버퍼 배리어)을 쓴다.
- 레이 출력과 시간 누적 재구성(`URayEffectsReconstruction`, 지금 raw GL)을 RHI 텍스처 위로 옮겨, 두 백엔드가 같은 재구성·합성 경로를 쓴다.

**Tech Stack:** C++17 Win32, Vulkan 1.3(sync2, compute), glslc + 단계별 set 리매퍼(CS = set 3), OpenGL 3.3/4.3.

**Spec:** `docs/superpowers/specs/engine-refactor/10-vulkan-migration.md`("레이 효과 백엔드 (V6)" 96~103행, 검증 기준·기준 장면 9), `07-rhi.md`, 루트 `CLAUDE.md`의 RT 선택·카운터 계약.

## Global Constraints

- Win32 32비트 고정이다. 새 헤더·소스는 6개 프로젝트·필터 파일에 모두 등록한다. 직렬 MSBuild(`/FS`, `/m:1 /nr:false`)를 쓴다.
- 기본 백엔드는 GL이다. GL 화면(RT off·RT on)과 카운터는 바이트 단위로 바뀌지 않는다. Vulkan SDK 없이도 GL 빌드가 성공해야 한다.
- **RT off 계약**: 레이 백엔드의 초기화·할당·업로드·드로우·디스패치·동기화가 없어야 한다. Vulkan 컴퓨트 파이프라인과 셰이더 모듈은 RT가 처음 켜질 때 만든다.
- **선택 규칙**(스펙 101~102행): `IRayTracingBackend`, Auto/Compatible/Compute 규칙, 카운터 계약은 그대로 둔다. 직렬화되는 enum 값은 추가하지 않는다.
  - Vulkan에서는 팩토리가 매핑한다. Auto와 Compute는 Vulkan 컴퓨트로 간다.
  - Explicit Compatible은 레이 효과를 끄고 `backendReason`에 이유를 남긴다.
  - `UGL33RayTracingBackend`는 Vulkan에서 만들지 않는다.
- BLAS 재사용은 지금처럼 AssetId·GeometryRevision 기준이다. 통계용 리드백은 금지한다.
- validation 경고 0, 게이트는 레이어를 강제한다. RT 게이트에는 **synchronization validation**도 켠다. 컴퓨트 쓰기→프래그먼트 읽기, 업로드→컴퓨트 읽기를 처음 쓰는 단계라서다.
- 비교 기준은 float 출력에서 평균 0.05/255, 8/255 초과 0.1%이다. 16묶음 Ruling 9(필터링된 float 환경맵 장면만 평균 0.25/255)는 RT 장면에도 적용한다.

## Rulings

1. **텍스처 넘김은 V4 방식을 따른다**:
   - `UHybridPresentationPass::CompositeHDR`가 이미 `ambientResource`/`directResource`(`FRHITexture*`)를 GL 이름 뷰와 나란히 받는다. 레이 출력도 같은 방식으로 넘긴다.
   - `FRayEffectOutputs`에 `FRHITexture* shadowedDirectResource, globalIlluminationResource, opticalContributionResource`(기본 nullptr)를 추가한다. 합성·재구성은 resource가 있으면 그것을 쓰고, 없으면 지금처럼 `RegisterExternalTexture(identity)`를 쓴다.
   - `FRayEffectInputs`에 `FRHITexture* unshadowedDirectResource, environmentResource`를 추가한다. G-buffer는 이미 `TextureResource()`가 있다.
2. **재구성의 RHI 이전**:
   - `URayEffectsReconstruction`의 누적·필터 패스를 셰이더 맵(`FRayAccumulateShader`, `FRayFilterShader`)과 RHI 렌더 패스로 옮긴다. GL GLSL 330 원문은 바이트 그대로 두고, Vulkan GLSL은 `Shaders/Vulkan`에 둔다.
   - 히스토리·스크래치 텍스처는 RHI `CreateTexture`(RGBA16F)로 만든다. GL 결과는 바이트 단위로 같아야 한다.
3. **RHI 컴퓨트 표면**(Vulkan 구현만, GL 장치는 `false`와 진단을 돌려준다. GL43 백엔드는 raw GL 그대로 둔다):
   - 버퍼: `ERHIBufferUsage::Storage`.
   - 텍스처: `FRHITextureDesc::storage`(bool).
   - 접근: `ERHIAccess::ShaderWrite`(GENERAL 레이아웃).
   - 커맨드 리스트: `SetComputeShader(FRHIShader&)`, `SetStorageBuffer(const char* name, FRHIBuffer&)`, `SetStorageImage(const char* name, FRHITexture&)`, 기존 `SetTexture`/`SetUniform`(set 3), `Dispatch(uint32 x, uint32 y, uint32 z)`, `Transition(FRHIBuffer&, ERHIAccess before, ERHIAccess after)`.
   - descriptor pool에 `STORAGE_BUFFER`·`STORAGE_IMAGE`를 넣는다. 파이프라인 레이아웃·push constant 범위에 COMPUTE 단계를 포함한다.
   - 정수 텍스처(`uIdentity`, RG32UI)는 nearest 샘플러로 묶는다.
4. **셰이더**:
   - `RayEffects.comp.glsl`은 지금 Vulkan GLSL 관례(`layout(std140) uniform <Block>`, set·binding 없이 이름으로 바인딩)를 따른다.
   - 느슨한 uniform은 블록 하나에 넣는다. `evaluatePointLight`는 `RasterLighting.frag.glsl`처럼 복사한다.
   - storage buffer 8개와 storage image 3개의 이름은 GL43 셰이더의 블록·변수 이름과 같게 한다.
   - 매니페스트에 `"stages": ["comp"]`로 등록한다.
5. **쓰지 않는 효과**: GL43은 마스크에 따라 출력을 만들고, 테스트는 할당 수를 단언한다. Vulkan도 같은 마스크로 출력을 만든다. 쓰지 않는 storage image 자리에는 장치가 가진 1×1 RGBA16F storage 더미를 묶는다(카운터에 세지 않는다).
6. **재업로드 수명**: 부분 재업로드(BLAS·인스턴스·재질)로 바뀐 이전 버퍼는 프레임 슬롯 serial이 지난 뒤 해제한다(렌더 스레드 On).
7. **VMA는 쓰지 않는다**(15·16묶음 Ruling 8의 재검토):
   - RT on 장면에서 늘어나는 할당은 SSBO 8개, 아틀라스 1개, 출력 3개, 재구성 히스토리·스크래치 6개 정도다. 지금 수십 개와 합쳐도 100개 안팎이다.
   - `maxMemoryAllocationCount`(보통 4096)의 3% 아래라서 V8 전까지 다시 보지 않는다.
8. **기준 장면 9의 비교 범위**:
   - 결정적 구성(거울 반사, 그림자 표본 1개, GI 끔, 고정 frameIndex, 재구성 누적 1프레임)은 장면 기준으로 비교한다.
   - 확률적 구성(GI on, 소프트 섀도)은 sin-hash 난수의 float 정밀도 차이로 달라질 수 있다. 먼저 고정 프레임 수·frameIndex로 차이를 잰 뒤 지휘자가 기준을 정한다(17묶음 Ruling 10과 같은 방식). 미리 정하지 않는다.
9. **GL RT on 기준 캡처를 먼저 뜬다**: 재구성을 옮기기 전에, 지금 커밋에서 GL RT on 장면(결정적·확률적, 렌더 스레드 On/Off)의 해시를 남긴다. 이전 뒤 GL 바이트 동일의 기준으로 쓴다.

## Review Focus

1. **효과 하나만 켠 경우**(그림자만, GI만, 반사만): 할당 수가 GL43과 같아야 하고, 비어 있는 storage image 자리도 유효해야 한다(validation 0). → Task 3, Task 4.
2. **HDR 환경맵이 없고 텍스처 재질도 없는 장면**: `uSky`·`uMaterialAtlas`에 기본 텍스처가 묶인다. → Task 3.
3. **RT on/off를 오가거나 Auto·Compute·Compatible을 바꿀 때**(에디터, 렌더 스레드 On): off로 돌아가면 그 뒤 프레임의 디스패치·업로드는 0이다. Compatible이면 꺼지면서 `backendReason`이 남는다. 이전 자원은 serial이 지난 뒤 해제된다. → Task 3, Task 4.
4. **메시 편집으로 BLAS를 다시 올릴 때**: 이전 버퍼가 진행 중인 프레임에서 해제되지 않는다(sync validation 0). → Task 4.
5. **V5 게이트와 문서**: 에디터 비교·스모크에서 "Vulkan RT disabled" 진단을 기대하는 곳을 V6 동작에 맞춰 고친다. → Task 3, Task 4.

---

## 묶음과 담당

| 묶음 | 태스크 | 담당 | 병렬 |
|---|---|---|---|
| A | Task 1 GL RT 기준 캡처, 재구성·레이 입출력의 RHI 이전 | W-U2 | Task 2와 병렬 |
| A | Task 2 Vulkan RHI 컴퓨트 표면과 selftest | W-R | Task 1과 병렬 |
| B | Task 3 `UVulkanRayTracingBackend`, `RayEffects.comp`, 선택 매핑, 비활성 지점 제거 | W-R | 단독 |
| C | Task 4 기준 장면 9 게이트, Vulkan RT off 카운터 0, 문서 | W-U2 | 단독 |

파일 경계(묶음 A):
- **Task 1(W-U2)**: `URayEffectsReconstruction.*`, `Shaders/RayEffectsReconstructionShaders.h`, 새 셰이더 맵 클래스(`Engine/Render/Shaders/FRayReconstructionShaders.{h,cpp}`), `Shaders/Vulkan/RayAccumulate.frag.glsl`·`RayFilter.frag.glsl`과 매니페스트 항목, `IRayTracingBackend.h`·`FRenderOutputs.h`(필드 추가), `UHybridPresentationPass.cpp`(resource 우선), `FSceneRenderer.cpp`의 `RunRayEffects`, `Test/main.cpp`(기준 캡처 모드).
- **Task 2(W-R)**: `Engine/RHI/RHIDefinitions.h`, `FRHICommandList.h`, `FRHIDevice.h`(선언과 GL 쪽 거부), `Engine/RHI/Vulkan/*`, `Test/VulkanRHITest.cpp`, `Scripts/CompileVulkanShaders.ps1`(필요하면 comp 처리), 6개 프로젝트·필터 파일 전부(새 파일 등록은 W-R 혼자).
- Task 1이 새 파일을 만들면 W-R에게 경로를 보내 등록을 맡긴다.

모든 brief에 넣는 진행 규칙: 단계마다 빌드와 그 단계의 selftest로 확인하고 보고 파일을 갱신하되, 멈추지 말고 끝까지 진행한 뒤 한 번 보고한다. 구체적인 막힘이 있을 때만 중간에 멈춘다.

---

### Task 1: GL RT 기준 캡처, 재구성·레이 입출력의 RHI 이전 (묶음 A, W-U2)

**Interfaces:**
- Produces:
  - `FRayEffectOutputs::{shadowedDirect,globalIllumination,opticalContribution}Resource` (`FRHITexture*`)
  - `FRayEffectInputs::{unshadowedDirect,environment}Resource` (`FRHITexture*`)
  - `URayEffectsReconstruction::Reconstruct(...)`는 시그니처를 유지하되 `FRHIDevice&`·`FRHICommandList&`를 받는 오버로드로 RHI 경로를 연다. 출력은 resource 필드를 채운다.
  - `Test.exe --ray-scene-capture --rhi=<gl|vulkan> --config=<deterministic|stochastic> --thread=<0|1> --frames=<n> --output-dir=<dir>`: 레이 장면(거울 큐브·유리 구·그림자 받는 바닥·점광 2개, HDR 있음/없음 두 변형)을 고정 카메라로 그려 Present 직전 LDR을 `scene.ppm`/`scene.bin`으로 쓴다.
- [ ] **Step 1**: 지금 커밋에서 `--ray-scene-capture`(GL만)를 만들고 GL 기준 해시를 남긴다. 결정적·확률적 구성 × 스레드 On/Off × HDR 두 변형으로 8장이고, 저장 위치는 `task-1-evidence/gl-baseline/`다(Ruling 9). 이 단계에서 렌더 코드는 바꾸지 않는다.
- [ ] **Step 2**: 레이 입출력에 RHI resource 필드를 추가하고, 합성이 resource를 우선 쓰게 한다(Ruling 1). → 빌드 → GL 기준 8장 해시 동일, `--hw-raster-selftest`, `--ray-effects-selftest`.
- [ ] **Step 3**: 재구성을 셰이더 맵과 RHI로 옮긴다(Ruling 2). → 빌드 → GL 기준 8장 해시 동일, `--render-performance-selftest`(카운터), RT off 카운터 0 게이트, 15묶음 GL 18장 해시 동일.
- [ ] **Step 4**: 보고는 `task-1-report.md`에 쓴다. 커밋하지 않는다.

### Task 2: Vulkan RHI 컴퓨트 표면과 selftest (묶음 A, W-R)

**Interfaces:**
- Produces: Ruling 3의 이름 그대로. `FVulkanDevice`에 RT용 1×1 storage 더미(RGBA16F)와 기본 2D 배열 텍스처(1×1×1 RGBA8)를 둔다.
- [ ] **Step 1**: 정의를 추가한다(Storage 버퍼, storage 텍스처, `ShaderWrite`, 커맨드 리스트 메서드). GL 장치는 거부와 진단만 한다. → SDK 없는 GL 빌드와 Vulkan 빌드가 둘 다 성공해야 한다.
- [ ] **Step 2**: Vulkan 구현을 넣는다. 대상은 컴퓨트 파이프라인 캐시(셰이더별), set 3 레이아웃(storage buffer·image·combined sampler·UBO), descriptor pool 타입, `Dispatch`, 버퍼·이미지 sync2 배리어, push constant 단계 플래그다.
- [ ] **Step 3**: `VulkanRHITest`에 컴퓨트 검사를 추가한다. 테스트 전용 작은 `.comp`를 쓴다(매니페스트의 테스트 항목, 또는 테스트가 SPIR-V를 직접 넣는 기존 방식).
  - storage buffer 2개(입력 vec4·float 배열)와 uniform 블록(vec3 배열 포함)을 읽고, 샘플러 텍스처 하나(RG32UI nearest)와 storage image 하나에 쓴다.
  - 그 이미지를 다음 프래그먼트 패스에서 샘플링해 결과를 리드백으로 확인한다.
  - 버퍼를 다시 올린 뒤 같은 디스패치를 한 번 더 한다.
  - 일반 validation과 synchronization validation이 모두 0이어야 한다.
- [ ] **Step 4**: 보고는 `task-2-report.md`에 쓴다. 커밋하지 않는다.

### Task 3: Vulkan 레이 백엔드 (묶음 B, W-R)

**Interfaces:**
- Consumes: Task 1의 resource 필드, Task 2의 RHI 컴퓨트 표면.
- Produces: `class UVulkanRayTracingBackend final : public IRayTracingBackend`(`Engine/Render/UVulkanRayTracingBackend.{h,cpp}`), Vulkan 장치용 백엔드 팩토리.
- [ ] **Step 1**: `Shaders/Vulkan/RayEffects.comp.glsl`을 만든다(Ruling 4). GL43 조립 결과(`SharedLightingShaderSource::BuildRayEffectsComputeShader()`)에서 출발하고, 고친 줄은 보고에 목록으로 남긴다.
- [ ] **Step 2**: 백엔드를 구현한다.
  - `FRaySceneCache`를 그대로 쓰고, 버퍼는 RHI Storage로 올린다.
  - 출력과 마스크는 GL43과 같다(Ruling 5). 이전 버퍼는 serial로 지연 해제한다(Ruling 6).
  - `FRayTracingBackendStats`의 모든 필드를 GL43과 같은 의미로 센다(생성·삭제 수, 업로드 호출 수, attempt와 커밋 수, `rayDispatches`, `memoryBarriers`는 컴퓨트→프래그먼트 배리어 수, resident·owned 게이지).
- [ ] **Step 3**: 선택 매핑을 넣는다(Global Constraints의 선택 규칙). `GameEngine.cpp:101`과 `EditorEngine.cpp:1244-1248`의 Vulkan 비활성 지점을 없애고, V5 게이트·스모크에서 그 진단을 기대하던 곳을 고친다. → Review Focus 3.
- [ ] **Step 4: 확인**(build·screen 잠금):
  - 빌드한다.
  - `VulkanRHITest`를 돌린다.
  - `--ray-scene-capture --rhi=vulkan` 결정적 구성을 NVIDIA에서 GL 기준과 수치 비교하고 캡처를 직접 본다.
  - 효과 하나만 켠 3가지와 HDR·아틀라스 없음 변형에서 validation·sync validation 0, 할당 수가 GL43과 같은지 본다.
  - Vulkan 에디터에서 RT를 켰다 끈 뒤 off 프레임의 디스패치가 0인지 본다.
  - GL RT on 8장 해시가 그대로인지 본다.
- [ ] **Step 5**: 보고는 `task-3-report.md`에 쓴다.

### Task 4: 기준 장면 9 게이트와 문서 (묶음 C, W-U2)

- [ ] **Step 1** `Test/RunRHIRayComparison.ps1`:
  - 결정적 구성 × HDR 두 변형 × 스레드 On/Off × 두 GPU를 장면 기준으로 비교한다(HDR 장면은 16묶음 Ruling 9).
  - 레이어와 sync validation을 강제하고, `EVulkanInitResult`로 SKIP하며, 레이어 없음·내부 픽셀 음성 대조를 둔다.
  - 확률적 구성은 수치만 출력한다(Ruling 8). 지휘자가 정한 기준을 넣은 뒤 판정한다.
  - `RunVulkanSmoke.ps1`에서 호출한다.
- [ ] **Step 2: Vulkan RT 카운터 게이트**(두 GPU, 렌더 스레드 On):
  - RT off 120프레임 동안 레이 카운터가 모두 0이다. `Test/main.cpp:6183-6188`과 같은 필드다.
  - RT on에서 공유 메시 큐브 100개 장면은 BLAS 업로드 1회, 매 프레임 디스패치 1회다.
  - 메시를 편집해 BLAS를 다시 올린다(Review Focus 4). sync validation 0이어야 한다.
- [ ] **Step 3**: `docs/rendering/vulkan-notes.md`와 루트 `CLAUDE.md`(Vulkan 문단, RT 선택·카운터 문단)를 V6 상태로 고친다. Vulkan에서 Compatible을 고르면 레이 효과가 꺼진다는 것과, `UVulkanRayTracingBackend`의 존재를 적는다.
- [ ] **Step 4**: 보고는 `task-4-report.md`에 쓴다.

### 합친 뒤 확인 (지휘자, 묶음마다)

- 빌드, 독립 테스트 전체, ScriptPackaging, `RunVulkanSmoke.ps1`(V2~V6 게이트), GL 18장과 GL RT 8장 해시를 확인한다.
- GL·NVIDIA·AMD의 RT 캡처를 직접 본다. 커밋은 경로를 지정해서 한다.
