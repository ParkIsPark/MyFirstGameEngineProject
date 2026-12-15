# 계획 2-C. 렌더러 패스 분할·렌더 그래프·래스터 기능 (R6a~R6c)

Status: **Implemented**. Passes and the texture render graph are implemented; general buffer and view APIs remain future work. The plan below is historical; see [00-index.md](00-index.md) and the audit for current scope and outstanding verification.

선행: R5(지속 `FScene`·프록시), R6(`FViewportClient` → 하나의 `FSceneRenderer`). R6b는 R6r(RHI 층, [07-rhi.md](07-rhi.md)) 위에 올린다. 그래프·람다는 `gl*`/`vk*`를 직접 부르지 않는다. 자세한 순서는 [03-scene-renderer-threads.md](03-scene-renderer-threads.md).

## 설계 기준: Vulkan (사용자 결정, 2026-12-03)

- 설계 기준은 Vulkan이고 GL은 임시 백엔드다. 그래프와 패스 선언은 Vulkan 개념으로 쓰고, GL 백엔드가 그 선언을 GL 호출로 옮긴다.
- 패스의 읽기/쓰기 선언은 Vulkan 이미지 레이아웃·access mask·파이프라인 스테이지로 바로 바뀌는 형태로 둔다.
- 래스터 패스는 color/depth 어태치먼트 목록(load/store op 포함)을 선언해서 dynamic rendering(`vkCmdBeginRendering`) 한 번으로 매핑되게 한다.
- 리소스 수명은 프레임 안 transient 메모리 재사용(aliasing)을 전제로 계산한다.
- GL에서 배리어는 `glMemoryBarrier`와 FBO 전환으로, Vulkan에서는 이미지 레이아웃 전환(`vkCmdPipelineBarrier2`)으로 바뀐다.

## R6a. 렌더러를 패스로 나누기

사용자가 RDG 도입을 원했다(2026-12-03). 보류했던 "렌더러 패스 구조" 후보([05-render-features.md](05-render-features.md))를 여기로 합쳤다.

- `UWorldRenderer::Render` 흐름: ViewFamily 구성(뷰·쇼 플래그·렌더 설정) → `FSceneRenderer` 생성 → R6b 그래프에 패스 등록 → `Execute`.
- 패스 목록과 지금 코드의 대응:

| 패스 | 지금 코드 | 비고 |
|---|---|---|
| GPU Scene 업로드 | (없음, R5에서 생김) | R5의 프록시 변경분을 올리는 그래프 첫 패스 |
| ShadowDepth | (신규) | R6c (2) |
| PrePass (깊이만) | (신규) | 아래 "PrePass" (결정, 2026-12-03) |
| GBuffer (= BasePass) | `UHardwareRasterizer` → `UHardwareGBuffer` | 깊이 테스트 EQUAL, 깊이 쓰기 끔 |
| Lighting | `URasterLightingPass` | ShadowDepth 결과를 읽음 |
| RayEffects | `FRayEffectsScheduler`/백엔드 | RT off면 등록하지 않음(계약) |
| PathTracing | (신규) | 그래프 구성 시점에 갈라짐: 패스 트레이싱이면 래스터 패스 대신 이 패스를 등록 |
| PostProcess/Composite | composite → `FRenderTarget` | |

- `FScene`은 렌더러가 읽기만 하는 데이터다.
- 셰이딩 분기: Phong/PBR은 패스를 나누지 않고 라이팅 셰이더 퍼뮤테이션 `SHADING_PBR`로 고른다(계획 11, 16 §3.5). Gouraud·Flat은 정점 단계 셰이딩이라 별도 포워드 그래프가 필요하다(R6c (3)).
- 확인: 패스로 나눈 뒤 결과가 같음(스크린샷 비교). RT off 계약(레이 백엔드를 초기화·할당·업로드·드로우·디스패치·동기화하지 않음) 유지.

### 목표 단계 구조 (계획 7·9·10 반영, 2026-12-12)

위 패스 표는 R6a 당시의 분할이다. 최종 목표는 언리얼처럼 **최상위 단계 함수 + 함수 안의 패스**다: `RenderShadowDepthMaps` → `RenderPrePass` → `RenderBasePass` → `RenderDiffuseIndirect` → `RenderLights`(라이트마다 ShadowMask → LightPass) → `RenderReflections` → `RenderTranslucency` → `AddPostProcessingPasses`. RasterLighting·RayEffects·Composite·Present는 이 구조로 흡수된다. 전체 그림과 패스 목록은 [15-unreal-lighting-order.md](15-unreal-lighting-order.md)의 "목표 그래프", 포스트프로세스 안쪽은 [14-postprocess-chain.md](14-postprocess-chain.md).

### PrePass (결정, 2026-12-03, 사용자 "ㅇㅇ")

- BasePass(GBuffer 패스) 앞에 **깊이만 쓰는 PrePass**를 둔다. 정점 셰이더만 쓰고 프래그먼트 셰이더는 없다. 알파 마스크 재질만 FS를 붙여 `discard`한다.
- BasePass는 깊이 테스트 `EQUAL`, 깊이 쓰기 끔. 그러면 BasePass FS는 보이는 픽셀에서만 한 번 돈다(오버드로우 제거).
- 그래프 선언: PrePass가 `SceneDepth`를 `DepthWrite(handle, CLEAR, STORE)`로 쓰고, BasePass는 `DepthRead(handle)`(테스트만, 어태치먼트 load, 쓰기 없음)로 받는다. 핸들은 `FSceneTextures.SceneDepth`로 넘긴다.
- 함께 권장(제 판단으로 같이 넣음): 불투명 물체를 카메라 기준 앞에서 뒤로 정렬해 그린다(PrePass의 early-z 효율).
- 같은 정점 변환을 PrePass와 BasePass가 똑같이 계산해야 `EQUAL`이 깨지지 않는다(두 패스가 같은 정점 셰이더 경로·`invariant gl_Position`을 쓴다. 제 판단으로 덧붙임).
- 포워드 그래프(R6c (3) Gouraud·Flat)도 같은 PrePass 함수를 공유할 수 있다(채택 여부는 구현 때).
- 확인: 결과 이미지 동일(스크린샷), BasePass FS 호출 수 감소(오버드로우 계측 또는 GPU 타이머), 알파 마스크 재질 구멍이 그대로 보임.

## R6b. 렌더 그래프 (RDG식 `FRDGBuilder`)

### 리소스와 핸들

- `CreateTexture/CreateBuffer/CreateSRV/CreateUAV`는 desc만 든 핸들을 돌려준다. 이 시점에는 GPU 메모리가 없다.
- 실제 할당은 `Execute`의 컴파일 단계에서 풀(pool)로 재사용하며 한다. 할당은 `FRHIDevice`의 생성 함수로 한다.
- **핸들은 정수 인덱스이고, 빌더가 가진 레지스트리 배열의 칸을 가리킨다** (사용자가 받아들이고 싶어 한 언리얼 구조, 2026-12-03).
  - 언리얼 근거: 핸들 타입 `TRDGHandle`(`Engine/Source/Runtime/RenderCore/Public/RenderGraphDefinitions.h:344`)와 레지스트리 `TRDGHandleRegistry`(같은 파일 447). 빌더는 `Passes`·`Textures`·`Buffers` 레지스트리를 가진다(`RenderGraphBuilder.h:536-538`).
  - 우리 엔진: `FRDGTextureHandle { uint32 index; }`처럼 타입별 핸들을 두고, `FRDGBuilder`가 `std::vector<FRDGTexture>` 같은 배열을 소유한다. 핸들 타입을 나눠서 텍스처 핸들을 버퍼 자리에 넣는 실수를 컴파일 단계에서 막는다.
  - 프레임이 끝나면 레지스트리를 비운다. 핸들은 그 프레임 안에서만 유효하다.

### 외부 리소스: 들여오기·찾기·내보내기

프레임을 넘어 사는 리소스(TAA 히스토리, 섀도 맵 캐시, 라이트맵, `FScene` GPU 버퍼, 뷰포트 렌더 타깃)는 그래프 밖에서 소유한다. 그래프는 이것들을 세 가지 함수로 다룬다.

| 함수 | 하는 일 | 언제 |
|---|---|---|
| `RegisterExternalTexture/Buffer(풀 리소스)` | 그래프 밖에 있는 실제 리소스를 그래프 핸들로 들여온다 | 프레임 앞(예: 이전 프레임 히스토리를 읽을 때) |
| `FindExternalTexture/Buffer(풀 리소스)` | 같은 실제 리소스가 이번 프레임에 이미 등록됐으면 그 핸들을 돌려준다(없으면 빈 핸들) | 여러 곳이 같은 외부 리소스를 들여올 때 중복 등록을 막음 |
| `QueueTextureExtraction/BufferExtraction(핸들, &출력 포인터)` | `Execute`가 끝난 뒤 그 핸들의 실제 리소스를 그래프 밖 포인터에 넣어 준다 | 이번 프레임 결과를 다음 프레임이 쓰게 할 때(히스토리 저장) |

- **외부 참조를 어떻게 찾나** (사용자 질문, 2026-12-03): 빌더는 "실제 풀 리소스 포인터 → 핸들" 맵을 가진다. `RegisterExternal*`은 이 맵에 넣고, `FindExternal*`은 이 맵에서 찾는다. 즉 이름이나 문자열이 아니라 **실제 리소스의 주소(포인터)** 로 찾는다. 그래서 외부 리소스를 쓰려면 그 리소스의 포인터를 들고 있는 쪽(예: 뷰 상태 `FViewState`의 히스토리 멤버)이 있어야 한다.
- 언리얼 예: TAA가 이전 프레임 히스토리를 `RegisterExternalTexture`로 들여오고, 이번 프레임 결과를 `QueueTextureExtraction`으로 히스토리에 내보낸다(`Engine/Source/Runtime/Renderer/Private/PostProcess/TemporalAA.cpp` 949, 1171 부근).
- 우리 엔진 적용:
  - 뷰포트 렌더 타깃(`FRenderTarget`)은 매 프레임 `RegisterExternalTexture`로 들여와 Composite 패스의 출력으로 쓴다.
  - `FScene`의 GPU 버퍼(R5·R7)도 외부 버퍼로 들여온다.
  - 섀도 맵을 프레임 사이에 재사용하게 되면 그때 extraction을 쓴다. 처음에는 매 프레임 transient로 시작한다.

### 패스 선언과 핸들 전달

- **패스는 람다 안에서 리소스를 찾지 않는다.** 패스 등록 때 파라미터 구조체로 읽기/쓰기를 선언한다:
  - 읽기: `Read(handle)` (셰이더 리소스로 읽음 → Vulkan `SHADER_READ_ONLY_OPTIMAL`).
  - 쓰기: `Write(handle, loadOp, storeOp)` (렌더 타깃·UAV → Vulkan 어태치먼트 또는 `GENERAL`).
  - 깊이: `DepthWrite(handle, loadOp, storeOp)` / `DepthRead(handle)`.
- 메시를 그리는 패스(ShadowDepth, PrePass, BasePass)의 람다는 R7 뒤로 `FScene`에 캐시된 그 패스의 draw 명령 중 보이는 것만 돌며 bind + draw만 한다([03](03-scene-renderer-threads.md) "R7 draw 명령 캐시").
- 그래프는 이 선언만 보고 의존 관계·수명·배리어를 계산한다. 람다는 `Execute` 때 실제 리소스를 받아 그리기만 한다. 람다 시그니처(인자)는 `(FRHICommandList& RHICmdList)`이다. 캡처는 `P` 하나로 고정이 아니라 람다가 쓰는 것을 **모두 값으로** 캡처한다: 파라미터 포인터 `P`, 셰이더 핸들 `VS`·`PS`(셰이더 맵을 가리키는 작은 핸들), 뷰 사각형 같은 작은 값. 참조(`&`) 캡처는 금지한다(람다는 AddPass를 부른 함수가 끝난 뒤 Execute 때 실행된다). 예: `[P, VS, PS](FRHICommandList& RHICmdList)`(정정 2026-12-04, 사용자 지적 "vs ps는 캡쳐를 안하는 것 같아서"). 배리어·렌더패스 시작/끝도 그래프가 같은 커맨드 리스트에 기록한다.
- 패스 함수 모양: `AddXxxPass(GraphBuilder, View, 입력) → 출력`. 안에서 `GraphBuilder.AddPass(이름, 파라미터(읽기/쓰기 선언), 람다)`로 등록한다.
- 패스끼리는 핸들을 **돌려주는 구조체**로 넘긴다. 예: `FSceneTextures { SceneColor, SceneDepth, GBufferA, GBufferB, ... }`를 GBuffer 패스가 채워 돌려주고, Lighting·PostProcess가 받아 쓴다. 전역 조회 테이블을 두지 않는다.

### 파라미터 이름 → 셰이더 슬롯 자동 연결 (결정, 2026-12-04, 사용자 "ㅇㅇ 그렇게 하자", C08 공부 중)

파라미터 구조체는 두 가지 일을 겸한다(언리얼 `BEGIN_SHADER_PARAMETER_STRUCT`와 같다): ① 그래프가 읽기/쓰기를 보고 의존·배리어를 계산(위 절), ② 실행 때 각 필드를 셰이더의 `(set, binding)`에 꽂기. ②를 사람이 C++에 번호로 맞춰 적지 않고 **이름으로** 연결한다.

- 번호는 **셰이더 컴파일러가 정한다**(결정 갱신, 2026-12-04, 사용자 "방법 B가 좋을 것 같은데"). 셰이더 소스에는 `binding`을 적지 않고, shaderc 자동 배정(`-fauto-bind-uniforms` 상당 옵션)이 번호를 매긴다. `set`은 빈도별 묶음이라 셰이더에 직접 적는다(제 판단, 아래 set 줄). 엔진은 번호를 컴파일 결과에서 **읽어 온다**. 언리얼도 HLSL에 보통 번호를 적지 않고 컴파일러 배정 결과로 `FShaderParameterMap`을 만든다.
- **이름 찾기는 셰이더 로드 때 한 번**(결정, 2026-12-04, 사용자 "ㅇㅇ 언리얼 엔진의 방향을 따라가는걸로"): 셰이더 객체를 만들 때 파라미터 구조체의 필드마다 반사 표에서 이름을 찾아 `{구조체 안 byte offset, set, binding, 종류}` 목록(바인딩 표)으로 저장한다. Execute는 문자열 비교 없이 이 목록만 돌며 구조체의 값을 읽어 꽂는다. 언리얼 경로: `SHADER_USE_PARAMETER_STRUCT` 생성자(RenderCore `ShaderParameterStruct.h:55`) → `FShaderParameterBindings::BindForLegacyShaderParameters`(`ShaderParameterStruct.cpp:251`) → 필드마다 `FShaderParameterMap::FindParameterAllocation(이름)`(`:167`, `ShaderCore.cpp:1060`) → `FParameter{BufferIndex, BaseIndex, ByteOffset, ByteSize}` 저장. Execute 때 `SetShaderParameters`(`ShaderParameterStruct.h:366`)가 그 목록을 돈다.
- 꽂는 방식: 텍스처·버퍼·유니폼 버퍼는 이미 GPU에 있는 자원을 디스크립터로 **가리키기만** 하고, 구조체의 작은 낱개 값(float·vec·행렬)은 draw마다 임시(링) 유니폼 버퍼에 **복사한 뒤** 그 버퍼를 가리킨다(언리얼 Vulkan `UpdatePackedUniformBuffers`, `VulkanPipelineState.cpp:172`). 우리 계획의 "상수는 슬롯마다 링 버퍼"([07](07-rhi.md))와 같은 자리다.
- 컴파일은 Execute가 아니라 **셰이더 로드 때**(엔진 시작·셰이더 첫 사용·리로드) 한 번 하고 SPIR-V와 반사 표를 디스크에 캐시한다. Execute는 이미 만들어진 PSO를 고르고 꽂기만 한다([10](10-vulkan-migration.md) "셰이더 파이프라인", [07](07-rhi.md) PSO 캐시).
- 셰이더를 SPIR-V로 컴파일한 직후 SPIRV-Reflect(또는 SPIRV-Cross)로 "리소스 이름 → (set, binding, 종류: UBO·SSBO·샘플 텍스처·스토리지 이미지)" 표를 뽑아 셰이더 객체에 붙인다. 디스크 SPIR-V 캐시를 쓰면 표도 같이 캐시한다.
- 파라미터 구조체의 필드는 이름을 갖는다. 처음에는 `{ "GBufferA", handle, Read }` 같은 목록으로 시작하고, 필드가 많아지면 언리얼식 선언 매크로로 바꾼다. 패스 코드는 번호를 모른다.
- 패스 람다는 셰이더 코드를 들고 있지 않다. 람다는 PSO(셰이더가 꽂힌 완성품)를 골라 묶고 draw한다. Execute 때 엔진이 그 PSO의 셰이더 표로 이름을 번호로 바꿔 디스크립터를 쓴다(쓰기 방식은 [07](07-rhi.md)의 슬롯 풀 리셋, R7 뒤 bindless).
- 검사: 구조체 이름이 셰이더 표에 없거나 종류가 다르면 PSO를 만들 때 진단을 남긴다. 셰이더가 요구하는데 구조체에 없는 이름도 진단한다.
- 셰이더에서 binding 번호를 바꿔도 이름이 같으면 패스 코드는 그대로다.
- ~~set 0 뷰·1 재질·2 패스 입력의 묶음 약속은 유지한다(바뀌는 빈도별로 다시 바인딩하는 양을 줄이는 목적). 자동화하는 것은 각 set 안의 번호 연결뿐이다.~~ → 2026-12-07 사용자 결정으로 set은 단계별(정점 0, 프래그먼트 1, 언리얼 비-bindless 방식)이고 set·binding 모두 빌드 단계가 매긴다. 이름 → (set, binding) 연결은 그대로 반사 표로 한다([10](10-vulkan-migration.md) 셰이더 파이프라인).
- GL 백엔드가 남아 있는 동안에는 같은 표로 UBO 바인딩 포인트·텍스처 유닛을 정한다(`glGetProgramResource*`로 확인 가능).

### 셰이더 타입 등록 + 셰이더 맵 (결정, 2026-12-04, 사용자 "ㅇㅇ 그렇게 가자", C08 공부 중)

패스 코드가 셰이더를 **C++ 타입으로** 가리키게 한다(언리얼 `FGlobalShader` + `TShaderMapRef`).

- 셰이더마다 클래스 하나: 소스(지금은 C++ 내장 문자열, 나중에 파일 경로), 진입 함수, 단계(VS/PS/GS/CS), 파라미터 구조체 `FParameters`를 한 클래스에 묶는다. 셰이더와 파라미터 구조체의 짝이 어긋날 수 없다.
- 등록 매크로(언리얼 `IMPLEMENT_GLOBAL_SHADER`, RenderCore `GlobalShader.h:416`)가 정적 등록 목록에 그 타입을 올린다. 언리얼은 매크로가 만든 전역 정적 객체 `FShaderTypeRegistration`(`Shader.h:1868`)의 생성자가 `main` 전에 자기를 목록에 넣고, PreInit에서 `FShaderTypeRegistration::CommitAll()`(`LaunchEngineLoop.cpp:3177`)로 확정한 뒤 `CompileGlobalShaderMap`이 그 목록을 돌며 컴파일한다.
- 정적 등록의 링크 유지(제 판단, 2026-12-04 정정): 정적 라이브러리(.lib)에서는 아무도 참조하지 않는 .obj가 통째로 안 끌려와 그 안의 전역 등록 객체가 사라질 수 있다. 우리 프로젝트에서 실행 파일(Template의 Editor/Game, Test)은 엔진 .cpp를 직접 컴파일하므로(`Template.vcxproj`·`Test.vcxproj`의 `ClCompile`) 이 문제가 없다. `bin/Engine.lib`를 링크하는 쪽(현재 `RunStandaloneTests.ps1`)만 해당하며, 거기에 `/WHOLEARCHIVE:Engine.lib`를 주거나 셰이더 .cpp마다 강제 참조 심볼(`/INCLUDE:`)을 두면 된다. 따라서 언리얼처럼 매크로 정적 등록(`IMPLEMENT_SHADER_TYPE` 류)을 그대로 쓴다. 언리얼도 모듈이 DLL이라 모든 .obj가 링크돼 같은 이유로 안전하다.
- 엔진 시작 때 등록된 전역 셰이더를 전부 컴파일(디스크 캐시가 있으면 읽기만)해 **셰이더 맵**(타입 → 컴파일된 셰이더 객체: SPIR-V 모듈 + 반사 표 + 바인딩 표)에 넣는다(언리얼 `CompileGlobalShaderMap`, `LaunchEngineLoop.cpp:3331`; `GetGlobalShaderMap`, `GlobalShader.h:342`).
- 패스는 `TShaderRef<FBlurPS> PS(ShaderMap)`처럼 타입으로 꺼낸다(언리얼 `TShaderMapRef`, `Shader.h:2824`). 이름 문자열 조회가 없어 오타는 컴파일 에러다.
- 꺼낸 셰이더를 파이프라인 주문서(`FPipelineDesc`: VS·PS(·GS) + 블렌드·래스터·깊이 + 토폴로지 + 타깃 포맷)에 넣고 `SetPipeline` → [07](07-rhi.md) ③-6 `GetOrCreatePipeline`으로 PSO를 찾거나 만든다. 그다음 `SetParameters(PS, *P)`가 위 절의 바인딩 표대로 꽂는다.
- 머티리얼 셰이더(재질마다 다른 BasePass 셰이더)는 이번 범위가 아니다. 지금은 재질이 셰이더 코드를 바꾸지 않고 값·텍스처만 바꾸므로 전역 셰이더 맵 하나로 충분하다. 재질 그래프가 생기면 재질별 셰이더 맵을 따로 정한다.
- 퍼뮤테이션(같은 셰이더의 `#define` 변형, 예: Nanite.cpp의 `USE_GEOMETRY_SHADER` bool)은 필요해질 때 셰이더 클래스에 넣는다(제 판단, 처음엔 없음).

패스 모양(계획 기준 스케치):

```cpp
FBlurPS::FParameters* P = Graph.AllocParameters<FBlurPS::FParameters>();
P->InputTexture = sceneColor;                       // 읽기 선언
P->RenderTargets[0] = FRenderTargetBinding(outTex, ELoad::DontCare); // 쓰기 선언
TShaderRef<FFullscreenVS> VS(ShaderMap);
TShaderRef<FBlurPS>       PS(ShaderMap);
Graph.AddPass("Blur", P, ERDGPassFlags::Raster, [P, VS, PS](FRHICommandList& Cmd) {
    FPipelineDesc desc;  desc.vs = VS; desc.ps = PS;
    desc.blend = EBlend::Opaque; desc.depthTest = false; desc.topology = ETopology::TriangleList;
    Cmd.SetPipeline(desc);
    Cmd.SetParameters(PS, *P);
    Cmd.Draw(3);
});
```

### 패스 객체 구조: 템플릿 람다 패스 + 타입 지우기 (결정, 2026-12-04, 사용자 "템플릿으로 람다를 … 공통조상 … 으로 받아놓고 그것의 기능인 execute로 받는거구나. 우리도 비슷하게 만들자")

언리얼 RDG와 같은 모양이다.

```cpp
class FRDGPass                                   // 부모: 이름·파라미터·플래그
{
public:
    virtual ~FRDGPass() = default;
    virtual void Execute(FRHICommandList& RHICmdList) = 0;
    // Name, ParameterStruct(읽기/쓰기 선언), Flags
};

template <typename ParameterStructType, typename ExecuteLambdaType>
class TRDGLambdaPass final : public FRDGPass     // 자식: 람다를 값으로 멤버 저장
{
    ExecuteLambdaType ExecuteLambda;             // std::function 아님
    void Execute(FRHICommandList& RHICmdList) override { ExecuteLambda(RHICmdList); }
};

class FRDGBuilder                                // 일반 클래스
{
public:
    template <typename ParameterStructType, typename ExecuteLambdaType>
    FRDGPass* AddPass(const char* Name, const ParameterStructType* Parameters,
                      ERDGPassFlags Flags, ExecuteLambdaType&& ExecuteLambda);
private:
    std::vector<FRDGPass*> Passes;               // 타입이 지워진 부모 포인터 목록
};
```

- `FRDGBuilder`는 일반 클래스이고 `AddPass`만 함수 템플릿이다. `AddPass` 안에서 `TRDGLambdaPass<P, L>`을 만들어 `FRDGPass*`로 `Passes`에 넣는다(타입 지우기). `Execute` 때는 `Pass->Execute(CmdList)`만 부른다.
- 람다는 사실상 이름 없는 함수 객체라서 타입마다 다르다. 자식 템플릿이 그 타입을 그대로 멤버로 들고, 공통 부모가 가상 함수 하나로 감싼다.
- 이유:
  - 패스 객체 한 번 할당에 람다(캡처 포함)가 같이 들어간다. `std::function`은 캡처가 크면 따로 힙 할당한다.
  - 람다 타입이 `AddPass`까지 살아 있어서 시그니처·캡처를 컴파일 때 검사할 수 있다(`static_assert`).
  - 호출은 가상 호출 한 겹이다.
- 패스 메모리(제 판단): 처음에는 프레임마다 `std::vector<std::unique_ptr<FRDGPass>>`로 소유하고, 패스가 많아져 할당이 문제되면 프레임 단위 선형 할당기로 바꾼다(언리얼은 `Allocators.Root.AllocNoDestruct`).
- **람다 시그니처(인자)는 `(FRHICommandList&)` 하나로 시작**한다(캡처는 위 "패스 선언과 핸들 전달"대로 필요한 것 전부 값 캡처)(제 판단, 공부 스레드 제안을 받음). 언리얼 `TLambdaTraits`는 람다 모양(커맨드 리스트만 / 패스 포인터 포함 / `FRDGAsyncTask` 포함)으로 Inline·Async 실행을 가른다. 우리는 병렬 패스 기록(R7.5 (3))이나 async compute를 넣을 때 그 분기를 더한다. `FRDGPass` 인터페이스는 그대로라 나중에 더해도 패스 코드는 안 바뀐다.
- 언리얼과 다른 점: 언리얼 `FRDGPass::Execute`는 빈 기본 구현의 `virtual`이고 인자가 `FRHIComputeCommandList&`다(그래픽 커맨드 리스트로 캐스팅). 우리는 커맨드 리스트가 하나라 순수 가상 + `FRHICommandList&`로 둔다.
- 언리얼 근거(직접 확인, `Source/Runtime/RenderCore/`):
  - `Public/RenderGraphPass.h:217` `class FRDGPass`, `:382` `virtual void Execute(FRHIComputeCommandList&)`.
  - `:571` `class TRDGLambdaPass : public FRDGPass`, `:582-644` `TLambdaTraits`(람다 모양 분기), `:674-698` `ExecuteLambdaFunc`, `:700` `Execute ... override`, `:713` `ExecuteLambdaType ExecuteLambda;`(값 멤버).
  - `Public/RenderGraphBuilder.h:221` `AddPass` 템플릿 선언. `Public/RenderGraphBuilder.inl:249-271` `AddPassInternal`(자식 생성 → `FRDGPass*` → `Passes.Insert`).
  - `Private/RenderGraphBuilder.cpp:3595` `Pass->Execute(RHICmdListPass)`.

### Execute 순서

1. 결과(외부로 내보내는 리소스와 백버퍼/뷰포트 타깃)에 쓰이지 않는 패스를 제거한다(culling). 예: RT off면 RayEffects가 아예 등록되지 않고, 디버그 뷰에서 안 쓰는 패스는 빠진다.
2. 리소스 수명(첫 사용~마지막 사용 패스)을 계산하고, 겹치지 않는 transient 리소스끼리 메모리를 재사용한다.
3. 패스 사이 배리어를 선언에서 자동으로 만든다.
4. 패스 순서대로 람다를 실행한다.
5. 큐에 넣은 extraction을 외부 포인터에 채운다.

### 확인

- 같은 장면이 R6a와 같은 결과(스크린샷).
- 그래프 덤프(패스 목록, 리소스별 수명, 제거된 패스)를 로그로 출력.
- RT off에서 RayEffects 패스가 그래프에 없음.
- 같은 외부 리소스를 두 번 들여와도 핸들이 하나(`FindExternal*` 동작).

## R6c. 래스터 기능 (사용자 결정, 2026-12-03)

### (1) Backface Culling

- 컬링은 **Backface Culling**이다(오클루전 컬링 아님). Vulkan 파이프라인 `cullMode`, GL은 `GL_CULL_FACE`.
- 지금은 일부러 꺼 둠: `Engine/Render/UHardwareRasterizer.cpp:776`. 이유는 음수 스케일로 뒤집힌 메시와 감김 순서(winding)가 제각각인 임포트 에셋.
- 그래서 함께 넣을 것:
  - 인스턴스 행렬의 행렬식(determinant)이 음수면 front face를 뒤집는다.
  - 재질에 양면(two-sided) 플래그. 평면·유리처럼 양쪽이 보여야 하는 것.
  - 임포트 때 감김 순서 정리.
- 제 추천(미확정): CPU 절두체 컬링(프록시 바운드 vs 카메라 절두체)을 같이 둔다.

### (2) 섀도 맵

- `ShadowDepth` 패스: 라이트 시점 깊이 한 장. 방향광은 정사영, 이후 CSM. 점광원은 큐브맵.
- 결과 텍스처를 `Lighting` 패스가 `Read`로 받아 깊이 비교한다.
- 지금의 RT 그림자(RayEffects)는 RT를 켰을 때의 고급 옵션으로 남긴다(제 판단, 사용자가 빼라고 하면 제거).

### (3) 정점 조명 모드 (Gouraud·Flat)

- `Render()` 앞단에서 디퍼드 그래프 대신 포워드 그래프 빌드 함수(`BuildForwardGraph`)를 탄다. 정점 단계에서 조명을 끝내야 해서 G-buffer 경로와 맞지 않기 때문이다.
- 그림자·후처리 같은 공통 패스는 `AddShadowDepthPasses`, `AddPostProcessPasses`처럼 두 그래프가 같은 함수를 공유한다.
- CLAUDE.md 계약 "Flat, Gouraud, Phong은 서로 다른 셰이딩 단계를 유지한다"를 이 구조로 지킨다.
- 포워드 모드에서는 RT를 켤 수 없다(결정, 2026-12-07 사용자). 색이 VS·FS에서 이미 정해지고 RayEffects는 G-buffer를 읽으므로, 포워드 그래프는 RayEffects·PathTracing을 등록하지 않고 RT off 계약을 지킨다. RT 설정 UI는 포워드 모드에서 비활성으로 두고, 저장된 RT 값은 지우지 않되 실행 시 off로 취급한다(제 판단).

### 확인

- 뒷면이 그려지지 않음(삼각형 수 Stats).
- 음수 스케일 메시와 양면 재질이 그대로 보임(스크린샷).
- RT off에서 그림자가 보임(스크린샷).
- Gouraud 모드가 포워드 그래프로 그려짐(그래프 덤프 + 스크린샷).
