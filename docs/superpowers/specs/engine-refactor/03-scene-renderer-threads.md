# 계획 2-B. FScene·렌더러·인스턴싱·스레드 (R5~R8)

Status: **Implemented**. Scene proxies, render threading and instancing are implemented; parallel command recording remains future work. The plan below is historical; see [00-index.md](00-index.md) and the audit for current scope and outstanding verification.

## 단계 R5~R8
| 단계 | 내용 | 확인 |
|---|---|---|
| R5 | 지속 `FScene` + 프리미티브 프록시 + `SendAllEndOfFrameUpdates`(dirty 컴포넌트만). `FSceneView`로 카메라 분리. `ExtractRenderScene`은 프록시에서 만드는 어댑터로 남겨 교육용·구형 렌더러 호환 프록시 저장 구조는 아래 "R5 FScene 프록시 저장"(결정, 2026-12-04) `EnqueueRenderCommand`(즉시 실행)도 여기서 도입 | 정지 장면에서 프록시 갱신 0, 이동한 액터만 갱신 |
| R6 | `FViewportClient`(에디터 RT→ImGui::Image / 게임 백버퍼) → 하나의 `FSceneRenderer` | 에디터·게임 같은 장면 같은 결과 |
| R6a | 렌더러를 패스로 나누기(깊이 PrePass 추가, BasePass는 깊이 EQUAL·쓰기 끔) → 세부는 [06-render-graph.md](06-render-graph.md) | 패스별로 나눈 뒤 결과 동일(스크린샷), RT off 계약 유지 |
| R6r | 얇은 RHI 층 + GL 구현 → 세부는 [07-rhi.md](07-rhi.md) | 화면 동일(스크린샷), RT off 계약 유지 |
| R6b | 렌더 그래프(RDG식 `FRDGBuilder`) → 세부는 [06-render-graph.md](06-render-graph.md) | 결과 동일, 그래프 덤프, 안 쓰는 패스 제거 |
| R6c | Backface Culling·섀도 맵·Gouraud/Flat 포워드 그래프(결정) → 세부는 [06-render-graph.md](06-render-graph.md) | 뒷면 미렌더, 음수 스케일·양면 재질 정상, RT off 그림자, Gouraud 포워드 |
| R6.5 | 메시 섹션 표: `UMesh`에 섹션(`firstIndex`, `indexCount`, 기본 머티리얼 슬롯)을 둔다. 임포트·`MergeWithSlots`·`.mesh` 로드 때 같은 머티리얼 삼각형을 연속 인덱스로 정렬해 섹션을 만든다. 지금은 삼각형마다 `triMaterial`(`Mesh/UMesh.cpp` `materialForTri`)이고 `FRenderMeshInstance`가 인스턴스마다 `materialSlots` 벡터를 복사한다(`Render/FRenderScene.h:60-79`). `.mesh` 형식에 섹션 표를 추가(예전 `.mesh` 읽기 호환 없음, BasicShapes는 다시 굽기) | 다중 머티리얼 FBX가 섹션 수만큼 드로우, 결과 동일 |
| R7 | 인스턴스 데이터 분리: 공유 GPU 에셋은 `UMesh`가 소유한 `FMeshRenderData`다([07-rhi.md](07-rhi.md) ③-7, 지금은 `Render/FGPUMeshResource.h:9` AssetId 키). 인스턴스 버퍼 슬롯은 FScene의 `PackedIndex`를 따른다. (메시, 섹션)별 인스턴스 배치 + 인스턴스 버퍼(model 행렬·머티리얼 오버라이드 ID), GL43은 SSBO + instanced draw, GL33은 기존 인스턴스당 드로우 유지 **패스별 draw 명령 캐시**와 함께 도입(결정, 아래 "R7 draw 명령 캐시") | 큐브 1000개: 업로드 1회, 드로우 콜 수 감소(Stats) |
| R7.5 | 스레드 분리 (사용자 승인, 2026-12-02; R6a·R6b 그래프가 렌더 스레드가 실행할 단위라 그 뒤로 옮김): (1) 렌더 스레드 분리. 게임 스레드 1 + 렌더 스레드 1. 게임 스레드가 프레임 N+1을 계산하는 동안 렌더 스레드가 프레임 N을 그린다. 펜스 하나로 렌더 스레드가 최대 한 프레임만 뒤처지게 한다(언리얼 `FFrameEndSync`). 게임 스레드는 `SendAllEndOfFrameUpdates`에서 프록시 변경을 렌더 명령 큐(`ENQUEUE_RENDER_COMMAND` 같은 람다 큐)로 넘기고, FScene·프록시·GL 컨텍스트는 렌더 스레드만 만진다(GL 컨텍스트를 렌더 스레드에 make current, ImGui는 게임 스레드에서 draw data를 만들고 복사본을 렌더 스레드가 그림). 선행 조건: R5 지속 프록시, 에디터 뷰포트 렌더를 `DrawUI` 밖으로 뺀 것(R1·R6). Lua VM과 ImGui 프레임 구성은 게임 스레드에 둔다. 렌더 스레드 켜기/끄기 옵션을 둔다(끄면 같은 명령 큐를 게임 스레드에서 바로 실행, 디버깅·테스트용). 수명 관리는 아래 "R7.5 (1) 렌더 스레드 수명". (2) 태스크 시스템(Vulkan 기반이 안정된 뒤): 액터 Tick·충돌·컬링 같은 병렬 일. 틱 그룹과 선행 조건(prerequisite)이 동시에 돌 수 있는 범위를 정한다. 기존 `Engine/Threading/ThreadPool.h`(CPU 래스터라이저용 고정 워커 풀, GL 안 만짐)를 출발점으로 쓴다. (3) Vulkan 뒤: 패스별 커맨드 버퍼 병렬 기록(GL은 컨텍스트가 한 스레드에 묶여 불가) (4) 틱 병렬화(사용자 승인, 2026-12-03): R3의 `FTickTaskManager`를 태스크 그래프 위로 올린다. 1단계 모든 틱을 게임 스레드 큐로(그래프 구조 검증), 2단계 `bRunOnAnyThread` 틱과 물리만 워커로. 세부는 아래 "R7.5 (4) 틱 병렬화". `SendAllEndOfFrameUpdates`를 시작·마무리 2단계로 나눌지 검토 | 프레임 결과 동일, 게임·렌더 스레드 시간이 겹치는지 계측(Stats), 종료 시 스레드 정리 |
| R8 | 오디오 자리(빈 서브시스템) | 빌드만 |

Vulkan 백엔드 구현은 R8 뒤의 단계다([07-rhi.md](07-rhi.md) ③). 이 단계들은 Vulkan으로 옮길 때 바뀌는 곳이 렌더러·RHI 층으로 좁혀지도록 구조를 먼저 맞춘다. 설계 기준은 Vulkan이고 GL은 임시 백엔드다(사용자, 2026-12-03).

## 단계별 세부 (검토 반영)
- **R5 전제(차단)**: (1) 렌더 동기화는 `USceneComponent::worldDirty_`를 쓸 수 없다. `GetWorldMatrix()`가 읽는 순간 지운다(`Engine/World/USceneComponent.cpp:65-76`). 별도 render-state dirty 플래그를 두고, public 필드 직접 수정·공유 `UMaterial` 실시간 편집(`EditorEngine.cpp:1266, 1664`)은 리비전 비교로 감지한다. (2) FScene은 활성 월드(에디터 월드 또는 PIE 월드)에만 붙인다. Undo/Redo 스냅샷·클립보드 월드에는 붙이지 않고, `SetEditorWorld`·`OnPlay`/`OnStop`에서 교체·정리한다. (3) `ExtractRenderScene(world, camera)`를 직접 부르는 테스트·구형 경로(`Test/WorldRendererRoutingTest`, `RenderPerformanceInvariantTest:304`, `MaterialOpticsTest:115`, `Test/main.cpp:830, 2021`, `Engine/Render/URenderer.cpp:184`)를 위해 FScene이 없는 월드는 지금처럼 즉시 추출하는 폴백을 남긴다. R5 단독 단계에서는 `UWorldRenderer`가 FScene → `FRenderScene` 어댑터로 읽고, R6에서 직접 소비로 바꾼다.
- **에디터 뷰포트 렌더를 UI 밖으로 (후보, 2026-12-02 공부 중, 사용자 결정 전 / R1·R6에 합침)**: 지금 `EditorEngine::Render`(`Engine/Editor/EditorEngine.cpp:684`)는 PIE Tick(692) → `DrawUI`(693) → `ImGui::Begin("Viewport")`(738) 안의 `DrawViewport`(1858) → `worldRenderer_.Render`(1895) 순서라, 월드 렌더가 ImGui 위젯 그리기 도중에 일어난다. 언리얼 `UEditorEngine::Tick`은 월드 Tick을 끝낸 뒤 뷰포트를 따로 그리고(`UpdateSingleViewportClient` → `FViewport::Draw`), Slate가 나중에 그 결과를 합성한다. 같은 순서로 나눈다: World.Tick(R1) → 뷰포트 렌더(R6 `FViewportClient::Draw`, 렌더 타깃에) → UI(`FUIApplication` BeginFrame~EndFrame에서 `ImGui::Image`로 그 타깃을 붙이기만). 주의: 뷰포트 크기는 ImGui 레이아웃이 정하므로 렌더 단계는 직전 프레임의 Viewport 창 크기를 쓴다(크기 바뀔 때 한 프레임 늦음, 언리얼도 같음). 기즈모·피킹은 그 프레임에 렌더에 쓴 카메라를 UI 단계에 넘겨 쓴다. 바뀌는 확인 기준: 에디터 프레임에서 `worldRenderer_.Render`가 ImGui NewFrame~Render 구간 밖에서 1회.
- **R6 이름·계약(차단)**: `FSceneRenderer`는 새 클래스가 아니라 `UWorldRenderer`의 다음 이름(또는 그 내부 구현)으로 정의한다. 에디터·게임이 렌더러를 각각 정확히 한 번 부르는 계약(`CLAUDE.md` Normal rendering contract, `Test/WorldRendererRoutingTest.cpp:108-109`의 문자열 검사)을 R6에서 테스트·CLAUDE.md와 함께 고친다.
- **R7 배칭 단위·계약(차단)**: 배치 키는 (메시 AssetId, 섹션, diffuse 텍스처)다(지금 인스턴스마다 텍스처 바인딩·슬롯 구간 드로우, `Engine/Render/UHardwareRasterizer.cpp:432-433, 839-874`). 인스턴스 버퍼에 model 행렬, `uObjectIdentity`, `uMaterialIdentity`, 스칼라 머티리얼을 넣는다. G-buffer 셰이더는 GLSL 330 계약(`CLAUDE.md`)이라 GL43 SSBO 경로는 430 분기가 필요하다. `Test/RenderPerformanceInvariantTest.cpp:89-111, 132-192`의 셰이더 문자열·시그니처 검사와 `Test/main.cpp:5858`, CLAUDE.md의 "인스턴스마다 indexed draw 1회" 문구를 함께 고친다. R7은 계획 1 뒤에 한다(공유 메시가 있어야 효과가 난다).
- **순서 메모**: R8(오디오 자리)은 기존 `USubsystemManager`만 쓰므로 언제든 가능.

## R5 FScene 프록시 저장 (결정, 2026-12-04, 사용자 "ㅇㅇ 그렇게 하자")

Historical plan detail.  언리얼 근거 경로는 `Engine/Source/Runtime/` 기준.

- 지금: 매 프레임 `ExtractRenderScene`으로 `FRenderScene`을 새로 뽑는다(`Engine/Render/UWorldRenderer.cpp:338`). R5에서 **지속 `FScene`**으로 바꾼다.
- `FScene`이 프록시와 병렬 배열(월드 행렬, 이전 프레임 행렬, 바운드 등)을 **지속 배열**로 관리한다. 씬 정보(`FPrimitiveSceneInfo`)마다 자기 `PackedIndex`(병렬 배열 안 칸 번호)를 가진다(언리얼 `Renderer/Public/PrimitiveSceneInfo.h:590`).
- 추가: 배열 끝에 넣고 `PackedIndex`를 정한다. 제거: swap-remove. 끝 칸을 빈 칸으로 옮기고, 자리를 옮긴 프록시의 `PackedIndex`를 갱신한다.
- 컴포넌트는 칸 번호를 모른다. 프록시 포인터(또는 핸들)만 든다(언리얼 `UPrimitiveComponent::SceneProxy`, `Engine/Classes/Components/PrimitiveComponent.h:2138`).
- 트랜스폼 갱신: `SendAllEndOfFrameUpdates`가 "프록시 포인터 + 새 행렬(+이전 행렬)"을 렌더 명령으로 보낸다. 렌더 스레드가 프록시의 씬 정보에서 `PackedIndex`로 칸을 찾아 쓴다(언리얼 `FScene::UpdatePrimitiveTransform_RenderThread` `Renderer/Private/RendererScene.cpp:1570`, `PrimitiveTransforms[PrimitiveSceneInfo->PackedIndex] = LocalToWorld` 6309).
- 칸 번호는 렌더 쪽만 안다. 이 번호는 [02](02-loop-tick-components.md)의 dirty 목록 인덱스(`componentsNeedingEndOfFrameUpdate_` 안 위치)와 **별개**다.
- R7 인스턴스 버퍼는 이 병렬 배열을 GPU로 올린 것이고 슬롯 = `PackedIndex`다.
- 씬 추가 때 패스별 draw 명령을 만든다(아래 "R7 draw 명령 캐시").
- 확인: 액터 추가·삭제를 섞어도 남은 프록시가 제 행렬로 그려짐(swap-remove 뒤 `PackedIndex` 갱신), 움직인 액터만 행렬 칸이 바뀜, 정지 장면에서 렌더 명령 0.

### 렌더 명령 인터페이스를 R5에 먼저 도입 (결정, 2026-12-04, 사용자 "ㅇㅇ 그렇게 가고")

- 빈틈: 아래 AddPrimitive 경로(R5)는 "렌더 명령으로 넘긴다"고 했는데, 렌더 명령 큐는 R7.5에서 생긴다. 그래서 R5~R7 사이 정의가 필요하다.
- **R5에서** `EnqueueRenderCommand(const char* name, F&& cmd)`를 만든다. 처음에는 `cmd()`를 즉시 실행한다.
- **R7.5에서는** 함수 안만 람다 큐 + 렌더 스레드 실행으로 바꾸고, 호출부는 그대로 둔다. 렌더 스레드 off 옵션(아래 "R7.5 (1) 렌더 스레드 수명", 즉시 실행)과 같은 동작이다.
- 매크로는 필수가 아니다. 언리얼 `ENQUEUE_RENDER_COMMAND`(`Engine/Source/Runtime/RenderCore/Public/RenderingThread.h:1102`)는 이름으로 고유 타입을 만들어 프로파일러에 표시하는 용도다. 우리는 이름 문자열을 프로파일링 표시에 쓴다.
- **규칙**: 람다는 값으로 캡처한다(프록시 포인터, 행렬 값 복사). 게임 스레드 객체를 참조로 캡처하지 않는다.
- **프레임 렌더도 같은 인터페이스**: 게임 스레드가 프레임 끝에 뷰 정보(카메라 행렬, 뷰포트 크기, 후처리 설정 등)를 값으로 복사해 `EnqueueRenderCommand("DrawScene", ...)` 하나를 보낸다. 그 람다 안(렌더 스레드)에서 FScene 업데이트(추가·삭제 대기 목록 처리) → 렌더 그래프 빌드 → `Execute`. 그래프 패스 안은 이미 렌더 스레드라 다시 Enqueue하지 않는다.
  - 언리얼 근거(5.9, `Engine/Source/Runtime/Renderer/Private/SceneRendering.cpp`): `FRendererModule::BeginRenderingViewFamilies`(5385)가 렌더러마다 `SceneRenderBuilder.AddRenderer(..., 람다)`(5550)를 등록 → 빌더가 렌더 스레드로 넘긴 뒤 람다 안에서 `RenderViewFamily_RenderThread`(5241) → 렌더 스레드에서 `FRDGBuilder GraphBuilder(RHICmdList)`(5885)를 만들고 `GraphBuilder.Execute()`(5887). (5.9에는 `ENQUEUE_RENDER_COMMAND(FDrawSceneCommand)`가 없다.)
- 확인: R5에서 즉시 실행 모드로 결과 동일, R7.5에서 함수 안만 바꿨을 때 호출부 변경 0.

### 프리미티브 추가·갱신 경로 (결정, 2026-12-04, 사용자 "우리도 이런 비슷한 경로로 해서 addprimitive 해서 굽게 하자")

언리얼 `FScene::AddPrimitive` 방식. 근거 경로는 `Engine/Source/Runtime/` 기준.

- **게임 스레드**: 컴포넌트 등록 → `FScene::AddPrimitive(component)`(언리얼 `Engine/Private/Components/PrimitiveComponent.cpp:649` → `Renderer/Private/RendererScene.cpp:1334` → `BatchAddPrimitivesInternal` 1375) → `component->CreateSceneProxy()`(1451)로 프록시 생성(컴포넌트 값을 복사한 렌더용 사본) → 렌더 명령으로 전달(`ENQUEUE_RENDER_COMMAND(AddPrimitiveCommand)` 1505).
  - 컴포넌트는 직접 바인딩하지 않고 draw 명령도 만들지 않는다. 여기까지가 컴포넌트 쪽 일이다.
  - 재질은 렌더용 재질 프록시로 넘긴다(게임 스레드 `UMaterial`을 렌더 스레드가 직접 읽지 않음).
- **렌더 스레드**:
  - 추가 요청은 "추가 대기 목록"에 넣는다(`AddPrimitiveSceneInfo_RenderThread` 1067).
  - 프레임 렌더 시작 때 FScene 업데이트가 목록을 한꺼번에 처리한다: 배열 삽입 → `PackedIndex` 결정(`FPrimitiveSceneInfo::AddToScene` 6487) → 패스별 명령 굽기(`CacheMeshDrawCommands` 6672 → `PrimitiveSceneInfo.cpp:587`, 아래 "R7 draw 명령 캐시").
  - 삭제도 대기 목록으로 처리한다: swap-remove → 옮긴 프록시의 `PackedIndex` 갱신 → 그 프록시의 명령 제거.
- **재질·메시가 바뀔 때**: `MarkRenderStateDirty` → `SendAllEndOfFrameUpdates`에서 프록시 삭제 + 재생성(둘 다 렌더 명령) → 렌더 스레드에서 옛 명령 제거, 새 명령 굽기.
- **트랜스폼만 바뀔 때**: 인스턴스 칸만 갱신한다(명령 유지).
- **렌더 스레드가 없거나 꺼져 있으면**: 기존 결정(R7.5 (1))대로 렌더 명령을 즉시 실행한다. R7.5 전(R5~R7)에는 이 모드로 같은 경로를 탄다.
- 확인: 액터를 스폰한 다음 프레임에 그려짐, 같은 프레임 안의 추가·삭제가 섞여도 남은 프록시의 `PackedIndex`가 맞음, 재질 교체 시 그 프록시 명령만 다시 구워짐.

## R7 draw 명령 캐시 (결정, 2026-12-04, 사용자 "우리 계획에도 그걸 넣어놓자ㅇㅇ")

Historical plan detail.  언리얼 `FMeshDrawCommand` 방식. 근거 경로는 `Engine/Source/Runtime/` 기준.

- **만드는 시점**: 프록시가 `FScene`에 추가될 때 패스별(ShadowDepth, PrePass, BasePass, …)로 draw 명령을 만들어 캐시한다. 메시·텍스처 업로드 때가 아니다. 같은 메시라도 컴포넌트마다 재질이 다를 수 있어서다.
- **명령 내용**: PSO 키([07-rhi.md](07-rhi.md) ③-6), VB, IB, 섹션(`firstIndex`·`indexCount`, R6.5), 인스턴스 칸(`PackedIndex`, 위 "R5 FScene 프록시 저장"), 재질 텍스처 바인딩.
- **매 프레임**: 패스 람다는 보이는 명령만 돌며 bind + draw만 한다. 판단·조회는 하지 않는다.
- **다시 만드는 경우**: 재질 교체, 메시 교체·형상 변경(`GeometryRevision`), 프록시 생성·삭제. 즉 `MarkRenderStateDirty` 경로다.
- **트랜스폼 변경**: 명령은 그대로 두고 인스턴스 칸만 갱신한다(`MarkRenderTransformDirty` 경로). 행렬과 스칼라 머티리얼 값은 명령 밖 인스턴스 버퍼에 둔다.
- **정렬·배치**: 명령을 PSO 기준으로 정렬하고, R7 배치 키(AssetId, 섹션, 텍스처)로 묶어 인스턴스 배치(`instanceCount`)를 만든다. 그래서 R7과 함께 도입한다.
- 언리얼 근거: `FPrimitiveSceneInfo::CacheMeshDrawCommands`(`Renderer/Private/PrimitiveSceneInfo.cpp:587`) → 스태틱 메시 프록시가 메시 배치(VB·IB·섹션)를 채움(`Engine/Private/StaticMeshSceneProxy.cpp:672/1188`) → 패스 프로세서가 명령 생성(`MeshPassProcessor.inl:57/124`) → 제출 `FMeshDrawCommand::SubmitDrawBegin`(`Renderer/Private/MeshPassProcessor.cpp:1249`), `SubmitDrawEnd`(1333)의 `DrawIndexedPrimitive`(1352).
- 확인: 정지 장면에서 명령 재생성 0, 액터 이동은 명령 재생성 없이 인스턴스 칸만 갱신, 재질 교체한 프록시만 재생성, 같은 메시·재질 큐브 1000개가 배치 하나로 그려짐(Stats).

## R7.5 (1) 렌더 스레드 수명 (사용자 승인, 2026-12-03 "ㅇㅇ 넣도록 해라")

Historical plan detail.

- **생성 시점**: GL 컨텍스트(RHI) 초기화 뒤, 월드 로드 전에 만든다. 언리얼 순서 `PostInitRHI` → `InitRenderingThread`(`Engine/Source/Runtime/Launch/Private/LaunchEngineLoop.cpp:3963-3968`). 워커 풀(`FTaskGraph`)은 그보다 먼저 만든다(같은 파일 2604).
- **`FlushRenderingCommands()`**: 게임 스레드가 렌더 명령 큐가 빌 때까지 기다린다. 부르는 곳: 창 크기 변경, 월드 교체(PIE 시작/종료, `SetEditorWorld`), 셰이더 리로드.
- **지연 삭제**: 프록시와 GL 리소스는 게임 스레드에서 직접 `delete`하지 않는다. 삭제를 렌더 명령으로 큐에 넣는다. 컴포넌트 파괴, 메시 교체, 머티리얼 교체 경로 모두 포함.
- **종료 순서**: `FlushRenderingCommands()` → 렌더 스레드 join → RHI 종료(GL은 컨텍스트 해제, Vulkan은 `FRHIDevice::WaitIdle()` → 리소스 파괴 → 디바이스·인스턴스 파괴, [07-rhi.md](07-rhi.md) ③-5).
- **렌더 스레드 옵션을 끈 경우**: 같은 인터페이스로 동작한다. 명령은 넣는 즉시 실행되고 `FlushRenderingCommands()`는 아무것도 하지 않는다.
- 확인: 창 크기 변경·PIE 시작/종료·셰이더 리로드를 반복해도 크래시·GL 오류 없음, 컴포넌트 파괴 직후 프레임에도 삭제된 프록시를 그리지 않음, 종료 시 스레드·GL 이름 누수 없음(옵션 켬/끔 둘 다).

## R7.5 (4) 틱 병렬화 (사용자 승인, 2026-12-03 "ㅇㅇ 넘겨")

Historical plan detail.  언리얼 근거 경로는 `Engine/Source/Runtime/` 기준(UE 5.9).

### 새 객체

- **`FTask`**: 실행 함수, `std::atomic<int> remainingPrereqs`, 후행 태스크 목록, 실행 스레드(`GameThread` / `AnyThread`), 완료 플래그. 끝나면 후행들의 카운터를 하나씩 줄이고, 0이 된 후행을 그 실행 스레드의 큐에 넣는다.
- **`FTaskGraph`**: `Engine/Threading/ThreadPool.h`를 확장한다. 워커 공용 큐 + 게임 스레드 전용 큐. 엔진 시작 때 한 번 만든다(언리얼 `Launch/Private/LaunchEngineLoop.cpp:2604` `FTaskGraphInterface::Startup` → 게임 스레드 `AttachToThread`).
- **`IsInGameThread()`**: 시작할 때 게임 스레드 id를 저장해 두고 비교한다.

### `FTickFunction`에 추가 (R3 구조 위에)

- 공개: `Prerequisites`(약한 참조 목록), `AddPrerequisite`/`RemovePrerequisite`(언리얼 `Engine/Private/TickTaskManager.cpp:2481`), `bRunOnAnyThread`.
- 내부: `visitedFrame`, `queuedFrame`, `actualTickGroup`, 이번 프레임의 `FTask*`.

### `FTickTaskManager`

- **StartFrame**: 매 프레임 `QueueTickFunction`(`TickTaskManager.cpp:2622`) 방식의 DFS로 그래프를 새로 만든다.
  - visited/queued 표시로 순환을 감지하고, 순환 간선은 경고 후 버린다.
  - 파괴된 선행은 목록에서 지운다. 꺼진 선행은 무시한다.
  - 실제 그룹 = max(선행의 실제 그룹, 희망 그룹, 현재 그룹). StartPhysics/EndPhysics로 밀리면 다음 일반 그룹으로 보낸다(`CanDemoteIntoTickGroup`, 같은 파일 136). 밀릴 때 디버그 로그 한 줄.
- **RunTickGroup**: 그 그룹에서 카운터가 0인 태스크를 큐에 넣는다. 게임 스레드는 그룹이 끝날 때까지 자기 큐를 비우며 기다린다(`Core/Private/Async/TaskGraph.cpp:1477` `WaitUntilTasksComplete`, 1523 `ProcessThreadUntilRequestReturn`).
- **물리**: `FStartPhysicsTickFunction`이 솔버 스텝 태스크를 워커에 던지고 바로 돌아온다. `FEndPhysicsTickFunction`(이때 추가)이 그 완료를 기다린다.
- 나중으로 미룸: `ShouldConsiderPrerequisite`(701), `EndTickGroup` 연장, `QueueTickFunctionParallel`(2713), 고우선순위 틱.

### 안전장치

- 트랜스폼 setter, `MarkRender*Dirty`, 프레임 끝 목록 등록에 디버그 빌드 `assert(IsInGameThread())`. 월드 공유 배열에 동시에 Add하면 경쟁이 생기기 때문이다(언리얼 `Engine/Private/LevelTick.cpp:1013-1014`, `Engine/Private/Components/SceneComponent.cpp:1238/1255`).
- `bRunOnAnyThread` 틱은 자기 데이터로 계산만 한다. 결과는 게임 스레드 틱에서 setter로 반영한다(선행 조건으로 순서를 건다).

### 도입 순서

1. **1단계**: 모든 틱을 게임 스레드 큐로만 보낸다. 그래프 구조(선행 조건, 그룹 밀림, 순환 감지)만 검증한다. 확인: 결과가 R3 순차 실행과 같음, 순환을 일부러 만들면 경고 후 진행.
2. **2단계**: `bRunOnAnyThread` 틱과 물리만 워커로 옮긴다(사용자 지정). 확인: 결과 동일, 워커에서 setter·dirty 호출 시 assert, 물리와 다른 틱이 겹쳐 도는지 계측.

## 지켜야 할 기존 계약 (CLAUDE.md)
- 일반 렌더러는 `UWorldRenderer` 하나. RT off면 ray 백엔드를 초기화·할당하지 않는다.
- 공유 메시 1/100/1000개 → geometry 업로드 1회, 인스턴스마다 indexed draw 1회(R7에서 instanced로 바뀌면 이 문구와 테스트를 함께 고친다).
- 교육용 CPU 렌더러·Deprecated 경로는 회귀용으로 남긴다.
- 새 헤더·소스는 6개 프로젝트/필터 파일에 모두 등록.
