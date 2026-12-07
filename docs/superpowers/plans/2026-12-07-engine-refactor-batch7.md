# 엔진 리팩토링 7묶음 (R6b 렌더 그래프, Phong 경로만) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Phong 셰이딩 설정의 프레임을 RDG식 렌더 그래프(`FRDGBuilder`)로 구성해 실행한다. 패스는 읽기/쓰기를 선언하고 람다로 그리며, 그래프가 컬링·수명·풀 재사용·실행 순서를 정한다. 셰이더는 C++ 타입과 셰이더 맵으로 가리키고, 파라미터는 이름으로 슬롯에 연결한다.

**Architecture:**
- `Engine/Render/RDG/`: 핸들·레지스트리·패스 객체·빌더·전이 풀(그래프 밖에서 프레임을 넘어 산다). 컴파일 단계는 GL을 부르지 않는다(GL 없이 독립 테스트 가능).
- `FSceneRenderer`는 셰이딩 모델이 Phong(Lit 뷰)일 때 `BuildDeferredPhongGraph`로 그래프를 만들어 실행한다. Flat·Gouraud·Depth View는 R6c까지 지금의 `passPlan` 스위치 경로에 남는다. 두 경로가 공존한다.
- `Engine/Render/Shaders/` 셰이더 타입 등록과 전역 셰이더 맵. GL 3.3에서는 `glGetActiveUniform`/`glGetUniformLocation`으로 반사 표를 만들고, 텍스처 유닛은 엔진이 반사 순서대로 정한다.
- 결과 이미지와 계측값은 `904cdb6`(+묶음 E 커밋)과 같아야 한다.

**Tech Stack:** Win32 VS2022 C++17, OpenGL 3.3/4.3 compatibility, GLSL 330.

**Spec:**
- `docs/superpowers/specs/engine-refactor/06-render-graph.md` R6b(리소스·핸들, 외부 리소스, 패스 선언, 파라미터 이름 연결, 셰이더 타입·맵, 패스 객체 구조, Execute 순서, 확인)
- `07-rhi.md` ③-6 PSO 캐시
- 결정 기록 `00-index.md`(2026-12-06 "렌더 그래프는 Phong 경로만 먼저", 2026-12-07 GL 반사·배리어 판단)

## Global Constraints

- **Phong만(사용자 확정):** 그래프는 Phong 설정일 때만 만든다. PBR은 구현하지 않는다. Flat·Gouraud 포워드 그래프는 R6c다. Depth View도 이번에는 기존 경로다.
- **결과 동일성:** Flat, Gouraud, Phong, Depth View, RT 이미지가 batch5 기준 PNG(`.superpowers/sdd/2026-12-07-engine-refactor-batch5/task1-evidence/`)와 픽셀 차이 0. BasePass samples 14,496.
- **RT off 계약:** RT off면 RayEffects 패스는 그래프에 등록조차 하지 않는다. 레이 백엔드를 초기화·할당·업로드·드로우·디스패치·동기화하지 않는다.
- **레이 패스와 커맨드 리스트:** 레이 백엔드는 GL을 직접 만지므로 그 패스 동안 커맨드 리스트를 닫는다(6묶음 계약). 패스 플래그 `ERDGPassFlags::NoCommandList`(이름은 구현이 정해도 됨)를 두고, 그 패스 앞에서 그래프가 리스트를 닫고 뒤에서 새로 연다. 그 패스의 람다는 `(FRHICommandList&)` 대신 인자 없는 모양을 허용한다.
- **전이 리소스의 안정된 정체성:** 풀은 같은 desc에 같은 실제 텍스처를 돌려준다. 첫 프레임 이후 크기·형식이 그대로면 GL 할당이 늘지 않아야 하고, 레이 백엔드가 G-buffer 이름 변경으로 매 프레임 무효화되지 않아야 한다. 풀은 컨텍스트 세대가 바뀌면 지우지 않고 버린다.
- **계측 의미:** `FMeshGPUCacheStats`, BasePass 전용 `IndexedDrawCalls`/`hardwareDrawCalls`, ray 계측의 의미는 그대로다. G-buffer 할당이 풀로 가면 `primaryResourceAllocations`는 "그 패스 계열이 실제로 만든 GL 이름 수"로 풀 할당을 셈한다. 바뀌는 기대값이 있으면 고치기 전에 보고한다.
- **GL 3.3 하한:** `glGetProgramResource*`(4.3), DSA, GLSL `binding`/`set` 한정자를 쓰지 않는다. 반사는 `glGetProgramiv(GL_ACTIVE_UNIFORMS)`+`glGetActiveUniform`+`glGetUniformLocation`, 텍스처 유닛은 `glUniform1i`로 엔진이 배정한다. set 묶음과 SPIR-V 반사는 V2다.
- **배리어:** GL에는 배리어가 필요 없다. 그래프는 선언에서 전이(이전 접근 → 다음 접근)를 계산해 덤프에 남기고 RHI 호출은 하지 않는다(부르는 곳 없는 RHI 함수를 만들지 않는 07 원칙).
- **람다 캡처:** 값 캡처만. 참조 캡처는 `static_assert`나 리뷰로 막는다(람다는 AddPass를 부른 함수가 끝난 뒤 실행된다).
- **바꾸지 않는 곳:** 레이 백엔드 계열, 폐기 예정 실행기, `USkyHDRI`, 에디터 UI.
- **새 파일**은 여섯 프로젝트·필터 파일 모두에(잠금 `file:myfirstgameengineproject-vcxproj`), 새 폴더는 `OpenglViewer.props` include에. 엔진 .lib를 링크하는 독립 테스트에서 셰이더 정적 등록이 빠지지 않게 한다(06 "정적 등록의 링크 유지").
- **빌드·잠금:** 직렬 MSBuild + `_CL_=/FS`, 잠금 `build:myfirstgameengineproject`, `screen`. 작업자는 커밋하지 않는다.

## Review Focus

1. **두 경로 공존:** Phong은 그래프, Flat·Gouraud·Depth는 기존 경로. 셰이딩을 실행 중 바꿔도(툴바) 자원이 새거나 두 번 할당되지 않아야 한다.
2. **풀 정체성:** 리사이즈 없이 여러 프레임을 돌려도 GL 할당 수가 첫 프레임 뒤로 늘지 않는다. 뷰포트 리사이즈 때만 새로 만든다.
3. **RT 토글:** RT off→on→off에서 off 프레임에 레이 백엔드 호출 0, RayEffects 패스가 덤프에 없음.
4. **외부 리소스:** 뷰포트 `FRenderTarget`을 두 번 들여와도 핸들 하나(`FindExternal*`). Composite가 쓴 결과가 그대로 에디터 `ImGui::Image`에 보인다.
5. **이름 연결 진단:** 파라미터 구조체 이름이 셰이더에 없거나, 셰이더가 요구하는 이름이 구조체에 없으면 PSO 생성 때 진단이 남는다(조용히 0번 유닛에 꽂히지 않는다).

---

## 파일 경계와 순서

| Task | 작업자 | 담당(수정 가능) | 손대지 않음 |
|---|---|---|---|
| 1 RDG 핵심 | W-R | 새 `Engine/Render/RDG/**`, 새 독립 테스트 `Test/RenderGraphTest.cpp`, 여섯 프로젝트 파일·props·독립 테스트 레시피(잠금) | 패스 파일, `FSceneRenderer.*` |
| 4 남은 권고·문서 | W-U | `Engine/RHI/OpenGL/FOpenGLStateScope.*`, `FOpenGLDevice.cpp`, `docs/rendering/hardware-raster-ray-effects.md` | RDG, 패스 파일 |
| 2 Phong 그래프 | W-R | `FSceneRenderer.*`, `UHardwareGBuffer.*`, 패스 파일의 그래프용 진입점, `UHybridPresentationPass.cpp`의 `CompositeHDR` | 셰이더 소스 |
| 3 셰이더 타입·맵·이름 연결 | W-R | 새 `Engine/Render/Shaders/FShaderType*`·`FGlobalShaderMap*`, `Engine/RHI/**`(SetParameters), 패스 파일의 셰이더 사용부, `Test/RenderPerformanceInvariantTest.cpp` | 레이 백엔드 |

- Task 1(W-R)과 Task 4(W-U)는 파일이 겹치지 않아 병렬로 한다. Task 2는 Task 1 다음, Task 3은 Task 2 다음(같은 패스 파일).
- 검수 묶음: **F = Task 1 + 2 + 4**(그래프 핵심과 Phong 그래프), **G = Task 3**(셰이더 맵과 이름 연결). 묶음마다 정식 검수·재확인 뒤 커밋한다.

---

### Task 1: RDG 핵심 (`FRDGBuilder`)

**Files:**
- Create: `Engine/Render/RDG/RenderGraphDefinitions.h`, `RenderGraphResources.h`, `RenderGraphPass.h`, `FRDGBuilder.h/.cpp`, `FRDGResourcePool.h/.cpp`
- Create: `Test/RenderGraphTest.cpp`(독립 테스트, 자체 `main`, GL 없음)
- Modify: 여섯 프로젝트·필터 파일, `OpenglViewer.props`, `Test/RunStandaloneTests.ps1` 레시피

**Interfaces (Produces):**
```cpp
struct FRDGTextureHandle { uint32_t index = UINT32_MAX; bool IsValid() const; };
struct FRDGBufferHandle  { uint32_t index = UINT32_MAX; bool IsValid() const; };
enum class ERDGPassFlags : uint32_t { None=0, Raster=1, NeverCull=2, NoCommandList=4 };
enum class ERDGAccess { Read, Write, DepthRead, DepthWrite };
struct FRDGPassAccess { FRDGTextureHandle texture; ERDGAccess access; ERHILoadOp load; ERHIStoreOp store; };

class FRDGPass { public: virtual ~FRDGPass()=default; virtual void Execute(FRHICommandList*)=0;
                 const std::string& Name() const; ERDGPassFlags Flags() const; const std::vector<FRDGPassAccess>& Accesses() const; };
template<class P, class L> class TRDGLambdaPass final : public FRDGPass { L lambda; /* value member */ };

class FRDGBuilder {
public:
  FRDGBuilder(FRHIDevice& device, FRDGResourcePool& pool, uint64_t contextGeneration);
  FRDGTextureHandle CreateTexture(const FRHITextureDesc& desc, const char* name);
  FRDGTextureHandle RegisterExternalTexture(FRHITexture* texture, const char* name);
  FRDGTextureHandle FindExternalTexture(FRHITexture* texture) const;   // 실제 리소스 포인터로 찾음
  void QueueTextureExtraction(FRDGTextureHandle, FRHITexture** out);
  template<class P, class L> FRDGPass* AddPass(const char* name, const P* params, ERDGPassFlags flags, L&& lambda);
  void Execute(const std::function<std::unique_ptr<FRHICommandList>()>& openCommandList);
  std::string Dump() const;           // 패스 목록(제거 표시), 리소스별 첫/마지막 사용, 전이
  FRHITexture* GetTexture(FRDGTextureHandle) const;  // Execute 중 람다용
};
```
- 파라미터 구조체가 읽기/쓰기를 담는 방식은 구현이 정한다(06은 처음엔 `{이름, handle, 접근}` 목록을 허용). 람다 캡처는 값만.
- Execute 순서는 06 "Execute 순서" 1~5. 컬링 기준: extraction 대상과 외부 리소스에 쓰는 패스, `NeverCull` 패스에서 거꾸로 닿는 패스만 남긴다.
- 전이 리소스는 첫 사용 패스 직전 풀에서 받고 마지막 사용 뒤 풀에 돌려준다. 수명이 겹치지 않으면 같은 desc의 실제 텍스처를 재사용한다.
- `FRDGResourcePool`은 그래프 밖(렌더러)이 소유하고 프레임을 넘어 산다. 같은 desc 요청에 직전 프레임과 같은 실제 텍스처를 돌려준다. 세대가 바뀌면 버린다(Abandon). `Trim`은 이번 범위에서 "N프레임 안 쓰인 desc 해제"만 하고 N은 구현이 정해 보고한다.

- [ ] **Step 1: `Test/RenderGraphTest.cpp`에 실패하는 검사를 쓴다** (GL 없이 가짜 `FRHIDevice`/`FRHITexture`로)
  - 결과에 닿지 않는 패스는 실행되지 않고 덤프에 제거로 표시된다.
  - RT off 시나리오(레이 패스를 등록하지 않음) 덤프에 RayEffects가 없다.
  - 같은 외부 텍스처를 두 번 `RegisterExternalTexture`/`FindExternalTexture` 하면 핸들이 하나다.
  - 수명이 겹치지 않는 같은 desc 전이 텍스처 둘은 실제 텍스처 하나를 공유하고, 겹치면 둘이다.
  - 두 프레임 연속 같은 그래프면 두 번째 프레임에 가짜 디바이스의 `CreateTexture` 호출 0.
  - `NoCommandList` 패스 앞에서 열린 리스트가 닫히고(파괴) 뒤 패스는 새 리스트를 받는다.
  - extraction 포인터가 Execute 뒤 채워진다.
- [ ] **Step 2:** 실행해 실패 확인 → **Step 3:** 구현 → **Step 4:** 통과, 전체 빌드와 `RunStandaloneTests.ps1`, `ScriptPackagingTest.ps1` 통과.

### Task 4: 남은 검수 권고와 문서 (W-U, Task 1과 병렬)

**Files:** `Engine/RHI/OpenGL/FOpenGLStateScope.*`, `Engine/RHI/OpenGL/FOpenGLDevice.cpp`, `docs/rendering/hardware-raster-ray-effects.md`

- [ ] 6묶음 D 권고 #3: `FOpenGLStateScope`가 `GL_READ_BUFFER`를 저장·복원한다(외부 FBO에 depth-only 패스가 들어와도 read buffer가 남지 않게).
- [ ] 권고 #7: `FOpenGLDevice::UpdateTextureAnisotropy`에 `CreateTexture`와 같은 `GLEW_EXT_texture_filter_anisotropic` 확인.
- [ ] 렌더링 가이드의 프레임 흐름(현재 90~104행)을 6묶음 실제 구조로 고친다: RHI 계층(`Engine/RHI`, GL 구현, `FOpenGLStateScope`), `FMeshRenderData` 에셋 소유와 지연 해제, 조기 퇴거 없음, 레이 패스 동안 커맨드 리스트 닫힘. R6b 그래프는 Task 2 뒤 W-R 보고를 받아 지휘자가 한 줄로 덧붙인다.
- [ ] 패스 파일에 남긴 GL 호출 목록(task-3-report의 분류: 업로드 어댑터·Init/Resize FBO 수명·`GL_MAX_*` 질의·공유 Present·폐기 예정 UHybridPass)을 가이드 "남은 직접 GL" 절로 옮긴다.
- 확인: 빌드, 독립 테스트, raster-lighting·render-performance 게이트, Phong 이미지 픽셀 차이 0.

### Task 2: Phong 지연 그래프 (`BuildDeferredPhongGraph`)

**Files:** `Engine/Render/FSceneRenderer.*`, `UHardwareGBuffer.*`, `UHardwareRasterizer.*`·`URasterLightingPass.*`·`UHybridPresentationPass.*`의 그래프 진입점

**Interfaces:**
```cpp
struct FSceneTextures { FRDGTextureHandle GBuffer[8]; FRDGTextureHandle SceneDepth; FRDGTextureHandle SceneColorHDR; };
FSceneTextures AddDepthPrePass(FRDGBuilder&, const FViewInfo&, ...);
void AddBasePass(FRDGBuilder&, const FViewInfo&, FSceneTextures&);
void AddRasterLightingPass(FRDGBuilder&, const FViewInfo&, FSceneTextures&);
void AddRayEffectsPass(FRDGBuilder&, const FViewInfo&, const FSceneTextures&);   // RT on일 때만 부른다, NoCommandList
void AddCompositePass(FRDGBuilder&, const FViewInfo&, const FSceneTextures&, FRDGTextureHandle viewportTarget);
```
(`FViewInfo` 대신 지금 쓰는 요청 구조체를 넘겨도 된다. 이름은 구현이 맞춘다.)

- [ ] `FSceneRenderer`가 셰이딩 Phong·Lit 뷰면 그래프를 만들고 실행, 그 밖은 기존 `passPlan` 스위치. 판정 함수 하나로 모은다.
- [ ] G-buffer 8장과 깊이는 그래프 전이 리소스(풀). 레이 백엔드와 기존 접근자(`UHardwareGBuffer::Texture()` 등)는 그 프레임에 풀이 준 실제 텍스처의 네이티브 핸들을 본다. 기존 경로(Flat·Gouraud·Depth)가 같은 `UHardwareGBuffer`를 쓰면 경로 전환 때 이중 할당·누수가 없게 한다(방법은 구현이 정해 보고).
- [ ] 뷰포트 `FRenderTarget`은 매 프레임 `RegisterExternalTexture`, Composite의 출력.
- [ ] 6묶음 D 권고 #4: `CompositeHDR` 안의 중첩 `FOpenGLStateScope`를 없앤다(그래프가 연 커맨드 리스트가 경계).
- [ ] 그래프 덤프를 진단 로그로 한 번(첫 프레임과 그래프 모양이 바뀐 프레임) 남긴다. 매 프레임 남기지 않는다.
- 확인: 빌드·독립 테스트·GL 게이트 4종·5모드 픽셀 차이 0·samples 14,496, 리사이즈 없는 100프레임에서 GL 할당 증가 0(실측 로그), RT off/on/off 레이 호출 0, Phong↔Gouraud 전환 반복에서 할당 수 안정, 에디터 스크린샷.

### Task 3: 셰이더 타입·셰이더 맵·이름 연결

**Files:** 새 `Engine/Render/Shaders/FShaderType.h/.cpp`, `FGlobalShaderMap.h/.cpp`, `Engine/RHI/FRHICommandList.h`·`OpenGL/FOpenGLCommandList.*`·`FOpenGLDevice.*`, Phong 그래프 패스의 셰이더 사용부, `Test/RenderPerformanceInvariantTest.cpp`

**Interfaces:**
```cpp
// 셰이더 클래스: 소스, 단계, FParameters를 한 곳에. 등록 매크로가 정적 목록에 올린다.
#define DECLARE_GLOBAL_SHADER(T) ...
#define IMPLEMENT_GLOBAL_SHADER(T, source, stage) ...
template<class T> class TShaderRef { public: explicit TShaderRef(const FGlobalShaderMap&); };
// 파라미터 필드 목록: { "uName", offsetof, 종류(Texture/Float/Vec3/Mat4/...) }
// PSO 생성 때 반사 표와 대조해 {offset, location 또는 텍스처 유닛, 종류} 바인딩 표를 만든다.
void FRHICommandList::SetParameters(const FRHIGraphicsPipeline&, const void* params, const FShaderParameterLayout&);
```
- [ ] 엔진 시작(GL 컨텍스트가 생긴 뒤 렌더러 Init) 때 등록된 셰이더를 전부 컴파일해 셰이더 맵에 넣는다. 세대가 바뀌면 다시 만든다.
- [ ] 반사: `GL_ACTIVE_UNIFORMS`/`glGetActiveUniform`/`glGetUniformLocation`. 샘플러는 반사 순서대로 유닛 0..N을 정해 PSO 생성 때 `glUniform1i`로 고정한다. 배열 uniform(`[0]` 접미사)을 처리한다.
- [ ] 진단: 구조체에 있고 셰이더에 없는 이름, 셰이더에 있고 구조체에 없는 이름(활성 uniform 기준), 종류 불일치.
- [ ] Phong 그래프의 패스(Depth, Base, Lighting, Composite)를 셰이더 클래스 + `SetParameters`로 바꾼다. 람다는 셰이더 소스를 들지 않는다.
- [ ] 6묶음 D 권고 #5·#6 흡수: Init에서 만든 파이프라인을 들고 매 프레임 `GetOrCreatePipeline`(소스 문자열 비교)과 `UniformLocation` 조회를 하지 않는다. 같은 라이팅 셰이더를 두 번 만들지 않아 `RenderPerformanceInvariantTest`의 `== 2`로 풀었던 검사를 `== 1`로 되돌린다. 래스터 기술자에 `vertexLayout`·`colorFormats`를 채우고 uniform 설정은 `SetPipeline` 뒤에 한다.
- [ ] Flat·Gouraud·Depth의 기존 경로가 같은 셰이더 소스를 쓰면 결과가 같게 유지한다(필요하면 기존 경로는 그대로 둔다).
- 확인: 빌드·독립 테스트(셰이더 정적 등록이 .lib 링크 테스트에서도 살아 있음)·GL 게이트 4종·5모드 픽셀 차이 0·samples, 이름 불일치 진단 검사 하나(일부러 틀린 이름의 테스트 셰이더).
