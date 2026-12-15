# 엔진 리팩토링 계획: 목차·결정 기록·단계 순서

Status: **Implementation and verification in progress** (2026-12-15). The stage table and decisions below are historical; use the current stage map and audit for outstanding work.

이 폴더는 원래 한 파일이던 `../2026-12-03-engine-refactor-plans.md`를 주제별로 나눈 것이다. 그 파일은 이제 이 목차를 가리키기만 한다. 계획이 바뀌면 **이 파일의 결정 기록을 먼저 고치고**, 그다음 해당 주제 파일을 고친다.

## Current stage map

EditorGrid ruling (2026-12-15): retain the existing separate EditorGrid pass before `AddPostProcessingPasses` in both renderer branches, preserving established images (plans 10 and 9). The grid writes HDR scene color, so subsequent post effects still process it. This supersedes the earlier proposed pass ownership recorded below; it does not change code.
The grid pass reads scene depth and blends into `SceneColorHDR`; exposure, tonemapping and enabled filters operate on the combined result.

- Plans 1-10: basic shapes, loop/components, RHI/Vulkan, render graph, tessellation, landscapes, post-processing and lighting are implemented. General splines and graph buffer/view APIs remain future work.
- [Plan 11: PBR](../../plans/2026-12-13-engine-batch2-plan11-pbr.md): materials and lighting implemented; visual checks and limits remain in the audit.
- [Plan 12: Game UI](../../plans/2026-12-14-engine-plan12-game-ui.md): runtime widgets implemented; authoring and asset serialization remain future work.
- [Plan 13: Game module](../../plans/2026-12-14-engine-plan13-game-module.md): build, DLL reload and reflection implemented; see the [current contract](18-game-module-hot-reload.md).
- [Plan 14: Editor hooks and subsystems](../../plans/2026-12-15-engine-plan14-editor-hooks-subsystems.md) and [Plan 15: Lua](../../plans/2026-12-15-engine-plan15-lua-bindings.md): runtime paths implemented; interactive editor and device verification remain separate. See the [Lua API](17-lua-scripting.md).

## 읽는 순서

| 파일 | 내용 | 단계 |
|---|---|---|
| [01-basic-shapes.md](01-basic-shapes.md) | 기본 도형을 구운 `.mesh` 공유 에셋으로, FBX 여러 파트 합치기, 슬라이더 | 계획 1 |
| [02-loop-tick-components.md](02-loop-tick-components.md) | 목표 구조 전체 그림, 루프·틱 순서·입력·틱 그룹·CVar·push식 dirty·컴포넌트 계층 | R0~R4.5 |
| [03-scene-renderer-threads.md](03-scene-renderer-threads.md) | 지속 FScene·프록시, ViewportClient, 메시 섹션, 인스턴싱, 스레드 분리, 기존 계약 | R5~R8 |
| [06-render-graph.md](06-render-graph.md) | 렌더러 패스 분할, 렌더 그래프(핸들·레지스트리·외부 리소스·Read/Write 선언), Backface Culling·섀도 맵·Gouraud 포워드 그래프 | R6a~R6c |
| [07-rhi.md](07-rhi.md) | RHI 층 원칙·구성·RDG 연결·뷰포트·순서, 이후 Vulkan 백엔드 | R6r, Vulkan |
| [10-vulkan-migration.md](10-vulkan-migration.md) | GL → Vulkan 이전 계획: ③을 V0~V8로 나눔, 셰이더 파이프라인(SPIR-V·set/binding·푸시 상수), 포맷·sRGB, 리드백, ImGui 백엔드, 레이 백엔드, 검증 장면, GL 제거 시점 | Vulkan |
| [08-game-ui.md](08-game-ui.md) | 게임 UI `FWidgetApplication`(UMG/Slate 축소판): 별도 틱·자기 시계, 입력 버블링, 위젯 계층, 위젯 편집기, 씬 그래프 뒤 UIRenderer, SDF 쿼드 셰이더 | UI1 |
| [09-math-utility.md](09-math-utility.md) | 수학 유틸리티 `FMath`: glm을 감싼 정적 함수, Lerp·Clamp·CubicInterp·SmoothStep·FInterpTo 등 | 계획 6 |
| [04-lecture-roadmap.md](04-lecture-roadmap.md) | 고컴그 강의 목차 → 엔진 기능, 곡선 기반 오브젝트·기본 도형 늘리기 후보 | 계획 3 (재료) |
| [05-render-features.md](05-render-features.md) | 지금 렌더 순서, Vulkan 대응표, 라이트맵·PBR 후보 | 계획 4 (재료) |
| [12-hardware-tessellation-displacement.md](12-hardware-tessellation-displacement.md) | 하드웨어 테셀레이션 + displacement, RT BVH 교체, GPU 클릭 선택, 포워드 반투명, 거리·그림자 컬링 | 계획 7 |
| [13-bspline-landscape.md](13-bspline-landscape.md) | B-스플라인 높이 곡면 랜드스케이프 `ULandscapeComponent`: 높이 제어점 격자 → 텐서곱 3차 B-스플라인 곡면 메시, 에디터 제어점 편집, Bake to Mesh | 계획 8 |
| [14-postprocess-chain.md](14-postprocess-chain.md) | GPU 포스트프로세스 패스 체인(언리얼 `PostProcessing.cpp` EPass 축소판): 효과마다 풀스크린 커널 패스, RDG 텍스처 체인, Bloom·AutoExposure·Tonemap·FXAA, 볼륨이 섞는 `FPostProcessSettings`, 내장 필터 목록(Post Process Material 자리) | 계획 9 |
| [15-unreal-lighting-order.md](15-unreal-lighting-order.md) | 라이팅을 언리얼 순서로: 그림자 마스크 먼저 → 라이트가 SceneColor에 가산, GI·반사도 단계별 가산, `LightingDirect` 중간 텍스처와 Composite 제거, RayEffects를 쓰임새별로 나눔 | 계획 10 |
| [16-pbr-materials.md](16-pbr-materials.md) | PBR 재질: 강의 C15 식(GGX·Cook-Torrance G·Schlick, r = Roughness), 재질 속성 한 벌(BaseColor·Metallic·Roughness·Normal·AO·Micro Occlusion·Emissive), Phong 모드는 변환식 + 정규화 `D_blinn`, Phong/PBR은 `SHADING_PBR` 퍼뮤테이션, 셰이더 두 층(BRDF·ShadingModels), 텍스처·IBL·방향광 | 계획 11 |

## 전체 단계 순서

각 단계는 따로 빌드·확인할 수 있고, 렌더 결과 불변이 기본이다.

| 순서 | 단계 | 한 줄 요약 | 파일 |
|---|---|---|---|
| 0 | 계획 1 | 기본 도형 `.mesh` 굽기 + 모든 메시가 `UMesh::Resolve` 한 경로 | 01 |
| 1 | R0 | `FEngineLoop`·`GuardedMain` 추출, PollEvents를 프레임 앞으로 | 02 |
| 2 | R1 | 가변 스텝(`UWorld::Tick(Δt)` 1번, Δt 상한 0.1초), `Engine::Tick` 순서 하나로, PIE Tick을 `Render()` 밖으로, UI BeginFrame/EndFrame 분리 | 02 |
| 3 | R2 | `FInputState` 스냅샷 + 자유 비행 카메라 | 02 |
| 4 | R3 | `FTickTaskManager`·`FTickFunction`(StartFrame/RunTickGroup/EndFrame), 틱 그룹(기본 PrePhysics, 액터별 지정), 물리 틱 함수(StartPhysics 그룹), 틱커블, 틱 옵션(TickInterval·일시정지·Time Dilation), 월드 타이머·월드 서브시스템 | 02 |
| 5 | R4 | `FConsoleManager` + CVar 전역 dirty → 프레임 앞 sink 1회 | 02 |
| 6 | R4.5 | 월드 행렬 즉시 계산(lazy 캐시 제거), 컴포넌트 계층(`USceneComponent → UPrimitiveComponent → Mesh/Shape`), 루트 포인터, dirty 함수는 `UActorComponent` | 02 |
| 7 | R5 | `EnqueueRenderCommand`(즉시 실행), 지속 `FScene` + 프록시 + `SendAllEndOfFrameUpdates`(push식 dirty만) | 03 |
| 8 | R6 | `FViewportClient`(UI 밖 렌더) → 하나의 `FSceneRenderer` | 03 |
| 9 | R6a | 렌더러를 패스로 나누기 + 깊이 PrePass | 06 |
| 10 | R6r | 얇은 RHI 층(`FRHIDevice`·`FRHICommandList`·`FRHIViewport`) + GL 구현, 패스가 GL을 직접 부르지 않게 | 07 |
| 11 | R6b | 렌더 그래프 `FRDGBuilder` | 06 |
| 12 | R6c | Backface Culling, 섀도 맵, Gouraud/Flat 포워드 그래프 | 06 |
| 12a | UI1 | 게임 UI 첫 단계(`FWidgetApplication`, 입력 버블링·포커스, 기반 UWidget/UPanelWidget/UContentWidget + 캔버스·이미지·텍스트·버튼·진행바·슬라이더, SDF). 2단계 위젯과 위젯 편집기는 그 뒤 | 08 |
| 13 | R6.5 | 메시 섹션 표(`.mesh`에 섹션 추가, BasicShapes 다시 굽기) | 03 |
| 14 | R7 | draw 명령 캐시 + 인스턴스 데이터 분리 + instanced draw | 03 |
| 15 | R7.5 | 게임 스레드 / 렌더 스레드 분리(렌더 명령 큐, `FFrameEndSync`식 펜스) | 03 |
| 16 | R8 | 오디오 자리(빈 서브시스템) | 03 |
| 이후 | Vulkan 백엔드 | `Engine/RHI/Vulkan/` 구현, 백엔드 스위치로 GL과 같은 장면 비교. 하위 단계 V0~V8 | 07, 10 |
| 이후 | 계획 10 (L1~L3) | 조명을 언리얼 4단계로: `RenderDiffuseIndirect` → `RenderLights`(라이트마다 ShadowMask → LightPass) → `RenderReflections`, `LightingDirect`·RayEffects 덩어리·Composite 제거. L1(RT off) → L2(RT 그림자) → L3(GI·반사) | 15 |
| 이후 | 계획 9 (P1~P7) | `AddPresentPass` → `AddPostProcessingPasses`(Tonemap 한 패스가 지금 Present 일), 설정·필터·Bloom·AutoExposure·FXAA·볼륨. 계획 10과 독립이지만 P1은 Composite 제거(L3) 뒤에 하면 조명 끝 지점이 한 번만 바뀜(제 판단) | 14, 05 |
| 이후 | 계획 7 (1~6) | 하드웨어 테셀레이션 + displacement(Shadow·PrePass·Base에 테셀 변형, 같은 TCS/TES), RT BVH 교체 + 구운 메시, Identity 장 GPU 클릭 선택, 포워드 반투명, 거리·그림자 컬링. 깊이 패스 안만 바뀌어 계획 9·10과 독립. 반투명 자리는 계획 10 뒤 `RenderTranslucency` | 12 |
| 이후 | 계획 8 | B-스플라인 높이 곡면 랜드스케이프(`ULandscapeComponent`). `TBSpline`·`ComputeBasis`(09) 뒤 | 13, 09 |

제안한 첫 구현 묶음: 계획 1 + R0~R2 (사용자 확인 전).

## 결정 기록

표기: **확정** = 사용자가 직접 정함. **제 판단** = 사용자가 정하지 않아 제가 정한 기본값(사용자가 바꾸라고 하면 바꿈). **제안** = 사용자 답을 기다림. **미승인** = 재료로만 둠.

### 진행 방식

| 날짜 | 내용 | 상태 |
|---|---|---|
| 2026-12-02 | 오늘은 계획만 짠다. 구현은 사용자가 시작하라고 할 때 | 확정 |
| 2026-12-03 | 문서가 길어지면 나눠도 된다. 정확한 기록과 좋은 계획이 우선 | 확정 |
| 2026-12-02 | **예전 월드·저장 형식 호환은 챙기지 않는다.** 이전·버전 분기 코드를 넣지 않고, 저장소 안 월드 파일·테스트 픽스처만 새 형식으로 다시 만든다. `.mesh` 형식 변경도 같다 | 확정 |

### 계획 1. 기본 도형·메시 에셋

| 날짜 | 내용 | 상태 |
|---|---|---|
| 2026-12-02 | 기본 도형(Cube·Sphere·Plane)을 `.mesh`로 구워 `Engine/Content/BasicShapes/`에 둔다. 가상 경로 `/Engine/BasicShapes/*.mesh` | 확정 |
| 2026-12-02 | 스폰·임포트·월드 로드가 모두 `UMesh::Resolve(ref)` 한 경로 | 확정(요청 자체) |
| 2026-12-02 | 도형 파라미터 슬라이더는 A안: 구운 에셋 액터도 슬라이더를 띄우고, 바꾸면 그 액터만 절차 생성 ref로, 기본값이면 구운 ref로 복귀. 구·큐브·평면 모두 | 확정 |
| 2026-12-02 | 트랜스폼(Scale)으로 늘리면 model 행렬만 바뀌고 VBO는 공유 유지. 생성 파라미터를 바꿀 때만 새 메시 | 확정(사용자 질문에 대한 설명, 그대로 받아들임) |
| 2026-12-02 | FBX 여러 파트는 합쳐서 메시 하나 + 섹션(언리얼 스태틱 메시 방식) | 확정 |
| 2026-12-02 | 원본 FBX를 따로 보관하지 않음(도형 원본은 생성 코드) | 제 판단 |
| 2026-12-02 | 파일이 없으면 `Resolve` 안에서 경고 + 같은 값 절차 생성 폴백 | 제 판단(Neon 권고 반영) |
| 2026-12-02 | Neon 차단 지적 1-a~1-e(캐시 키 정규화, FBX 노드 변환, 슬롯 텍스처 리로드, 엔진 루트 매크로, 굽기 도구 `Tools/BakeBasicShapes`·`FEnginePaths`는 `Engine/Core`) 반영 | 반영 완료 |

### 계획 2. 루프·틱·입력·컴포넌트 (R0~R4.5)

| 날짜 | 내용 | 상태 |
|---|---|---|
| 2026-12-02 | 목표 루프: main → GuardedMain → FEngineLoop → Engine::Tick(CVar sink → 엔진 서브시스템 → World.Tick → SendAllEndOfFrameUpdates → ViewportClient Draw → FSceneRenderer → 오디오) | 확정(요청 자체) |
| 2026-12-02 | 인스턴스 데이터를 공유 메시 버퍼와 분리 | 확정(요청 자체) |
| 2026-12-02 | 입력은 자유 비행(스펙테이터) 카메라부터 | 확정 |
| 2026-12-02 | `UScriptSubsystem` Tick: 지금은 Tick이 없고(Lua는 컴포넌트 Tick에서 돔), 엔진 서브시스템 단계에 자리만 둔다 | 사용자 질문에 설명함 |
| 2026-12-02 | 틱 그룹 기본값 PrePhysics, 액터가 자기 틱 그룹을 지정해 등록 | 확정 |
| 2026-12-03 | ~~물리 스텝: 솔버 안 for문, 모드(가변/서브스텝/고정)와 accumulator는 솔버가~~ → 사용자 정정으로 철회(아래 "월드 틱 루프") | 철회 |
| 2026-12-03 | ~~월드 틱 루프: `Engine::Tick`의 for문 + accumulator로 `UWorld::Tick(TickDelta)` 0~N번(언리얼 PIE 고정 틱)~~ → 검토 후 보류. 기록은 02의 "검토 후 보류: 고정 틱" | 보류 |
| 2026-12-03 | **가변 스텝, for문 없음**: 프레임마다 `UWorld::Tick(Δt)` 1번, Δt 상한 0.1초 유지, 월드 Tick 안(틱 그룹·물리·타이머)은 그 Δt 하나로. 그 뒤 SendAllEndOfFrameUpdates·Draw도 1번 → R0·R1 | 확정 |
| 2026-12-03 | **틱 매니저**: `FTickTaskManager`가 `FTickFunction`(액터·컴포넌트·`FStartPhysicsTickFunction`, End 쪽은 R7.5)을 소유·등록/해제. `UWorld::Tick`은 `LevelTick.cpp` 순서(SetupPhysicsTickFunctions → StartFrame → RunTickGroup Pre/Start/Post → 타이머 → 틱커블 → EndFrame). 지금은 단일 스레드 순차, R7.5에서 RunTickGroup 안을 작업+선행 조건으로 → R3 | 확정 |
| 2026-12-03 | **틱 관계는 언리얼 그대로(근거 줄)**: `FTickFunction`(EngineBaseTypes.h:183) ← 상속 `FActorTickFunction`(566)·`FActorComponentTickFunction`(612)·`FStartPhysicsTickFunction`(World.h:354). 액터·컴포넌트·월드는 이걸 **멤버**로 듦(`PrimaryActorTick` Actor.h:318, `PrimaryComponentTick` ActorComponent.h:177, `StartPhysicsTickFunction` World.h:1884). 등록 `RegisterComponentTickFunctions`(ActorComponent.cpp:1803) → `SetupActorComponentTickFunction`(1742) → `RegisterTickFunction`, 액터는 `RegisterAllActorTickFunctions`. 틱커블은 별도 계열: `FTickableObjectBase`(Tickable.h:37) ← `FTickableGameObject`(140)를 서브시스템이 **상속**(`UTickableWorldSubsystem` WorldSubsystem.h:80), 생성 시 자동 등록, `TickObjects`(LevelTick.cpp:1823)로 실행. 다른 점은 레벨이 없어 `RegisterTickFunction(UWorld*)`인 것 하나 | 확정 |
| 2026-12-03 | 프록시 갱신은 월드 Tick 뒤 `SendAllEndOfFrameUpdates` 1번 유지, 2단계 분리는 R7.5에서 검토 | 확정(공부 스레드 정리) |
| 2026-12-03 | 물리는 StartPhysics 그룹의 틱 함수 1개(`FStartPhysicsTickFunction` 대응)가 솔버를 Δt로 1스텝. R7.5에서 그대로 태스크 하나 → R3 | 확정 |
| 2026-12-03 | **틱커블**: 액터가 아닌 객체(서브시스템·매니저·도구)를 Tick 대상으로 등록·해제(언리얼 `FTickableGameObject`식). 에디터용·게임용 두 자리 → R3. 사용자는 전에 정했다고 기억하나 이 문서엔 없었음 | 확정 |
| 2026-12-03 | 기존 `USubsystemManager::TickAll`은 엔진 서브시스템용으로 유지, Tick이 필요한 월드 서브시스템은 `FTickableGameObject` 함께 상속 | 제 판단 |
| 2026-12-03 | **틱 옵션**: TickInterval, 일시정지, Time Dilation(전역 + 액터별) → R3 | 확정 |
| 2026-12-03 | 일시정지 중에도 입력 소비(자유 비행 카메라)는 돈다 | 제 판단 |
| 2026-12-02 | CVar는 전역 dirty bool + sink, 액터·컴포넌트는 스스로 dirty 표시하고 목록에 등록(push식). dirty는 RenderState/Transform/DynamicData 셋으로 나눔 | 확정(사용자 방향) |
| 2026-12-02 | 구조는 언리얼과 같게. dirty 함수와 프레임 끝 목록 등록은 `UActorComponent`에 | 확정 |
| 2026-12-02 | `USceneComponent → UPrimitiveComponent → (UMeshComponent, UShapeComponent)` | 확정 |
| 2026-12-02 | 루트 컴포넌트를 포인터로(소유는 `components_`의 `unique_ptr`) | 확정("엉 맞아") |
| 2026-12-03 | **월드 행렬 즉시 계산**(언리얼 `UpdateComponentToWorld` → `PropagateTransformUpdate`(SceneComponent.cpp:968) → `UpdateChildTransforms`(2909), 전파 중 `MarkRenderTransformDirty`(1009)). lazy 캐시(`worldDirty_`, mutable `GetWorldMatrix`, `MarkDirty`) 제거, 묶음 장치(`FScopedMovementUpdate`)는 보류 → R4.5 | 확정("ㅇㅇ 그렇게 넘겨.") |
| 2026-12-03 | 기즈모는 `SetRelativeTransform` 한 번으로(3번 재계산 방지), 직렬화·Undo·PIE 복제는 끝에 `UpdateComponentToWorld()` | 제 판단 |
| 2026-12-02 | 컴포넌트 계층 정리를 R5 전 단계 R4.5로 | 제 판단 |
| 2026-12-02 | Neon 지적(ImGui 프레임 순서·GAME_BUILD 분리, R2 폰 문제, R3 타이머 위치, R4에서 DeveloperSettings 제외) 반영 | 반영 완료 |

### 계획 2. FScene·렌더러·스레드 (R5~R8)

| 날짜 | 내용 | 상태 |
|---|---|---|
| 2026-12-02 | 스레드 분리(게임 1 + 렌더 1, 렌더 명령 큐, 한 프레임 펜스) 승인. 렌더 그래프 뒤(R7.5)로 배치 | 확정(위치는 제 판단) |
| 2026-12-03 | 렌더러를 패스로 나누고 ViewFamily·쇼 플래그로 구성(사용자 아이디어) → R6a | 확정 |
| 2026-12-03 | RDG식 렌더 그래프 도입(`CreateTexture/Buffer/SRV/UAV` 핸들, Execute 때 할당) → R6b | 확정 |
| 2026-12-03 | RDG의 핸들·레지스트리 구조, `RegisterExternal*`·`FindExternal*`·`QueueExtraction`, 패스는 `Read`/`Write` 선언, 핸들은 `FSceneTextures` 같은 구조체로 전달 → R6b | 확정 |
| 2026-12-04 | **RDG 패스 객체 구조**(사용자 "우리도 비슷하게 만들자"): 부모 `FRDGPass`(이름·파라미터·플래그, 순수 가상 `Execute(FRHICommandList&)`), 자식 `TRDGLambdaPass<P,L>`이 람다를 값 멤버로 저장(std::function 아님). `FRDGBuilder`는 일반 클래스, `AddPass`만 함수 템플릿 → 자식 생성 후 `FRDGPass*`로 목록에(타입 지우기), Execute는 `Pass->Execute`만. 근거 RenderGraphPass.h:217/382/571/713, RenderGraphBuilder.inl:249-271, RenderGraphBuilder.cpp:3595 → 06 R6b | 확정 |
| 2026-12-04 | 람다 시그니처는 `[P](FRHICommandList&)` 하나로 시작, UE `TLambdaTraits`식 Inline/Async 분기는 병렬 기록·async compute 때 추가. 패스 메모리는 `unique_ptr`로 시작, 필요하면 프레임 선형 할당기 → 06 | 제 판단 |
| 2026-12-03 | **PrePass**: BasePass 앞에 깊이만 쓰는 패스(VS만, 알파 마스크만 FS). BasePass는 깊이 EQUAL·쓰기 끔. 그래프에서 PrePass가 SceneDepth 쓰기, BasePass는 테스트만 → R6a | 확정("ㅇㅇ") |
| 2026-12-03 | 불투명 앞→뒤 정렬, PrePass·BasePass 정점 변환 일치(`invariant gl_Position`) | 제 판단(정렬은 공부 스레드 권장) |
| 2026-12-03 | 설계 기준은 Vulkan, GL은 임시 백엔드 | 확정 |
| 2026-12-03 | **RHI 층 도입**: RDG·패스·람다는 `vk*`/`gl*`를 직접 부르지 않고 RHI 인터페이스만 안다(언리얼 `FDynamicRHI` ↔ VulkanRHI). 구성 `FRHIDevice`·`FRHICommandList`·`FRHIViewport`, `RHI/OpenGL`·`RHI/Vulkan` 구현, 플랫폼 층은 만들지 않음 | 확정("넘겨.") |
| 2026-12-03 | RHI 순서: ① 얇은 RHI + GL(화면 동일) → ② 그 위 RDG(GL로 검증) → ③ Vulkan(백엔드 스위치 비교). 범위는 RDG와 지금 패스가 실제 부르는 함수만 | 확정("넘겨.") |
| 2026-12-03 | RHI 단계 이름 R6r, 위치는 R6a(패스 분할) 뒤·R6b(RDG) 앞. 패스가 나뉘어야 RHI 최소 범위가 정해짐. 레이 백엔드를 RHI로 옮길지는 ③에서 | 제 판단 |
| 2026-12-03 | 패스 람다 시그니처 `[P](FRHICommandList&)`, Present는 그래프 밖 `FRHIViewport`. 에디터는 `viewportTarget_`, 게임은 스왑체인 이미지를 External로 등록 | 확정(RHI 결정에 포함) |
| 2026-12-03 | **Vulkan 구현(③)**: 1.3 인스턴스·validation은 디버그만, 1.3 dynamic rendering·synchronization2·present 지원 외장 GPU 우선, 그래픽+present 큐 하나. Frames in flight 2(슬롯마다 커맨드 풀·펜스·acquire 세마포어, render-done 세마포어는 스왑체인 이미지마다). 디스크립터는 슬롯 풀 리셋 + 상수 링 버퍼로 시작, R7 뒤 bindless. 렌더 스레드가 생성·제출·Present 독점, 워커는 (스레드×슬롯) 풀로 기록만. 종료는 flush → join → `WaitIdle` → 리소스 → 디바이스·인스턴스, `WaitIdle`은 종료·스왑체인 재생성 때만 → 07 | 확정("ㅇㅇ 그렇게 결정으로 적도록 넘겨") |
| 2026-12-03 | **PSO 캐시**: 키 (셰이더, 정점 레이아웃, cull/블렌드/깊이, 어태치먼트 포맷)로 한 번 만들어 공유, `VkPipelineCache` 디스크 저장. cull 동적 상태와 연결 → 07 ③-6 | 확정("ㅇㅇ 그렇게 해야지") |
| 2026-12-03 | ~~메시 캐시를 RHI 위로~~ (2026-12-04 "에셋이 소유"로 바뀜): R6r에서 `UGPUMeshCache`/`FGPUMeshResource`의 GL 버퍼 생성을 `FRHIDevice` 버퍼 생성으로, 바깥 계약(AssetId 공유·업로드 1회) 유지. Vulkan은 VAO 대신 PSO 정점 레이아웃, 스테이징 → `vkCmdCopyBuffer` → DEVICE_LOCAL, 펜스 기반 해제·지연 삭제, 블록 서브할당(VMA 등) → 07 ①·③-7 | 대체됨 |
| 2026-12-04 | **메시 GPU 자원은 에셋이 소유**(UStaticMesh 방식): `UMesh`가 `FMeshRenderData`(RHI 정점·인덱스 버퍼·정점 레이아웃) 소유, Init(로드·`FinalizeGeometry`)/Update(`GeometryRevision`)/Release(파괴, 펜스 지연 삭제) 모두 렌더 명령. 공유는 `UMesh::Resolve`, `UGPUMeshCache`는 제거·조회 수준. 근거 StaticMesh.cpp:9164→9174, 5339, 3204, 1873 → 07 ③-7 | 확정("ㅇㅇ 그렇게 하자") |
| 2026-12-04 | 업로드 뒤 CPU 사본: 피킹·BLAS·충돌 때문에 기본 유지, 버림은 필요한 에셋만 | 제 판단 |
| 2026-12-04 | **FScene 프록시 저장**: FScene이 프록시 + 병렬 배열(행렬·이전 행렬·바운드) 지속 관리, 씬 정보마다 `PackedIndex`(PrimitiveSceneInfo.h:590), 제거는 swap-remove 후 갱신. 컴포넌트는 프록시 포인터만(PrimitiveComponent.h:2138). 트랜스폼은 "프록시 + 새 행렬" 렌더 명령, 렌더 쪽이 `PackedIndex`로 칸 찾음(RendererScene.cpp:1570, 6309). dirty 목록 인덱스와 별개 → 03 R5 | 확정("ㅇㅇ 그렇게 하자") |
| 2026-12-04 | **패스별 draw 명령 캐시**(`FMeshDrawCommand`식): 프록시가 FScene에 추가될 때 패스별 명령(PSO 키·VB·IB·섹션·`PackedIndex`)을 만들어 캐시, 패스 람다는 보이는 명령만 bind+draw. 재질·메시 교체·생성·삭제 때만 재생성, 트랜스폼은 인스턴스 칸만. PSO 정렬 + R7 배치 키로 인스턴스 배치, R7과 함께 도입. 업로드 때가 아니라 씬 추가 때 만듦 → 03 R7 | 확정("우리 계획에도 그걸 넣어놓자ㅇㅇ") |
| 2026-12-04 | **프리미티브 추가·갱신 경로**(언리얼 `FScene::AddPrimitive`): 게임 스레드는 등록 → `AddPrimitive` → `CreateSceneProxy`(값 복사, 재질은 렌더용 재질 프록시) → 렌더 명령까지. 렌더 스레드는 추가·삭제 대기 목록을 프레임 렌더 시작 때 일괄 처리(배열 삽입·`PackedIndex`·명령 굽기 / swap-remove·갱신·명령 제거). 재질·메시 변경은 `MarkRenderStateDirty` → 프록시 삭제+재생성, 트랜스폼은 인스턴스 칸만. 렌더 스레드 없으면 즉시 실행. 근거 PrimitiveComponent.cpp:649, RendererScene.cpp 1334/1375/1451/1505/1067/6487/6672 → 03 R5·R7 | 확정 |
| 2026-12-04 | **렌더 명령 인터페이스를 R5에 먼저**: `EnqueueRenderCommand(name, cmd)`를 R5에서 즉시 실행으로 도입, R7.5는 함수 안만 큐+렌더 스레드로(호출부 그대로). 람다는 값 캡처. 프레임 렌더도 `"DrawScene"` 명령 하나(뷰 정보 값 복사) → 안에서 FScene 업데이트 → 그래프 빌드 → Execute, 패스 안은 재Enqueue 없음. 근거 RenderingThread.h:1102, SceneRendering.cpp 5385/5550/5241/5885/5887 → 03 R5 | 확정("ㅇㅇ 그렇게 가고") |
| 2026-12-04 | **게임 UI `FWidgetApplication`**(에디터 ImGui `FUIApplication`과 별개): 월드 틱 뒤 엔진 루프가 직접 Tick(입력 히트 테스트 → 위젯 틱 → 레이아웃 → OnPaint 요소 목록 → `EnqueueRenderCommand("DrawUI")`), 틱 그룹·월드에 속하지 않음. 그리기는 씬 그래프 Execute 뒤 별도 UIRenderer(씬 컬러 깔고 요소 그리고 Present). 쿼드 + SDF 셰이더 하나, smoothstep AA, 배치. 첫 범위 CanvasPanel·Image·TextBlock·Button·ProgressBar(원형), 앵커, 클릭, C++ 데모. 근거 LaunchEngineLoop.cpp 6012/6074/6144, SlateApplication.cpp 1715/1860/1931/1514/1607, SlateRHIRenderer.cpp 1414/1764/1467, SlateShaderCommon.ush 69/81/84 → 08 | 확정(고컴그 스레드 승인) |
| 2026-12-04 | UI 위치는 R6c 뒤(UI1), 에디터 디자이너·`.ui` 저장·Lua 연결은 다음 단계. Lua 연결은 CLAUDE.md "Engine.Log만" 계약 변경 결정이 먼저 필요 | 제안 / 열린 질문 |
| 2026-12-04 | **UI 자기 시계·자기완결**: `FWidgetApplication`은 자기 시계(플랫폼 시간으로 실제 델타, 큰 값 자름)를 갖고 `Tick()`은 델타 인자 없음. 월드 일시정지·Time Dilation과 무관. 그 델타로 입력 라우팅 → 위젯 트리 Tick → 그릴 목록. 월드·게임 프레임워크에 의존하지 않아 모달 루프에도 재사용. 근거 SlateApplication.h:458, SlateApplication.cpp 1734/1770/1773/1777/1744/1760, 모달 2376~2398 → 08 | 확정 |
| 2026-12-04 | **UI 입력 구조**: `UWidget`이 SWidget 역할 겸함(두 층 안 나눔). 입력 가상 함수 OnMouseDown/Up/Move/Enter/Leave·OnKeyDown/Up, 반환 handled bool. `OnClicked`는 UButton만(누름·뗌 같은 버튼 판정). 마우스는 히트 테스트 경로를 잎→루트 버블링, Tunnel은 나중. 키보드는 포커스 경로. UI가 처리 안 한 입력만 게임으로. 근거 SWidget.h 357/388/406/423, Reply.h 233/241, SButton.cpp 351/403/569, SlateApplication.cpp 5443/5533/5565/363/409/5112 → 08 | 확정 |
| 2026-12-04 | **기본 위젯 계층**: UWidget ← UPanelWidget(UCanvasPanel·UVerticalBox·UHorizontalBox·UOverlay) ← UContentWidget(UButton·UBorder); 잎 UImage·UTextBlock·UProgressBar·USlider·UScrollBar·UCheckBox·UEditableText; UUserWidget(조합 에셋, Lua는 여기). 1단계 = 기반 3종 + 캔버스·이미지·텍스트·버튼·진행바·슬라이더, 나머지 2단계. 근거 UMG Button.h:32, ContentWidget.h:12, PanelWidget.h:14 등 → 08 | 확정 |
| 2026-12-04 | **위젯 편집기**: 에디터(ImGui)에 UMG Designer에 해당하는 패널(팔레트·계층·디자인 화면·디테일·Lua 함수 지정), 위젯 에셋 파일 저장. 런타임 위젯 다음 단계. 근거 UMGEditor WidgetBlueprintEditor.cpp, Designer/SDesignSurface.cpp → 08 | 확정 |
| 2026-12-04 | **수학 유틸리티**: 정적 함수만 모은 struct, 안에서 glm을 감쌈(언리얼 FMath, UnrealMathUtility.h:269). 1차 Lerp, Clamp, CubicInterp(Hermite, :1219), CubicInterpDerivative(:1248), SmoothStep(:2362), FInterpTo/VInterpTo(:1509/:1473), 각도 정규화, IsNearlyEqual(:388). 베지어·B-스플라인은 C07 이후(3차 Bézier는 아래 "`FMath`에 3차 Bézier 추가"로 들어옴, B-스플라인은 아직). 스플라인·커브·시퀀서·UI 애니메이션의 기반. 기존 glm 호출(Engine .cpp 564줄)은 한꺼번에 안 바꾸고 새 코드부터. 이름은 아래 줄에서 `FMath`로 확정 → 09 | 확정 |
| 2026-12-04 | **수학 유틸리티 이름 = `FMath`**: 사용자 "FMath가 나을듯?". 정적 헬퍼 F 접두 관례·UE `struct FMath`(UnrealMathUtility.h:269)와 맞춤. `UMathUtility` 안은 대체됨 → 09 | 확정 |
| 2026-12-04 | **다중 구간 곡선 `FInterpCurve<T>`**(FMath 다음 단계): `FInterpCurvePoint<T>`(InVal·OutVal·Arrive/LeaveTangent·InterpMode), `Points`·`bIsLooped`·`AddPoint`·`Eval`·`AutoSetTangents`, 별칭 Float/Vector/Vector2D. 모드 Linear(C⁰)·CurveAuto(C¹ 자동)·CurveUser(C¹ 수동, Arrive=Leave)·CurveBreak(C⁰ 모서리). Eval은 이진 탐색 → u → 앞쪽 키 모드로 Lerp/CubicInterp(접선×Δt). 근거 InterpCurvePoint.h:16-36·201, InterpCurve.h 30/33/57/83/138/361/365/370/374 → 09 | 확정 |
| 2026-12-04 | ~~`Constant`·`CurveAutoClamped` 모드 포함 여부 미결정~~ → 아래 줄에서 확정 | 대체됨 |
| 2026-12-04 | **보간 모드 6개 확정**: Linear, CurveAuto, Constant(계단, Eval은 앞 키 값, InterpCurve.h:363), CurveUser, CurveBreak, CurveAutoClamped(자동 접선 클램프, InterpCurvePoint.h:36·241). **키 편집**: `AddPoint`는 시간순 자리에 끼워 넣음(:200-206), `MovePoint`는 빼고 다시 정렬 삽입·모드/접선 보존(:210-228), `Reset`(:232), 추가·이동 뒤 Auto 계열 키만 `AutoSetTangents` → 09 | 확정("ㅇㅇ 그렇게 하고") |
| 2026-12-04 | **FInterpCurve 구현 기준 = UE 5.9 동작 그대로**(사용자 "언리얼에 있는 대로 … 한다"): 키 필드(InterpCurvePoint.h:58-72), Eval 분기(`Diff>0 && !Constant`면 Lerp/CubicInterp, 아니면 앞 키 값 — Constant와 같은 시간 키 점프, InterpCurve.h:331-380), AutoSetTangents 모드별 규칙(:692-740: Auto는 끝점 0·앞 곡선 키면 ComputeCurveTangent·아니면 앞 키 복사, Linear는 값 차, Constant 0, User/Break 안 건드림). C⁰는 구조상 항상, 끊김은 Constant·같은 시간 키. G 연속성·연속성 검사는 넣지 않음(사용자 기각) → 09 | 확정 |
| 2026-12-04 | ~~`SetTangent`·`SetTangents`로 "User인데 꺾임" 막기~~, ~~에디터 연속성 검사~~: 사용자 기각. 필드는 UE처럼 그대로, 맞추는 일은 쓰는 쪽(에디터) 몫 → 09 | 철회 |
| 2026-12-04 | **곡선 그리기**: CPU에서 점 계산 → 정점 버퍼 하나 → 드로우 콜. GPU 평가(VS Bézier·테셀레이션)는 YAGNI로 안 넣음. 에디터 커브 편집은 ImGui `AddBezierCubic`(Hermite → Bézier P1=P0+T0·Δt/3, P2=P3−T1·Δt/3, RichCurve.cpp:1356-1360), 접선 핸들은 즉시 모드 드래그. 3D 스플라인 표시는 `FMath::CubicInterp` 샘플 → 디버그 선. 게임 UI에는 곡선 위젯·곡선 그리기 요소 안 만듦 → 09, 08 | 확정 |
| 2026-12-04 | **`FMath`에 3차 Bézier 추가**(사용자 "우리도 FMath에 EvaluateBezier 하나 만들자", C07 공부 중): [u³ u² u 1]·M·[P0..P3]. 모양은 두 개로 나눔 — ① `Bezier(P0,P1,P2,P3,A)` 점 하나(`CubicInterp`와 같은 꼴, 애니메이션·이동용) ② `EvaluateBezier(P0..P3, NumPoints, OutPoints)` 균일 샘플 배열(그리기용, 출력 개수 = numTess+1, 버퍼 재사용 위해 출력 인자, 반환값 길이; UE `TVector::EvaluateBezier` Vector.h:2193, 계수 한 번 + 전진 차분). 추가 여부 확정, 두 함수 분리도 확정(사용자 "ㅇㅇ ok") → 09 | 확정 |
| 2026-12-04 | **`FMath::EvaluateBezierDeCasteljau(Points, NumControlPoints, NumTess, OutPoints)`**(사용자 "Evaluate베이저DeCasteljau로 함수 하나 더 만들어두기 가능한가?"): 임의 차수 Bézier를 De Casteljau(이웃 lerp를 n단계 반복, 점 하나 남김)로 u = i/NumTess, i = 0…NumTess 샘플. 3차 전용 `EvaluateBezier`(전진 차분)보다 느리지만 아무 차수·수치 안정. 근거 ACG_C07 p.21–23, UE `deCasteljauSplit` ElementBatcher.cpp:2008. 안쪽 lerp는 1차 함수 `FMath::Lerp`(이미 확정)를 씀(사용자 "ㅇㅇ 그렇게 하고 lerp도 만들어두자") → 09 | 확정 |
| 2026-12-11 | **B-스플라인 `TBSpline<T, Degree>`**(사용자 "그 쪽에 적어두고 … 계획으로 추가하라고", C09 공부 중): FMath·FInterpCurve 다음. 만들기(점·knot·가중치 저장)와 평가를 나누고 평가는 de Boor 하나(균일·양 끝 고정·비균일·NURBS는 knot·가중치만 다름, 분기 없음). Degree = 차수 p(언리얼과 같음, 강의 d = Degree+1), knot 수 = 점 수 + Degree + 1. NURBS는 (w·p, w)로 같은 de Boor 후 나눗셈, 쓸 곳 생길 때. 행렬식 분기·보간 B-스플라인·스플라인 컴포넌트 교체는 안 함. 근거 ACG_C09 p.8–23, UE `BSpline.h`·`SplineMath.h:391` → 09 | 계획에 넣기는 확정, 세부는 제 판단 |
| 2026-12-11 | **B-스플라인 `ComputeBasis`(가중치 길) 추가**(사용자 "ㅇㅇ. 그렇게 넘겨보자"): Evaluate(de Boor) 옆에 u에서 0 아닌 기저함수 값 Degree+1개를 구하는 함수(Left/Right 경사, Saved로 오른쪽 이웃 몫 넘김). 용도: 1차 미분(Degree−1로 재호출), 에디터 언덕 그래프, de Boor 검산. 근거 UE `SplineMath.h:391`·`:644`, `BSpline.h:1308` → 09 | 확정 |
| 2026-12-04 | **투영·좌표 규약을 07에 넣음**(사용자 "ㅇㅇ"): FCG 행렬(`MakeProjFCG`)은 그대로 두고 백엔드별 클립 공간 보정 행렬(`FRHIDevice::ClipSpaceCorrection`, Vulkan은 깊이 0..1)을 카메라 투영 한 곳에서 곱함. 지금 셰이더 부호 처리(HardwareRasterShaders.h:20-21)도 이 행렬로 옮김. `GLM_FORCE_DEPTH_ZERO_TO_ONE`은 glm 투영 함수를 안 써서 무효, `glClipControl`은 4.5라 4.3/3.3 컨텍스트에서 보장 안 됨 → 07 ③-8 | 제 판단 |
| 2026-12-04 | y는 음수 높이 뷰포트로(감김 판정이 GL과 같아 R6c 행렬식 규칙 유지). 렌더 타깃 UV·ImGui UV(`EditorEngine.cpp:1904`)·리드백 행 순서는 RHI가 주는 값으로. 리버스 Z 보류 → 07 ③-8 | 제안 |
| 2026-12-04 | **Vulkan 마이그레이션 문서**(사용자 "Vulkan 마이그레이션 계획도 있어야"): ③을 V0 준비(32비트 SDK vendored) → V1 디바이스·스왑체인 → V2 셰이더·투영·PSO → V3 리소스 → V4 RDG 배리어·전체 패스 → V5 ImGui → V6 레이 백엔드 → V7 리드백 → V8 기본값 전환으로 나눔 → 10 | 확정(문서 작성), 세부는 제안 |
| 2026-12-04 | Vulkan 세부 제안: 런타임 shaderc(+SPIR-V 디스크 캐시, 32비트 라이브러리 없으면 빌드 때 glslc), set 0 뷰·1 재질·2 패스 입력·푸시 상수 드로우별, 레이 백엔드는 Vulkan 컴퓨트 먼저·KHR 레이 트레이싱은 나중 선택, Vulkan에서 GL33 경로는 안 만듦, GL은 V8 뒤 진단용으로 남겼다가 제거 시점은 사용자에게 → 10 | 제안 |
| 2026-12-04 | **파라미터 이름 → 셰이더 슬롯 자동 연결**(사용자 "ㅇㅇ 그렇게 하자", C08 공부 중): 번호의 원본은 셰이더 `layout(set, binding)`, 컴파일 직후 SPIRV-Reflect로 이름→(set, binding, 종류) 표를 만들어 캐시. RDG 파라미터 구조체는 이름으로 자원을 넘기고(번호 모름), Execute 때 PSO의 셰이더 표로 번호로 바꿔 디스크립터를 씀. 이름·종류 불일치는 PSO 생성 때 진단. set 0/1/2 묶음 약속은 유지, 자동화는 set 안 번호 연결만. 언리얼 `BEGIN_SHADER_PARAMETER_STRUCT`의 ①슬롯 연결 ②의존 계산 중 ①이 빠져 있던 것을 채움 → 06 R6b, 10 V2 | 확정 |
| 2026-12-04 | **binding 번호는 셰이더 컴파일러가 자동 배정**(사용자 "방법 B가 좋을 것 같은데"): 셰이더엔 이름만(binding 없음), shaderc 자동 배정 → 반사 표로 읽음(언리얼 `FShaderParameterMap`과 같은 방식). `set`은 빈도별 묶음이라 직접 적음(제 판단). 자동 배정이 명시 set을 유지하는지 V0/V2에서 확인. 컴파일은 Execute가 아니라 셰이더 로드 때 + 디스크 캐시 → 06, 10 | 확정(set 직접은 제 판단) |
| 2026-12-04 | **바인딩은 언리얼 방식대로**(사용자 "ㅇㅇ 언리얼 엔진의 방향을 따라가는걸로"): 이름 찾기는 셰이더 로드 때 한 번(필드별 `{offset, set, binding, 종류}` 바인딩 표, UE `BindForLegacyShaderParameters`→`FindParameterAllocation`), Execute는 표만 돌며 꽂기(UE `SetShaderParameters`). 자원은 디스크립터로 가리키기, 낱개 값은 링 유니폼 버퍼에 복사 후 가리키기(UE `UpdatePackedUniformBuffers`). PSO는 `SetGraphicsPipelineState`→캐시 조회→없으면 생성 흐름 → 06 | 확정 |
| 2026-12-04 | **셰이더 타입 등록 + 셰이더 맵**(사용자 "ㅇㅇ 그렇게 가자"): 셰이더마다 클래스(소스·진입 함수·단계·`FParameters`), 등록 매크로(UE `IMPLEMENT_GLOBAL_SHADER` GlobalShader.h:416) → 엔진 시작 때 전부 컴파일·캐시해 셰이더 맵에 넣음(UE `CompileGlobalShaderMap` LaunchEngineLoop.cpp:3331) → 패스는 `TShaderRef<FBlurPS>`로 타입 조회(UE `TShaderMapRef` Shader.h:2824) → `FPipelineDesc`에 넣어 `GetOrCreatePipeline`. 머티리얼 셰이더 맵·퍼뮤테이션은 나중 → 06 | 확정(퍼뮤테이션 나중은 제 판단) |
| 2026-12-04 | **람다 캡처 정정**(사용자 지적 "vs ps는 캡쳐를 안하는 것 같아서"): 위 두 줄(2026-12-03, 12-04)의 `[P](FRHICommandList&)`는 "인자 = 커맨드 리스트"라는 뜻이었고 캡처를 P 하나로 제한하는 뜻이 아님. 캡처는 P·셰이더 핸들 VS·PS 등 쓰는 것 전부 값으로, 참조 캡처 금지. 예 `[P, VS, PS](FRHICommandList&)` → 06, 07 | 확정 |
| 2026-12-03 | 양면 재질 cullMode는 Vulkan 1.3 동적 상태 `vkCmdSetCullMode`로 시작 | 제안 |
| 2026-12-03 | 컬링은 Backface Culling(음수 행렬식 front face 뒤집기, 양면 재질 플래그, 임포트 감김 정리 동반) | 확정 |
| 2026-12-03 | 그림자는 섀도 맵(`ShadowDepth` → `Lighting`) | 확정 |
| 2026-12-03 | RT 그림자는 RT 켰을 때 고급 옵션으로 유지 | 제 판단 |
| 2026-12-03 | Gouraud·Flat은 포워드 그래프(`BuildForwardGraph`), 공통 패스 함수 공유 | 확정 |
| 2026-12-03 | CPU 절두체 컬링을 Backface Culling과 함께 | 제안 |
| 2026-12-03 | **렌더 스레드 수명(R7.5 (1))**: GL 컨텍스트 초기화 뒤·월드 로드 전에 생성(UE `PostInitRHI` → `InitRenderingThread`, LaunchEngineLoop.cpp:3963-3968, 워커 풀은 그보다 먼저). `FlushRenderingCommands`는 창 크기 변경·월드 교체(PIE 시작/종료, `SetEditorWorld`)·셰이더 리로드 때. 프록시·GL 리소스는 렌더 명령으로 지연 삭제(컴포넌트 파괴·메시·머티리얼 교체 포함). 종료는 flush → join → RHI 종료(Vulkan은 WaitIdle → 리소스 → 디바이스·인스턴스). 옵션을 끄면 즉시 실행, flush는 no-op | 확정("ㅇㅇ 넣도록 해라") |
| 2026-12-03 | **틱 병렬화(R7.5 (4))**: `FTask`(atomic 선행 카운터·후행 목록·실행 스레드)·`FTaskGraph`(`ThreadPool.h` 확장, 워커 큐+게임 스레드 큐)·`IsInGameThread()`. `FTickFunction`에 `Prerequisites`·`AddPrerequisite`·`bRunOnAnyThread`. StartFrame은 `QueueTickFunction`(TickTaskManager.cpp:2622)식 DFS(순환 경고 후 버림, 그룹 = max, Start/EndPhysics 밀림은 다음 그룹 `CanDemoteIntoTickGroup` 136). 물리는 Start가 던지고 End가 기다림. setter·dirty·목록 등록에 `assert(IsInGameThread())` | 확정("ㅇㅇ 넘겨") |
| 2026-12-03 | 틱 병렬화 도입 순서: 1단계 모든 틱 게임 스레드 큐(구조 검증) → 2단계 `bRunOnAnyThread` 틱과 물리만 워커로 | 확정(사용자 지정) |
| 2026-12-03 | 미룸: `ShouldConsiderPrerequisite`, EndTickGroup 연장, `QueueTickFunctionParallel`, 고우선순위 틱 | 확정(공부 스레드 정리) |
| 2026-12-02 | Neon 지적(R5 별도 렌더 dirty 플래그, 활성 월드만 FScene, 테스트용 `ExtractRenderScene` 어댑터, R6/R7 테스트·CLAUDE.md 계약 갱신) 반영 | 반영 완료 |

### 계획 3·4 (재료)

| 날짜 | 내용 | 상태 |
|---|---|---|
| 2026-12-02 | 곡선 기반 오브젝트 생성, 블렌더식 기본 오브젝트 늘리기 | 미승인(후보) |
| 2026-12-02 | 오프라인 라이트맵(Build Lighting) | 미승인 |
| 2026-12-03 | **포스트프로세스 볼륨**: 1단계 월드 기본 `FPostProcessSettings`(노출·블룸·톤매핑)를 PostProcess 패스가 읽음. 2단계 `APostProcessVolume` + 설정 컴포넌트, 카메라가 안이면 우선순위·blend radius로 섞고 밖이면 기본값. 최종 설정은 뷰 단위 값으로 렌더 스레드에 전달 → 05 | 확정 |
| 2026-12-03 | 볼륨 항목별 덮어쓰기 플래그(`bOverride_*`식) | 제 판단 |
| 2026-12-06 | **구현 시작**(사용자 "둘째는 네가 해놓고, 첫째는 잘 묶음을 진행해서 하고 네가 잘 이끌어서 계획을 완주해놔"): 확정 항목만, 묶음 구성은 스레드가 정함. 1묶음 = 계획 1 + R0~R2 + FMath·FInterpCurve + Vulkan 준비물 + Phong 오류 수정 → `docs/superpowers/plans/2026-12-06-engine-refactor-batch1.md` | 확정 |
| 2026-12-06 | **렌더 그래프는 Phong 경로만 먼저**(사용자 "pbr은 아직 구현하지 말고 phong으로 세팅이 넘어왔을 때 쪽 렌더그래프 빌딩만 일단 구현"): R6b에서 Phong 설정일 때의 그래프 구성만 만든다. PBR은 구현하지 않는다(→ 2026-12-08·12-12 계획 11로 대체). Gouraud·Flat 포워드 그래프(R6c (3))는 그 뒤 → 06 | 확정 |
| 2026-12-06 | **기존 Phong 셰이딩 오류 수정**(사용자 "기존 퐁 셰이딩에서 있는 오류 수정도 하고"): 1묶음에서 재현 → 원인 → 수정 → 같은 장면 스크린샷 비교 | 확정 |
| 2026-12-06 | Vulkan 준비물은 32비트 `vulkan-1.lib` 대신 volk(런타임 로더) + Vulkan-Headers + SPIRV-Reflect를 vendored로. 셰이더 컴파일러(shaderc/glslang 32비트)는 V2에서 → 10 V0 | 제 판단 |
| 2026-12-06 | 사용자가 Vulkan SDK 설치를 허용("Sdk 설치해도됨"). SDK 1.4.363.0(헤더 태그와 같은 판)을 winget으로 설치해(2026-12-06 첫 시도는 관리자 권한 창이 허용되지 않아 취소됨, 설치 대기) 검증 레이어·`glslc`·vulkaninfo용으로 쓴다. 엔진 빌드는 계속 저장소의 volk+헤더만 쓰고 SDK에 의존하지 않는다(다른 PC·패키지 빌드 유지) → 10 V0 | 확정(설치) / 제 판단(빌드 비의존) |
| 2026-12-07 | Vulkan SDK 1.4.363.0 설치 완료(`C:/VulkanSDK/1.4.363.0`, 사용자가 관리자 권한 창 허용). `glslc`(shaderc v2026.4)와 64비트 검증 레이어가 있다. 이 판의 설치 관리자에는 32비트 구성 요소가 없어서, 32비트(Win32) 엔진에 쓸 검증 레이어 DLL은 들어 있지 않다. V1에서 검증 레이어가 필요해지면 Khronos `Vulkan-ValidationLayers`의 같은 SDK 태그를 Win32로 빌드해 쓴다. 이 일은 그때 정한다 → 10 V1 | 확정(설치) / 제 판단(32비트 레이어 처리) |
| 2026-12-07 | **포워드(Flat·Gouraud)에서는 RT를 켤 수 없다**(사용자 "포워드에서 rt를 켤 수 있음 안되지 않아? 색상 결정을 이미 해둔 상황이잖아 vs나 fs에서"). 포워드 모드에서는 RT 설정을 막고(UI 비활성·저장값은 유지하되 실행 시 RT off로 취급), `BuildForwardGraph`는 RayEffects·PathTracing 패스를 등록하지 않는다. RT off 계약(레이 백엔드 초기화·할당·업로드·드로우·디스패치·동기화 없음)을 그대로 지킨다 → 06 R6c (3) | 확정 / 제 판단(저장값 유지 방식) |
| 2026-12-07 | **에디터 UI 정리**(사용자 "이 ui 리팩토링도 같이 진행하면서 잘 해보도록"): Figma Proposal A 시안 적용, 기능 보존. Details는 섹션을 한 화면에 쌓기, PBR 버튼 비활성, 포워드면 RT 비활성. 패널을 `Engine/Editor/UI/`로 나눈 뒤 꾸밈, UI-A(R5와 병렬)·UI-B(R6와 병렬)·UI-C(R6 다음). 끝난 뒤 구조도·그래프 보고서 → 11 | 확정(시안·보고) / 제안(방법·순서·글꼴) |
| 2026-12-07 | **메시 GPU 버퍼는 에셋 수명 동안 유지**(6묶음 Task 4, `FMeshRenderData`): 한 프레임 안 쓰인 메시를 지우던 조기 퇴거를 없애고, `UMesh`가 파괴될 때 지연 해제 큐로 넘겨 다음 프레임에 지운다(GL 없음·세대 변경이면 버림). `residentResources`는 살아 있는 고유 메시 수가 된다. 대가: 안 쓰는 메시도 에셋이 살아 있는 동안 VRAM을 차지한다(언리얼 `FStaticMeshRenderData`와 같은 모델) → 07 | 제 판단 |
| 2026-12-07 | **R6b의 GL 범위**: GL 3.3 하한이라 반사는 `glGetProgramResource*`(4.3) 대신 `glGetActiveUniform`·`glGetUniformLocation`, GLSL 330에 `set`/`binding`이 없으므로 텍스처 유닛은 엔진이 반사 순서로 배정한다. set 묶음·SPIR-V 반사는 V2. 배리어는 GL에서 RHI 호출 없이 그래프 덤프에만 전이를 남긴다. 레이 패스는 `NoCommandList` 플래그로 그 동안 커맨드 리스트를 닫는다. Flat·Gouraud·Depth View는 R6c까지 기존 경로 → 06 R6b, 7묶음 계획 | 제 판단 |
| 2026-12-07 | **R6c(8묶음) 판단**: 열린 질문 3의 CPU 절두체 컬링을 R6c에 넣는다(레이 백엔드 인스턴스 목록은 컬링하지 않음). Flat·Gouraud·Depth View를 포워드 그래프로 옮기고 기존 `passPlan` 경로는 지운다. 섀도는 첫 방향광 정사영 한 장(점광원 큐브·CSM은 뒤), `[RenderFeatures] Shadows` 없으면 켬. RT on + RT 그림자면 섀도 맵을 샘플하지 않는다. 양면 플래그는 키 없으면 false, 월드 포맷 번호는 올리지 않음 → 06 R6c, 8묶음 계획 | 제 판단 |
| 2026-12-07 | **섀도는 점광원 큐브로 바꿈**(위 줄의 "첫 방향광" 대체): 엔진에 방향광이 없고(PointLight·EnvironmentLight만) 레이 백엔드를 이번에 바꾸지 않으므로, 방향광을 새로 넣으면 RT 조명과 래스터 조명이 어긋난다. 영향 범위가 화면에 닿는 첫 PointLight 하나의 전방향 큐브 섀도(GL 3.3, 지오메트리 셰이더 없이 6면, 기본 1024). 대가: 해·CSM 같은 방향광 그림자는 방향광을 레이 백엔드와 함께 넣을 때까지 뒤로 → 06 R6c (2), 8묶음 계획 Task 3 | 제 판단 |
| 2026-12-07 | **9묶음(R6.5·R7) 판단**: (1) 인스턴스 데이터는 GL43 SSBO 대신 인스턴스 정점 속성(divisor 1, GL 3.3 코어)으로 GL33·GL43 한 경로, GLSL 330 유지, 위치 3~14 고정 배치. Vulkan instance-rate 입력과 같다. 대가: GPU 컬링·간접 드로우 때 SSBO(GPUScene)로 옮김. 열린 질문 4(GL 3.3 폴백)는 이 방식이면 인스턴싱 설계에 영향 없음. (2) 인스턴스 버퍼는 프레임마다 보이는 인스턴스를 그리는 순서로 채움(슬롯 = `PackedIndex` 지속 버퍼는 Vulkan 단계로). `PackedIndex`는 명령 캐시 키. (3) 예전 `.mesh` v1도 읽음(사용자 Content 보호), 저장은 v2. (4) 반투명은 배치하지 않음. (5) 캐시된 draw 명령은 GPU 포인터·컬링 변형을 들지 않고 그릴 때 해석 → 03 R6.5·R7, 9묶음 계획 | 제 판단(사용자에게 알림) |
| 2026-12-07 | **렌더 기능 값 이전 + GI 이중 합산 수정(10묶음)**(사용자 "ㅇㅇ 그렇게 옮기자", "그것도 고쳐"): 툴바 값이 월드에 있던 건 과제 시절 구조를 물려받은 것. RT·Shadows·RT 세부는 `r.<Profile>.*` CVar(프로젝트 설정 기본값), 셰이딩 선택은 에디터 뷰포트 설정(로컬, 게임 산출물에 안 들어감), 월드는 키별 선택적 덮어쓰기(예전 월드 값은 덮어쓰기로 읽어 모양 유지). `CompositeHDR`는 GI가 있으면 환경 ambient를 더하지 않음(언리얼 Lumen이 스카이라이트 확산광을 맡는 것과 같음) → 05, 11, 10묶음 계획 | 확정(방향) / 제 판단(세부) |
| 2026-12-07 | **R7.5 (1) 렌더 스레드(11묶음)**: 묶음 M(스레드 끔, 큐·DrawScene 분리·지연 삭제·플러시 지점, 동작 동일) → 묶음 N(GL 컨텍스트를 렌더 스레드로, ImGui draw data 복사, 켬 게이트). 프레임 패키지는 값 복사, 공유 에셋(UMesh·Material)은 참조 유지하되 편집 전 FlushRenderingCommands(UE PreEditChange), Stats는 스냅샷, 기본값은 N 증거 뒤 결정. (4) 틱 병렬화는 12묶음으로 분리, (2)(3)은 스펙대로 Vulkan 뒤 → 03, 11묶음 계획 | 제 판단(사용자 승인된 스펙 범위 안) |
| 2026-12-07 | **R7.5 (4) 틱 병렬화(12묶음)**: 묶음 O(1단계, 모든 틱 게임 스레드 큐, 선행 조건·그룹 밀림·순환 감지, 물리를 Gather/Step/Apply로 나눠 게임 스레드에서 연속 실행) → 묶음 P(2단계, RunOnAnyThread 틱과 물리 Step만 워커, FEndPhysicsTickFunction이 결과 반영, 겹침 계측). 스크립트 틱은 항상 게임 스레드, IsInGameThread는 11묶음 것 재사용 → 03, 12묶음 계획 | 제 판단(사용자 승인된 스펙 범위 안) |
| 2026-12-07 | **Vulkan V0 마무리 + V1(13묶음)**: 백엔드는 창 만들기 전에 정함(명령줄 `--rhi` > 에디터 Developer Settings `[Rendering] RHI` > GL 기본), Vulkan이면 `GLFW_NO_API`. V1의 `FVulkanDevice`는 아직 `FRHIDevice`를 상속하지 않음(GL 모양 메서드를 V2에서 정리). 장치는 외장 우선·`r.Vulkan.Device` 이름 일부로 지정(이 PC는 NVIDIA+AMD 하이브리드, 32비트 로더 확인). 검증 레이어 32비트는 Khronos 공식 소스 같은 SDK 태그를 Win32로 빌드해 git 밖 `Tools/`에 둠(안 되면 사용자에게). 스왑체인 캡처를 증거용으로 V7보다 먼저 넣음. 셰이더 출처(빌드 때 glslc vs 런타임 shaderc)는 13묶음 탐침 결과로 14묶음에서 정함 → 10, 13묶음 계획 | 제 판단(사용자 승인된 스펙 범위 안) |
| 2026-12-07 | **GL 클립 보정 + Vulkan V2(14묶음)**: 셰이더 출처는 스펙 10의 결정대로 빌드 때 `glslc`(퍼뮤테이션마다 SPIR-V, `bin/Shaders`, 커밋 안 함, Package.ps1이 실음). 그래서 "엔진 빌드는 SDK에 의존하지 않는다"는 GL 경로에만 남는다(glslc 없으면 GL 빌드는 되고 Vulkan은 GL로 되돌아감). 이것은 V8에서 기본값을 바꿀 때 사용자에게 다시 묻는다. 32비트 shaderc는 쓰지 않음. GL 보정 행렬 `diag(-1,-1,1,-1)`로 셰이더 부호 처리를 없애고 GL 화면은 픽셀 동일해야 함. `FVulkanDevice`가 `FRHIDevice`를 상속(GL 모양 메서드는 Vulkan 뜻으로), V2 유니폼은 푸시 상수만. 비교 기준 수치는 이번 측정으로 정함 → 07, 10, 14묶음 계획 | 제 판단(사용자 승인된 스펙 범위 안) |
| 2026-12-07 | **descriptor set은 단계별(언리얼 방식)**(사용자 "언리얼대로 가볼까"): 14묶음 탐침에서 glslc 자동 배정이 두 단계가 같이 쓰는 블록에 다른 binding을 줌(정점 1, 프래그먼트 0). 셰이더 단위 이름 통합(제 판단, 사용자 "ㅇㅇ 그렇게 해")을 거쳐, 언리얼 비-bindless 경로(`SpirVShaderCompiler.inl:743-786`, `DescSetNumber = UEStage`)대로 set = 단계(정점 0, 프래그먼트 1), 소스에는 set·binding 둘 다 안 적고 빌드 단계가 단계마다 0..N을 매겨 SPIR-V를 고침. 2026-12-04의 빈도별 set(0 뷰·1 재질·2 패스)은 대체됨, 방법 B는 유지. 종류별 전역 set은 bindless 때 → 06, 10 | 확정 |
| 2026-12-07 | **Vulkan V3(15묶음)**: V3의 "기준 장면 1~3이 GL과 같음"은 실제 `UHardwareRasterizer` 지연 경로(DepthPrePass·BasePass)의 G-buffer 8첨부와 깊이 비교로 읽음(라이팅·합성은 V4). 먼저 렌더 경로의 GL 전용 부분(`FOpenGLDevice` 하드코딩, G-buffer FBO, 메시 VAO·GL 이름, `NativeHandle` 식별)을 RHI 뒤로 옮기고 GL 화면 동일 확인. Vulkan 셰이더는 `Shaders/Vulkan`에 따로(GL 낱개 유니폼 → 단계별 블록, 멤버 이름은 GL과 같게, 이름 대응 검사), 파라미터는 기존 `BuildShaderParameterLayout`/`SetParameters` 경계를 Vulkan으로 구현, VMA는 V4에서 판단, 비교용 동기 리드백은 V7에서 비동기로 바꿈, Forward·섀도 셰이더는 V4 → 15묶음 계획 | 제 판단(사용자 승인된 스펙 범위 안) |
| 2026-12-07 | **Vulkan V4(16묶음)**: V4의 "기준 장면 1~8의 최종 이미지가 GL과 같음"은 Present 직전 LDR 오프스크린을 `DebugReadbackTexture`로 비교하는 것으로 읽음(스왑체인 리드백은 V7). 배리어는 RDG `Compile()`의 전이를 패스 직전 `FRHICommandList::Transition`(GL no-op, Vulkan sync2)으로 내보냄. Present를 셰이더 맵 `FPresentShader`로 옮기고 `BackbufferTexture()` 추가. HDR 환경맵은 RHI 텍스처. 패스별 `FOpenGLDevice` 생성 제거. 에디터는 V5까지 지우기만 하고 V4는 `--game` 창만 그림. VMA는 V6까지 미룸(자원 수가 할당 한도보다 훨씬 작음). 실행 중 Ruling 9: 필터된 HDR 환경맵 장면 7만 평균 기준 0.25/255(AMD 선형 필터 반올림 최대 1/255, 8/255 초과 픽셀 0), GL은 그대로. 스왑체인은 BGRA8 UNORM(표시 셰이더가 sRGB 적용). 계획: `plans/2026-12-07-engine-refactor-batch16-vulkan-v4.md` | 제 판단(사용자 지시 "계획을 완주해놔") |
| 2026-12-08 | **Vulkan V5(17묶음)**: 에디터 ImGui를 Vulkan으로. `imgui_impl_vulkan`(저장소와 같은 1.91.5-docking 공식 다운로드)을 그대로 가져와 `FImGuiVulkanRenderer`로 감쌈. ImGui는 `BackbufferTexture()`에 LOAD로 그리는 마지막 패스(dynamic rendering, 자기 descriptor pool). 뷰포트 텍스처 핸들은 `ImGui_ImplVulkan_AddTexture` set(64비트 `ImTextureID`, `intptr_t` 캐스트 제거), serial 지연 해제. UV는 `FRHIDevice::UITextureUV()`. `FRenderTarget::TextureViewport`가 장치를 받음. Vulkan 에디터는 Developer override·RT를 진단과 함께 끄고 `Play (Window)`에 `--rhi`를 넘김. multi-viewport는 쓰지 않음. `FVulkanDevice::Initialize`가 `EVulkanInitResult`를 돌려주고 SKIP 분류를 문자열 대신 이 값으로(16묶음 수정 3을 묶음 A 정식 검수에 넣음). 에디터 UI 영역 비교 기준은 측정 뒤 결정. 게임 UI(08)는 범위 밖. 계획: `plans/2026-12-08-engine-refactor-batch17-vulkan-v5.md` → 10 | 확정(계획) |
| 2026-12-08 | **Vulkan V6(18묶음)**: 스펙 (a)안. GL43 컴퓨트 GLSL을 `Shaders/Vulkan/RayEffects.comp.glsl`로 옮기고 `FRaySceneCache` 패킹을 그대로 쓰는 `UVulkanRayTracingBackend`. RHI에 컴퓨트 표면(Storage 버퍼·storage 텍스처·`ShaderWrite`·`Dispatch`·버퍼 배리어, Vulkan만) 추가. 레이 입출력은 V4처럼 `FRHITexture*` resource 필드로 넘기고 `URayEffectsReconstruction`을 RHI·셰이더 맵으로 이전(GL 바이트 동일, 이전 전 GL RT 기준 캡처). 직렬화 enum은 늘리지 않고 Vulkan 팩토리에서 Auto/Compute→컴퓨트, Compatible→끔+이유. VMA는 쓰지 않음(RT on도 할당 100개 안팎). 장면 9는 결정적 구성을 장면 기준으로, 확률적 구성은 측정 뒤 기준 결정. RT 게이트는 synchronization validation도 켬. 계획: `plans/2026-12-08-engine-refactor-batch18-vulkan-v6.md` → 10 | 확정(계획) |
| 2026-12-08 | **Vulkan V7(19묶음)**: 스펙 "리드백 (V7)"대로 비동기 `FRHIDevice::ReadbackTexture(target, callback)`(렌더 스레드 펌프에서 콜백, 행은 위부터, 요청 없는 프레임은 리드백 일 0)와 백버퍼 캡처 `RequestBackbufferReadback`/`Engine::RequestScreenshot`/`--capture=`(`--vk-capture` 별칭). `DebugReadbackTexture`는 지우고 호출자 이전. 비교 게이트(Final·GBuffer·Ray·Editor·Cube·렌더 스레드 증거)의 GL `glReadPixels`를 같은 경로로 통일. GL 전용 실제 GL 게이트(hw-raster·raster-lighting·ray-effects·perf)는 스펙 검증 기준대로 GL에 남김(V8에서 GL 강제 필요). 계획: `plans/2026-12-08-engine-refactor-batch19-vulkan-v7.md` → 10 | 확정(계획) |
| 2026-12-08 | **V8 GL 처리 결정**(사용자 "ㅇㅇ", 열린 질문 4): V8은 기본 Vulkan, GL은 "Deprecated(진단용)"로 표시·선택 시 경고, GL 전용 코드(GL RHI·GL 레이 백엔드·GL 컨텍스트 협상·ImGui GL 백엔드)를 한곳에 모아 `ENGINE_WITH_GL` 빌드 스위치 뒤에 둠(기본 켬). GL 이점: 비교 기준 화면, 기존 실제 GL 게이트, Vulkan 불가 PC 비상용 → 10 | 확정 |
| 2026-12-08 | **Vulkan V8(20묶음)**: 해석 순서 `--rhi` > Developer Settings > **Vulkan**. `rhi.vulkan`(Stable)/`rhi.opengl`(Deprecated) 수명 서술자, GL이 골라지면 경고 1회. Vulkan 사용 불가(Unavailable·요청 GPU 없음)면 Editor·Game 모두 GL이 빌드돼 있을 때 경고와 함께 GL로, 아니면 이유 남기고 종료. GL 기준 스크립트·GL 전용 자체 검사는 GL 명시. MSBuild `EngineWithGL`(기본 true) → `ENGINE_WITH_GL`, 끄면 GL 라이브러리 미링크. 끈 빌드 대상은 Engine.lib·Template(Test는 GL 기준 하네스라 항상 켬). GL 레이 백엔드·GL 교육용 렌더러는 `Engine/Render/OpenGL/`로, GL RHI는 제자리. 계획: `plans/2026-12-08-engine-refactor-batch20-vulkan-v8.md` → 10. 완료: 묶음 A 3cad219·06ad881·7b68132, 묶음 B 36d067d·d685b50·c6529b9(Neon 한도로 B 정식 검수는 Sol). 레이 생성자는 중립 팩토리로 바인딩, Vulkan 타깃은 GL 어댑터를 쓰지 않음 | 완료 |
| 2026-12-08 | **콘텐츠 브라우저 탐색기화**(사용자 "콘텐츠 브라우저를 파일 익스플로러 기반으로, 폴더 구조도 표현 가능?" + 코디네이터 "계획 뒤 바로 구현"): 그리드는 현재 폴더의 직속 항목만(폴더 타일 먼저, 검색 중엔 하위 전체), 클릭 경로 표시줄·뒤로/앞으로/위로, 새 폴더·폴더 이름 바꾸기, 삭제는 확인 뒤 휴지통, 끌어서 폴더로 이동, 디렉터리 변경 알림으로 자동 새로고침, 탐색기에서 보기. 이동·이름 바꾸기로 깨지는 월드 참조는 고치지 않는다(알려진 한계). 패널은 `Engine/Editor/UI/FEditorContentBrowser.cpp`로 분리 → specs/2026-12-08-content-browser-explorer-design.md | 확정(요청) / 제 판단(범위·삭제 방식·분리) |
| 2026-12-02 | PBR | 미승인 → 2026-12-08 계획 11로 대체 |
| 2026-12-11 | **컴퓨트 테셀레이션·VisBuffer(계획 7)**(C10 공부 중 사용자 결정): ① 테셀레이션은 하드웨어 TCS/TES 대신 GPU 컴퓨트(Nanite 방향), 래스터도 컴퓨트 VisBuffer(B안) ② GL 백엔드를 빼고 Vulkan 전용, `VK_EXT_shader_image_atomic_int64` 필요(5060 Ti·2060 지원) ③ 땜질한 RT BVH를 분할 결과 GPU 버퍼에서 다시 만듦 ④ 에디터 선택은 VisBuffer 픽셀 리드백 GPU picking으로 `EditorEngine::PickActor` 대체. 프레임: 컴퓨트 Cull+Tessellate(모서리 두 끝점 화면 길이로 레벨, displacement, indirect) → 컴퓨트 깊이 섀도 → VisRaster(깊이32+ID32 `atomicMax`, 큰 삼각형은 HW) + MaterialResolve(기존 G-buffer 8장) → 나머지 그대로. 머티리얼 displacement·Magnitude/Center(4.0/0.5)·켬 플래그, RHI indirect·64비트 atomic. CLAUDE.md·rendering 문서의 "HW 래스터 유일 경로"·"BasePass equal depth" 문구는 변경 필요(사용자 승인 사항). A안 먼저 측정 후 B안은 제안 → 12, 04 | 아래 2026-12-12 줄로 대체 |
| 2026-12-12 | **계획 7 수정: 하드웨어 테셀레이션 + displacement**(C10 공부 중 사용자 "ㅇㅇ 고쳐달라고 해"): Nanite식 구조는 필요 없음. 컴퓨트 테셀레이션·저장된 분할 버퍼·VisBuffer 컴퓨트 래스터·분할 버퍼 BVH 재구성·GL 제거를 철회하고 렌더러 규칙 문구 변경도 불필요. ① 패스 순서 그대로, Shadow·PrePass·Base에 테셀 변형, 같은 TCS/TES(`invariant gl_Position`), 레벨 = 모서리 화면 길이 ÷ 8px, inner = 최댓값, 화면 밖·뒷면 0, `fractional_even_spacing`, TES `textureLod` 높이맵, 머티리얼 displacement·Magnitude/Center(4.0/0.5)·켬, RHI tesc/tese·PATCH_LIST·`tessellationShader`, GL `GL_PATCHES` ② 땜빵 BVH 교체, 테셀 메시의 RT 처리(displacement 무시 vs 낮은 레벨로 구운 메시)는 열린 질문 ③ Identity 장 1픽셀 영역 리드백 GPU 선택, 빈 곳 클릭 = 해제(사용자 확정) ④ 포워드 반투명(Composite 뒤·Grid 앞, 뒤→앞, Phong+알파, 깊이 테스트만), clear glass는 기존 경로 ⑤ 거리 컬링(`MaxDrawDistance`)·그림자 컬링, displacement 바운드 확장 ⑥ GPU-driven·HZB 컬링, 클러스터 LOD는 나중. 파일 이름을 `12-hardware-tessellation-displacement.md`로 바꿈 → 12, 04 | 확정, 순서는 제안 |
| 2026-12-12 | **테셀 메시의 RT 처리 = 구운 메시**(사용자 "② displacement를 구운 메시 … ㅇㅇ"): 화면은 래스터 TES, BVH에는 머티리얼·메시가 바뀔 때 한 번 정해진 레벨로 쪼개고 밀어 구운 메시. RT 그림자·반사·GI가 솟은 모양 기준, 메모리·BVH 빌드 비용 증가는 감수. 굽기는 TES와 같은 변위 공식((h−Center)·Magnitude)·같은 높이맵 샘플링을 공유. 기각: displacement 무시, 레이로 높이맵 직접 따라가기. 남은 결정: 구울 레벨(메시당 고정 레벨 또는 목표 삼각형 수)과 메모리 상한 → 12 | 확정 |
| 2026-12-12 | **계획 8: B-스플라인 높이 곡면 랜드스케이프**(C11 공부 중 사용자 아이디어 "랜드스케이프 기능을 넣어서 … 컴포넌트에서 그 값들을 조정해서 랜드스케이프를 만든다", B-spline 제안에 "ㅇㅇ 그렇게 넣고"): `ULandscapeComponent : UMeshComponent`가 높이 제어점 격자(`Heights[NumX*NumZ]`, 간격·샘플 수·배율)를 들고, 값이 바뀌면 open uniform knot 3차 텐서곱 B-스플라인 곡면을 CPU에서 샘플링해 액터 전용 메시를 다시 만듦(`FinalizeGeometry` → `MarkRenderStateDirty`). Bézier 패치 대신 B-스플라인인 이유는 국소 제어와 패치 이음새 C² 자동. 기저·법선은 09 `ComputeBasis` 재사용, Bake to Mesh는 04 출구 공유. 세부 설계(속성 표, knot, 에디터 단계, 검증)는 제 판단. 순서: `TBSpline` 뒤. 계획 7 TES 평가로 옮기기는 이후 → 13, 04 | 확정(넣기), 세부는 제 판단 |
| 2026-12-12 | **계획 9: GPU 포스트프로세스 패스 체인**(C13·C14 공부 중 사용자 "언리얼처럼, 포스트 프로세스 볼륨의 속성이나 필터에 따라서 화면 픽셀을 gpu 병렬처리하는거 … 계획에 넣어줄 수 있어?"): 지금 `Present` 한 패스(노출+ACES+sRGB)를 `AddPostProcessPasses` 체인으로 바꿈. 순서 BeforeTonemap 필터 → Bloom → AutoExposure → Tonemap → FXAA → AfterTonemap 필터 → Present(언리얼 `PostProcessing.cpp:514` EPass 축소). 효과마다 풀스크린 프래그먼트 커널 패스, 출력 RDG 텍스처가 다음 입력, 꺼진 효과는 패스 미등록. 05의 `FPostProcessSettings`에 노출(Manual/AutoHistogram)·블룸·대비·채도·비네트·FXAA·`Filters[]`(Type·Location·Weight) 추가, 필터 Weight는 볼륨 blend와 곱해 원본과 mix. 필터는 머티리얼 그래프 대신 내장 `EPostProcessFilter`(Negative·Grayscale·Threshold·Posterize·Box·Gaussian(분리형)·Median·Sharpen·Sobel·Emboss). AutoExposure는 히스토그램 컴퓨트+히스토리(리드백 없음), GL에서는 Manual. `exposureEV` CVar는 `ExposureBiasEV` 기본값으로 이전. 단계 P1~P7, P1은 기본 설정 화면 불변. `UPostProcessFilter`(CPU)는 교육용으로 둠 → 14, 05 | 확정(넣기), 세부는 제 판단 |
| 2026-12-12 | **계획 9 세부는 언리얼 기준**(사용자 "세부적인 내용은 언리얼을 참고하라하고"): 14에 적지 않은 세부(패스 순서·셰이더 식·설정 이름·기본값·blend·히스토그램·FXAA 값)는 언리얼 코드를 읽고 따르고, 문서와 다르면 언리얼을 따라 문서를 고친다. 참고 위치 표를 14에 둠. 우리 판단은 축소(내장 필터 목록, 모바일·DOF·TSR 제외)뿐 → 14 | 확정 |
| 2026-12-12 | **계획 9 패스 끊는 기준**(사용자 "이걸 그냥 present 안에 넣으면 되는거 아니냐" → 언리얼 확인 "언리얼도 실제로 패스가 그렇게 분리되어 있어?"): 점 연산(노출·ACES·대비·채도·비네트·점 연산 필터·블룸 더하기)은 Tonemap 한 패스에, 다른 픽셀의 이번 결과가 필요한 히스토그램·블룸 만들기·FXAA·이웃 필터·가우시안 가로/세로만 별도 패스. 언리얼 `PostProcessing.cpp` 1428·1473·1586·1111·1651·1670, `PostProcessTonemap.usf` 근거 → 14 | 확정(언리얼 기준 원칙) |
| 2026-12-12 | **계획 9는 최상위 그래프의 단계 하나**(사용자 "present add할때 present 내부에서 그것들을 add해주는거 아니야? draw에서 조립되는 pass 자체 말이야"): 언리얼 `Render`는 단계마다 함수 하나(`RenderBasePass`·`RenderLights`·…·`AddPostProcessingPasses` 4329)를 부르고 함수 안에서 여러 패스를 AddPass, 따로 Present 없이 `PassSequence(ViewFamilyOutput)`(PostProcessing.cpp:637)가 마지막 켜진 패스를 출력 타깃에 씀. 우리도 `AddPresentPass`를 `AddPostProcessingPasses`로 바꾸고, 효과별 패스는 그 안에서 등록, 마지막 켜진 패스가 sRGB까지 하고 출력에 씀 → 14 | 확정(언리얼 기준 원칙) |
| 2026-12-12 | **계획 10: 라이팅을 언리얼 순서로**(사용자 "언리얼도 우리처럼 RasterLighting → (RayEffects) → Composite 해서 지연 렌더링하니? 그게 아니면 우리도 RenderLights → (반사·스카이·반투명·포그 …) → AddPostProcessingPasses로 간소화해놓는게 나을 것 같은데"): 언리얼은 Composite 없이 단계마다 SceneColor에 가산(`LightRendering.cpp` 2660, `IndirectLightRendering.cpp` 1560), 그림자 마스크를 라이트 **앞**에서 만들어 `RenderLight`(630)가 읽음. 우리 Composite는 조명 뒤에 RT 그림자를 구해서 생긴 단계. 바꿈: RenderDiffuseIndirect → RenderLights(라이트별 마스크: 섀도 맵 또는 RT 그림자) → RenderReflections → PostProcessing, `LightingDirect`·Composite 제거, RayEffects를 쓰임새별로 나누고 백엔드·재구성은 재사용. RT off 계약·RT off 화면 불변 유지, 단계 L1~L3. 세부는 언리얼 기준 → 15 | 확정(방향), 세부는 제 판단 |
| 2026-12-12 | **계획 10 조명 단계 = 언리얼대로 4단계, 그림자만 안으로**(사용자 "언리얼대로 4단계 유지(그림자만 안으로)로 가도록 하자 … 리팩토링 계획에 넣도록 해"): 최상위 단계 함수 `RenderShadowDepthMaps` → `RenderPrePass` → `RenderBasePass` → `RenderDiffuseIndirect` → `RenderLights`(안에서 라이트마다 ShadowMask[섀도 맵 투영 / RT 그림자+디노이즈] → LightPass) → `RenderReflections` → `RenderTranslucency` → `AddPostProcessingPasses`. GI·반사는 라이트 수와 무관해서 `RenderLights` 밖 별도 단계(언리얼과 같음), 래퍼 함수 없음. 에디터 그리드는 PostProcessing 안(언리얼 EditorPrimitive, 사용자 "ㅇㅇ 맞음"). 계획 7·9·10을 합친 목표 그래프는 15와 06 R6a에 → 15, 06 | 확정 |
| 2026-12-08 | **계획 11: PBR 재질**(사용자 PBR 보류 해제): 재질은 PBR 속성 한 벌만 저장하고 셰이딩 모드가 그 값을 Phong 인자나 BRDF 인자로 바꿔 씀, PBR 모드는 Cook-Torrance + Lambert, 모드 선택은 셰이더 퍼뮤테이션 → 16 | 확정 |
| 2026-12-12 | **계획 11 확정·등록**(고컴그 C15 공부 중 사용자 "우리는 강의자료에 나온 식대로 가자", "강의에서 정의하는 머터리얼 속성이 있네, 그걸 따라가자", "강의 자료에 맞게 + 우리가 얘기한 내용에 맞게 계획 등록"): ① 식은 강의 그대로 D = GGX(p.13)·G = Cook-Torrance V자 홈(p.15)·F = Schlick(p.19)·`F·D·G/4(n·l)(n·v)`(p.21), r = Roughness 그대로(언리얼 Smith·α=R² 안 씀) ② 재질 속성은 강의 p.25–29: BaseColor·Metallic·Roughness·Normal·AO·Micro Occlusion(+Emissive), 언리얼식 Specular 없음, 비금속 F0 = 0.04 ③ Phong 모드는 기본 Phong 유지, 스페큘러만 강의 p.12 정규화 `D_blinn`(`ks·π·D_blinn/4 = ks·(n+2)/8·(N·H)^n`, n = 2/r²−2) ④ Phong/PBR은 패스를 나누지 않고 라이팅 셰이더 퍼뮤테이션 `SHADING_PBR`(Composite `GI_ON`과 같은 틀, 계획 10 뒤면 `LightPass` 등에) ⑤ Vulkan 셰이더 두 층 `Include/BRDF.glsl` + `Include/ShadingModels.glsl`, 6곳에 복사된 Blinn-Phong 줄을 모음 ⑥ GL(Deprecated)은 지금 식으로 얼리고 C++ 변환값만 받음 ⑦ 범위 P0~P4(강의의 텍스처·방향광·IBL 포함), 대기 하늘 P5는 후보, Phong ka = kd×AO·km = F0(1−R)²(추천안 채택) → 16, 05, 06 | 확정(①~⑥) / 제 판단(⑦) |
| 2026-12-12 | **계획 7~11 구현 시작·실행 순서**(사용자 "계획 등록해놓고 … ㅇㅋ면 엔진 리팩토링 쪽에 실행 땡기라고 해줘"): 작업 브랜치 `refactor/batch2` = `feature/remove-ray-backend-setting`(그리드·Ray Backend 제거, 계획 7·9·10이 전제) + main 계획 문서. 순서 10(L1→L3) → 11(P0~P4) → 9(P1~P7) → 7 → 8. 계획 10을 먼저 하는 이유: RT off 화면 불변 확인이 가능할 때 조명 구조를 바꾸고, 11은 Phong 화면과 G-buffer 배치를 바꾸므로 새 라이트 패스 위에서 함. 11 P5(대기 하늘)는 백로그로 가서 구현 안 함. 계획 8 답: 드래그 먼저, 격자 최대 64×64, 충돌 제외 → 13, 15, 16 | 확정(시작·8 답) / 제 판단(순서) |
| 2026-12-13 | **계획 11 Specular 속성 추가**(C15 공부 중 사용자 "ㅇㅇ 그렇게 바꿔보자"): 비금속 F0를 0~8%로 미세 조정하는 `specular`(기본 0.5)를 재질에 더함, `F0 = lerp(0.08·Specular, BaseColor, Metallic)`. 강의 p.28("can be overridden by specularLevel", 0%~8% 막대)이 근거. 2026-12-12 줄의 "언리얼식 Specular 없음, 비금속 F0 = 0.04"는 이것으로 대체(기본값은 그대로 0.04). G-buffer 칸 4에 Metallic과 함께 → 16 | 확정 |
| 2026-12-13 | **계획 11 반투명·유리 PBR**(C15 공부 중 사용자 "ㅇㅇ 그렇게 하자"): 알파 반투명도 ShadingModels/SHADING_PBR 공유, 디퓨즈만 opacity·스페큘러 그대로(premultiplied), opacity' = mix(opacity,1,F). RT 유리는 η→F0 = ((η−1)/(η+1))², 굴절 광선을 GGX로 샘플링(간유리), Metallic 0·transmittanceColor, 표면 하이라이트 CookTorranceBxDF. 강의 밖 판단 → 16 §3.10 | 확정 |
| 2026-12-13 | **계획 11 RT GI 여러 번 튕김**(C15 공부 중 사용자 승인): RayAccumulate 재투영 누적(prevViewProj·깊이·법선 비교로 버림)을 전제로, GI 광선이 맞은 표면의 간접 항을 IBL 대신 이전 프레임 GI 결과를 재투영해 읽음(화면 밖·불일치면 IBL). 지금 레이 백엔드 유지, Surface Cache·SDF 안 함. 강의 밖 판단 → 16 §3.11 | 확정 |
| 2026-12-14 | **Lua 스크립팅 설계안**(사용자 "ㅇㅇ", 설계 문서로 정리 요청): sol2 손 바인딩으로 시작 → 반복이 보이면 매크로 경량 리플렉션(표 하나를 Lua·Details·직렬화가 공유), 3층 구조(서브시스템 서비스 모듈 · 월드당 게임 스크립트 · 액터 스크립트) + 이벤트 버스, 액터는 (id, 세대) 핸들, 가장 큰 빈칸은 게임 UI. 구현은 "시작" 후 → 17 | 제 판단(설계안) |
| 2026-12-14 | **게임 UI 구현 시작·Play 빌드**(사용자 "게임 UI도 만들자", "플레이 버튼을 누르면 빌드되게 만들기"): 08의 런타임(FWidgetApplication, 1·2단계 위젯, SDF 쿼드 셰이더, UI 우선 입력)을 계획 12로 구현, 위젯 편집기·에셋 저장·Lua 연결은 뒤로. Play (Window)는 생성 프로젝트에서 Game 구성을 먼저 빌드하고 성공하면 <Project>-Game.exe 실행, 엔진 레포 Test.exe는 지금처럼. PIE는 이미 매 Play마다 Lua를 다시 읽음. v1 글꼴은 Inter(라틴)만, 아틀라스는 첫 사용 때 굽고 글꼴 목록을 둬서 한글 글꼴을 나중에 추가 가능 → 08, 계획 12 | 확정(시작) / 제 판단(Play 해석·글꼴) |
| 2026-12-14 | **계획 13: 게임 모듈 DLL·Play 빌드 재로드·리플렉션**(사용자 "플레이 버튼이 아예 빌드를 담당하게 하고, VS에서 빌드하면 변수 등이 바인딩되어 에디터에 들어가게", "아예 처음부터 해버리자"): 에디터 구성은 런처 exe + Engine.dll(전역 전부) + <Project>.dll(게임 코드), Game 구성은 monolithic 유지. Play = 게임 DLL 빌드 → 바뀌었으면 월드 텍스트 저장 → 모듈 해제·복사본 로드 → 복원 → PIE. PIE 복사·Undo를 직렬화 텍스트로, 팩토리·CVar에 모듈별 해제, 매크로 리플렉션으로 Details·직렬화 자동. 게임 UI B·C묶음보다 먼저 → 18 | 확정(방향) / 제 판단(A안·런처·Undo 텍스트) |

## 열린 질문 (구현 시작 전 사용자에게)

1. 위 단계 순서가 괜찮은가. 특히 계획 1 + R0~R2를 첫 묶음으로.
2. RT 그림자를 고급 옵션으로 남길지(제 판단: 남김).
3. CPU 절두체 컬링을 R6c에 같이 넣을지(제안: 넣음).
4. GL 3.3 폴백을 계속 지원할지. R7 인스턴싱 설계가 달라진다(제안: 유지, Vulkan 전까지).
5. 교육용·Deprecated 렌더러를 FScene으로 옮길지(제안: 옮기지 않고 `ExtractRenderScene` 어댑터로 둠).
6. 라이트맵을 언제 넣을지(지금은 미승인). PBR은 계획 11(16)로 답함.

## 지켜야 할 기존 계약 (요약, 원문은 루트 `CLAUDE.md`)

- RT off는 레이 백엔드를 초기화·할당·업로드·드로우·디스패치·동기화하지 않는다.
- 메시 하나를 1/100/1000 액터가 공유하면 업로드 1회, 인스턴스당 드로우(R7 뒤에는 instanced draw).
- `UMesh::AssetId()`는 바뀌지 않는다. 기하 변경은 `GeometryRevision`으로.
- Flat·Gouraud·Phong은 서로 다른 셰이딩 단계를 유지한다.
- 새 엔진 헤더·소스는 6개 프로젝트/필터 파일 모두에 등록한다.
- Developer Settings는 에디터 전용이고 Game 산출물에 연결하지 않는다.
- `GenerateSphere` 정점 순서와 코스 `FTransform` 투영 규약은 건드리지 않는다.
