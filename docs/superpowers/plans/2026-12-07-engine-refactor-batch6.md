# 엔진 리팩토링 6묶음 (R6r 얇은 RHI + GL 구현, 메시 GPU 자원 에셋 소유) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 하드웨어 래스터 경로의 패스들(DepthPrePass, BasePass, RasterLighting, Composite)이 `gl*`를 직접 부르지 않게 한다. 대신 얇은 RHI(`FRHIDevice`, `FRHICommandList`)와 그 OpenGL 구현을 거치게 한다. 메시의 GPU 버퍼는 `UMesh`가 소유하는 `FMeshRenderData`로 옮긴다.

**Architecture:**
- `Engine/RHI/`: 백엔드 중립 인터페이스.
- `Engine/RHI/OpenGL/`: 지금의 GL 코드를 옮겨 감싼 구현.
- 각 패스는 `FRHICommandList&`를 받아 그린다.
- GL 상태 저장·복원(ImGui·레이 백엔드와 컨텍스트를 같이 쓰기 때문)은 GL 구현 안의 한 경계로 모은다.
- 결과 이미지와 계측값은 `223fe3d`와 같아야 한다. 이번 묶음은 동작을 바꾸지 않는 구조 이동이다. 예외는 Task 4의 메시 수명 소유자 변경뿐이다.

**Tech Stack:** Win32 VS2022 C++17, OpenGL 3.3/4.3 compatibility, GLSL 330.

**Spec:**
- `docs/superpowers/specs/engine-refactor/07-rhi.md`: 원칙, 구성, ① R6r, ③-6 PSO 캐시의 GL 모양, ③-7 메시 GPU 자원은 에셋이 소유
- `docs/superpowers/specs/engine-refactor/06-render-graph.md`: R6b가 이 RHI 위에 올라간다(이번 범위 아님)
- 결정 기록: `00-index.md`

## Global Constraints

- **범위는 최소로(07 원칙):** RHI에는 이번에 바꾸는 패스들이 실제로 부르는 기능만 넣는다. 부르는 곳이 없는 함수는 만들지 않는다.
  - 이번에 넣지 않는 것: `Transition`/배리어, `FRHIViewport`/Present, 클립 공간 보정(07 ③-8, V2 단계), 셰이더 맵·반사·이름 바인딩(R6b), Vulkan.
- **바꾸지 않는 곳:** 레이 백엔드(`IRayTracingBackend` 계열, `UGL33/43RayTracingBackend`, `URayEffectsReconstruction`), 폐기 예정 실행기(`FDeprecatedWorldRenderExecutor`, `URenderer`, `UHybridPass`, `UMeshRayTracer`), `USkyHDRI`는 GL 직접 호출을 그대로 둔다.
- **네이티브 핸들:** 레이 백엔드가 G-buffer GL 텍스처 이름을, 에디터 `ImGui::Image`가 `FRenderTarget::ColorTexture()`를 읽는다. 그래서 RHI 텍스처는 `NativeHandle()`을 노출한다. `UHardwareGBuffer::Texture()`/`DepthTexture()`/`Framebuffer()`와 `FRenderTarget::ColorTexture()`/`Identity()`의 반환 의미는 유지한다.
- **GL 3.3 하한:** GL 구현은 지금 인벤토리에 있는 진입점만 쓴다. DSA, `glGetProgramResource*`, `glMemoryBarrier`, `glClipControl` 같은 4.x 전용 함수를 래스터 경로에 새로 넣지 않는다.
- **외부 GL 상태:** 지금 `CaptureGeometryState`/`RestoreGeometryState`(`UHardwareRasterizer.cpp:36-160`)와 `FStateGuard`(`URasterLightingPass.cpp:81-220`)가 하는 저장·복원은 GL 커맨드 리스트의 한 경계로 옮긴다. 복원하는 상태 집합은 줄이지 않는다.
  - 커맨드 리스트는 경계를 넘어 GL 상태를 캐시하지 않는다. ImGui와 레이 백엔드가 중간에 GL을 만지기 때문이다.
  - PrePass와 BasePass가 공유하는 GL 오류 경계(5묶음 계약)를 유지한다.
- **RT off 계약:** 레이 백엔드를 초기화·할당·업로드·드로우·디스패치·동기화하지 않는다. Flat·Gouraud는 실행 시 RT off다.
- **계측 의미 유지:** `FMeshGPUCacheStats`(uploads, reuploads, failedReuploads, releases, abandons, residentResources)와 BasePass 전용 `IndexedDrawCalls`/`hardwareDrawCalls`의 의미를 바꾸지 않는다. 큐브 1/100/1000개는 업로드 1회, BasePass 인스턴스당 드로우 1회다.
- **정상 프레임:** 텔레메트리용 리드백을 넣지 않는다.
- **셰이딩·좌표:** Blinn-Phong N·H를 유지하고, Flat·Gouraud·Phong의 단계 구분을 유지한다. FCG 투영 규약과 셰이더의 `-P`, `z = -z` 부호 처리는 그대로 둔다.
- **새 폴더:** `Engine/RHI`, `Engine/RHI/OpenGL`은 `OpenglViewer.props`의 `AdditionalIncludeDirectories`에 넣는다. 독립 테스트 레시피(`Test/RunStandaloneTests.ps1` 등의 include 목록)와 `Template/Package.ps1`의 엔진 복사 대상에도 넣는다. 새 파일은 여섯 프로젝트·필터 파일 모두에 등록한다(잠금 `file:myfirstgameengineproject-vcxproj`).
- **빌드·잠금:** 직렬 MSBuild에 `_CL_=/FS`를 쓴다. 잠금은 `build:myfirstgameengineproject`와 `screen`이다.
- **커밋:** 작업자는 커밋하지 않는다. 같은 작업 트리를 함께 쓴다.

## Review Focus

1. **결과 이미지 동일성:** Flat, Gouraud, Phong, Depth View, RT 이미지가 `223fe3d`와 픽셀 차이 0이어야 한다. 기준 PNG는 `.superpowers/sdd/2026-12-07-engine-refactor-batch5/task1-evidence/`에 있다. 5묶음에서 `2b06bc5`와 차이 0을 확인했으므로 그대로 쓴다. 깊이 함수·마스크·블렌드·폴리곤 모드 상태가 하나라도 빠지면 차이가 난다.
2. **외부 GL 상태 복원:** 렌더 뒤 ImGui가 그리는 UI가 깨지지 않아야 한다(스크린샷). 레이 백엔드가 이어서 실행될 때도 마찬가지다(RT on 이미지).
3. **컨텍스트 세대 교체:** Shutdown→Init 또는 컨텍스트 세대가 바뀐 뒤에 지난 세대의 GL 이름을 지우지 않아야 한다(Abandon). 다음 프레임에 다시 만들어야 한다.
4. **메시 수명:** GL 컨텍스트가 없을 때 `UMesh`가 파괴돼도 크래시가 없어야 한다. 독립 테스트는 GL 없이 메시를 만든다. PIE·Undo 복제본도 업로드 1회를 유지해야 한다.
5. **3.3 컨텍스트:** 3.3 compatibility 경로에서도 래스터 결과가 나와야 한다. 지금 게이트의 GL33 경로 테스트로 확인한다.

---

## 파일 경계와 순서

| Task | 작업자 | 담당(수정 가능) | 손대지 않음 |
|---|---|---|---|
| 1 RHI 뼈대 | W-R | 새 `Engine/RHI/**`, `FRenderTarget.*`, `UHardwareGBuffer.*`, props·스크립트·여섯 프로젝트 파일(잠금) | 패스 파일 |
| 2 래스터 패스 | W-R | `UHardwareRasterizer.*`, `Shaders/HardwareRasterShaders.h`(필요하면) | `URasterLightingPass.*`, `UHybridPresentationPass.*` |
| 3 라이팅·합성 | W-U | `URasterLightingPass.*`, `UHybridPresentationPass.*`(하드웨어 경로가 쓰는 `CompositeHDR` 쪽만) | `UHardwareRasterizer.*` |
| 4 메시 GPU 자원 | W-R | `Engine/Mesh/UMesh.*`, 새 `FMeshRenderData.*`, `UGPUMeshCache.*`, `FGPUMeshResource.h`, `UHardwareRasterizer.cpp`의 업로드 어댑터·`Acquire` 부분, `FSceneRenderer.*`의 캐시 소유 부분, `Test/GPUMeshCacheTest.cpp` | 라이팅·합성 |

- Task 1을 먼저 끝내고 인터페이스를 고정한다. 그다음 Task 2(W-R)와 Task 3(W-U)를 병렬로 한다. Task 4는 Task 2 다음에 같은 W-R이 한다(같은 `UHardwareRasterizer.cpp`).
- 검수 묶음:
  - **D = Task 1 + 2 + 3**: 순수 구조 이동이다.
  - **E = Task 4**: 수명 소유자가 바뀐다.
  - 두 묶음을 섞지 않는다. 4묶음에서 섞었다가 회귀가 났다.
- 묶음마다 정식 검수와 재확인을 마친 뒤 커밋한다.

---

### Task 1: RHI 인터페이스 + OpenGL 구현 + 렌더 타깃·G-buffer 이전

**Files:**
- Create: `Engine/RHI/RHIDefinitions.h`, `RHIResources.h`, `FRHIDevice.h`, `FRHICommandList.h`
- Create: `Engine/RHI/OpenGL/FOpenGLDevice.h/.cpp`, `FOpenGLCommandList.h/.cpp`, `FOpenGLStateScope.h/.cpp`
- Modify: `Engine/Render/FRenderTarget.h/.cpp`, `Engine/Render/UHardwareGBuffer.h/.cpp`, `OpenglViewer.props`, 독립 테스트 레시피, `Template/Package.ps1`, 여섯 프로젝트·필터 파일

**Interfaces (Produces, Task 2·3·4가 쓴다):** 이름과 모양은 아래로 고정한다. 매개변수의 세부(열거값 목록 등)는 패스들이 실제로 쓰는 GL 상태를 빠짐없이 표현하도록 Task 1이 정한다. 확정한 선언 전체를 보고서에 붙인다.

```cpp
// RHIResources.h
enum class ERHIPixelFormat;          // 지금 G-buffer·타깃·깊이에서 쓰는 포맷만
struct FRHITextureDesc { int width, height; ERHIPixelFormat format; /* usage: RenderTarget|DepthStencil|ShaderResource, filter */ };
class FRHITexture { public: virtual ~FRHITexture(); const FRHITextureDesc& Desc() const; virtual unsigned NativeHandle() const = 0; };
enum class ERHIBufferUsage { Vertex, Index };
class FRHIBuffer  { public: virtual ~FRHIBuffer();  virtual unsigned NativeHandle() const = 0; std::size_t Size() const; };
struct FRHIVertexAttribute { unsigned location; unsigned components; /* type, normalized */ std::size_t offset; };
struct FRHIVertexLayout { std::vector<FRHIVertexAttribute> attributes; std::size_t stride; };
struct FRHIGraphicsPipelineDesc {
    const char* vertexSource; const char* fragmentSource;   // fragmentSource == nullptr -> depth-only
    /* depthTest, depthCompare(LESS/EQUAL/...), depthWrite, blend, colorWriteMask per attachment, polygonMode, cull(None) */
};
class FRHIGraphicsPipeline { public: virtual ~FRHIGraphicsPipeline(); virtual int UniformLocation(const char* name) const = 0; };
struct FRHIRenderPassDesc { /* color attachments {FRHITexture*, load op Clear/Load/DontCare, clear value}, depth {FRHITexture*, load/store, clearDepth}, viewport */ };

// FRHIDevice.h
class FRHIDevice {
public:
    virtual ~FRHIDevice();
    virtual std::unique_ptr<FRHITexture> CreateTexture(const FRHITextureDesc&) = 0;
    virtual std::unique_ptr<FRHIBuffer>  CreateBuffer(ERHIBufferUsage, const void* initialData, std::size_t bytes) = 0;
    virtual bool UpdateBuffer(FRHIBuffer&, const void* data, std::size_t bytes) = 0;
    virtual FRHIGraphicsPipeline* GetOrCreatePipeline(const FRHIGraphicsPipelineDesc&, std::string& diagnostic) = 0; // 07 ③-6: 같은 desc는 캐시에서 공유
    virtual std::uint64_t ContextGeneration() const = 0;
};
// FRHICommandList.h
class FRHICommandList {
public:
    virtual ~FRHICommandList();
    virtual void BeginRenderPass(const FRHIRenderPassDesc&) = 0;
    virtual void EndRenderPass() = 0;
    virtual void SetPipeline(FRHIGraphicsPipeline&) = 0;
    virtual void SetVertexInput(const FRHIBuffer& vertices, const FRHIVertexLayout&, const FRHIBuffer* indices) = 0;
    virtual void SetTexture(unsigned slot, const FRHITexture&) = 0;     // 샘플러 상태는 Task 1이 필요한 만큼 정한다
    virtual void SetUniform(int location, /* int / unsigned / float / vec2 / vec3 / vec4 / mat3 / mat4 오버로드 */) = 0;
    virtual void DrawIndexed(std::uint32_t indexCount, std::uint32_t firstIndex) = 0;
    virtual void Draw(std::uint32_t vertexCount) = 0;
    virtual bool CheckError(const char* scope, std::string& diagnostic) = 0;  // 공유 GL 오류 경계
};
```

- GL 구현의 `FOpenGLStateScope`가 커맨드 리스트 수명 동안 외부 GL 상태를 저장하고 끝에서 복원한다. 실행기는 RHI 패스 구간마다 커맨드 리스트를 연다. RayTracedEffects(레이 백엔드, GL 직접 호출)가 도는 동안에는 커맨드 리스트를 닫아 두어 상태가 복원된 채로 넘긴다.
- `FRHIDevice` 소유자: `FSceneRenderer`가 GL 디바이스 하나를 만든다. 지금 `FOpenGLMeshUploadAdapter`/`IRenderTargetGLAdapter`가 쓰는 컨텍스트 세대 값과 같은 값을 `ContextGeneration()`으로 돌려준다.
- `FRenderTarget`과 `UHardwareGBuffer`는 RHI 텍스처를 소유하도록 바꾼다. 네이티브 핸들 접근자와 기존 계측(`OwnedAttachmentCount`, `ResourceAllocations`, `ReleasedResources`, `ResourceRevision`)은 의미를 유지한다.
  - `IRenderTargetGLAdapter`는 테스트 대역 용도라면 남기고, RHI 디바이스 쪽으로 위임해도 된다. 기존 테스트가 통과하는 쪽을 고른다.

- [ ] **Step 1:** 인터페이스 헤더와 GL 구현을 만들고, 새 파일을 등록한 뒤 빌드한다.
- [ ] **Step 2:** `FRenderTarget`/`UHardwareGBuffer`를 RHI 텍스처로 옮긴다. 빌드와 RunStandaloneTests를 돌리고, 실제 GL 게이트 hw-raster·raster-lighting·render-performance·ray-effects를 돌린다.
- [ ] **Step 3:** 확정한 인터페이스 선언 전문을 보고서에 붙인다. 지휘자에게 `send`로 알린다. Task 2·3은 이 알림 뒤에 시작한다.

### Task 2: 래스터 패스(DepthPrePass·BasePass)를 RHI로

**Files:** Modify `Engine/Render/UHardwareRasterizer.h/.cpp`, 필요하면 `Shaders/HardwareRasterShaders.h`.

**Interfaces:** Consumes Task 1 전부. Produces: `RenderDepthPrePass`/`RenderBasePass`가 `FRHICommandList&`를 받는다. 메시 업로드 어댑터는 Task 4까지 GL 이름(`FGPUMeshResource`)을 그대로 쓰되, 정점 입력 바인딩은 `SetVertexInput`으로 한다. 어댑터가 RHI 버퍼를 래핑해도 된다.

- [ ] **Step 1:** 프로그램 생성·상태 설정·드로우를 `GetOrCreatePipeline`·`BeginRenderPass`·`SetPipeline`·`SetUniform`·`DrawIndexed`로 바꾼다.
  - 깊이 상태는 그대로다. PrePass는 LESS+쓰기, BasePass 불투명은 EQUAL+쓰기 끔, 반투명은 LESS+쓰기다.
  - 반투명이 없으면 반투명 단계를 건너뛰는 동작도 유지한다.
  - 프로그램 캐시는 컨텍스트 교체 때 다시 만든다.
- [ ] **Step 2:** `UHardwareRasterizer.cpp`의 `gl*` 직접 호출이 업로드 어댑터 부분(Task 4가 옮김) 말고는 0개인지 grep으로 확인한다.
- [ ] **Step 3:** 빌드, RunStandaloneTests, 실제 GL 게이트를 돌린다. `223fe3d` 기준과 Flat·Gouraud·Phong·Depth·RT 픽셀 차이 0을 확인하고, BasePass 샘플 14,496을 확인한다(5묶음 `PrePassComparisonSelfTest` 방식). 증거는 `task2-evidence/`에 둔다.

### Task 3: 라이팅·합성 패스를 RHI로

**Files:** Modify `Engine/Render/URasterLightingPass.h/.cpp`, `Engine/Render/UHybridPresentationPass.h/.cpp`(하드웨어 실행기가 부르는 `CompositeHDR` 경로만. 폐기 예정 `UHybridPass`가 쓰는 부분은 그대로 둔다).

**Interfaces:** Consumes Task 1 전부. Produces: `URasterLightingPass::Render`와 `CompositeHDR`가 `FRHICommandList&`를 받는다. 실행기 쪽 호출부(`FSceneRenderer.cpp`) 수정은 이 Task가 맡는다. Task 2와 겹치는 줄이 있으면 버스로 W-R과 맞춘다.

- [ ] **Step 1:** 전체 화면 삼각형 그리기, G-buffer 텍스처 바인딩, 라이트 유니폼 배열, 환경광 텍스처 바인딩을 RHI 호출로 바꾼다. 텍스처 유닛 10 이상을 건드리지 않는 계약(`URasterLightingPass.cpp:417` 주석)을 유지한다.
- [ ] **Step 2:** 두 파일의 하드웨어 경로에서 `gl*` 직접 호출이 0개인지 확인한다. HDRI 업로드처럼 이번 범위 밖인 호출이 남으면 이유를 보고서에 적는다.
- [ ] **Step 3:** 빌드, RunStandaloneTests, 실제 GL 게이트, 픽셀 차이 0을 확인한다(Task 2와 합친 뒤 지휘자가 한 번 더 본다). 증거는 `task3-evidence/`에 둔다.

### Task 4: 메시 GPU 자원을 `UMesh`가 소유 (`FMeshRenderData`)

**Files:**
- Create: `Engine/Mesh/FMeshRenderData.h/.cpp`
- Modify: `Engine/Mesh/UMesh.h/.cpp`, `Engine/Render/UGPUMeshCache.*`, `FGPUMeshResource.h`, `UHardwareRasterizer.cpp`(업로드 어댑터), `FSceneRenderer.*`, `Test/GPUMeshCacheTest.cpp`, 여섯 프로젝트 파일

**Interfaces:**
```cpp
// FMeshRenderData.h
struct FMeshRenderData {
    std::unique_ptr<FRHIBuffer> vertexBuffer, indexBuffer;
    FRHIVertexLayout layout;
    std::size_t indexCount = 0;
    std::uint64_t uploadedRevision = 0;
    std::uint64_t contextGeneration = 0;
};
// UMesh: FMeshRenderData* RenderData() const; (렌더러만 쓴다)
```

- 생성·갱신·삭제는 "렌더 명령"으로 한다. 지금은 렌더 스레드가 없으므로(R7.5) 같은 스레드에서 렌더러가 프레임 시작 때 비우는 큐로 구현한다.
  - **Init·Update:** 첫 사용 또는 `GeometryRevision`이 바뀌었을 때 한다(지금 `Acquire`와 같은 시점).
  - **Release:** `UMesh`가 파괴되면 버퍼를 지연 해제 큐로 넘긴다. 큐는 GL 컨텍스트가 유효한 렌더러가 비운다. 렌더러가 없거나(독립 테스트, GL 없음) 세대가 바뀌었으면 지우지 않고 버린다(Abandon).
- `UGPUMeshCache`는 `AssetId → UMesh/FMeshRenderData` 조회와 계측(`FMeshGPUCacheStats`)만 남긴다. 계측 의미는 그대로다.
- 공유는 `UMesh::Resolve`로 유지한다. 같은 ref는 같은 `UMesh`이고 버퍼는 한 벌이다. PIE·Undo 복제본이 같은 메시를 공유하는 지금 계약도 유지한다. 레이 백엔드 BLAS 재사용(AssetId·revision)은 건드리지 않는다.
- CPU 사본은 유지한다(피킹·BLAS·충돌이 쓴다).

- [ ] **Step 1:** `GPUMeshCacheTest`에 두 경우를 추가한다. ① GL 없는 대역 어댑터에서 `UMesh`를 파괴해도 크래시가 없고 `abandons` 또는 `releases`가 한 번 오른다. ② 세대가 바뀐 뒤 Acquire하면 옛 자원은 Abandon하고 새로 업로드한다. 기존 케이스는 기대값을 바꾸지 않는다.
- [ ] **Step 2:** 구현하고 빌드한다. RunStandaloneTests, `RenderPerformanceInvariantTest`(1/100/1000 큐브 업로드 1회), 실제 GL 게이트, ScriptEditorBoot·Workflow를 돌린다.
- [ ] **Step 3:** 에디터에서 PIE 왕복, Undo, 월드 다시 열기를 한 뒤 업로드 수가 늘지 않는지 로그로 확인한다. 증거는 `task4-evidence/`에 둔다.

---

## 끝난 뒤

- 묶음 D와 E를 각각 커밋한다. 다음 묶음(7묶음)은 R6b다. 이 RHI 위에 `FRDGBuilder`를 올리고 Phong 설정의 그래프 구성만 만든다(00-index 2026-12-06 결정).
