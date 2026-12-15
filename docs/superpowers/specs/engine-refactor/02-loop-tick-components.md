# 계획 2-A. 루프·틱·입력·CVar·컴포넌트 (R0~R4.5)

Status: **Implemented**. The loop, ticks, input, CVar and component hierarchy are implemented. The plan below is historical; see [00-index.md](00-index.md) and the audit for current scope and outstanding verification.

## 목표 구조 (사용자 합의 방향, 검토·결정 반영)
```
main → GuardedMain → FEngineLoop
  FEngineLoop::Tick: Δt(상한 있음) → glfwPollEvents(입력 스냅샷 FInputState) → 닫힘 확인
    → UI BeginFrame(에디터만 ImGui, 게임은 no-op) → Engine::Tick → UI EndFrame(ImGui::Render) → Swap
Engine::Tick (Game/Editor 공통 순서)
  1. 밀린 변경 처리: FConsoleManager 전역 dirty bool이 켜졌으면 sink 전체 1회
  2. 엔진 서브시스템 Tick (UScriptSubsystem 포함, 지금은 할 일 없음) + 에디터 틱커블(FTickableEditorObject, 에디터 빌드만)
  3. World.Tick(Δt) 정확히 1번 (가변 스텝, for문 없음. Δt는 R0의 0.1초 상한 적용, Time Dilation 곱함, 일시정지면 게임 쪽 정지):
       입력 소비(PlayerController, 지금은 자유 비행 카메라)
       → SetupPhysicsTickFunctions → FTickTaskManager::StartFrame(Δt) (그룹별 큐 수집, TickInterval·일시정지 반영)
       → RunTickGroup(PrePhysics, 기본) → RunTickGroup(StartPhysics: 물리 틱 함수 1개가 솔버 `UPhysicsWorld::Step(Δt)` 1번)
       → (DuringPhysics·EndPhysics는 자리만) → RunTickGroup(PostPhysics)
       → 월드 타이머 → 게임 틱커블(FTickableGameObject) → 월드 서브시스템 → (PostUpdateWork 자리) → FTickTaskManager::EndFrame
  4. (여기부터 프레임당 정확히 1번, Δt 안 씀) SendAllEndOfFrameUpdates: dirty 등록된 컴포넌트만 FScene 프록시로 (RenderState=재생성, Transform=행렬만)
  5. ViewportClient Draw (UI 밖): 에디터는 렌더 타깃(크기는 직전 프레임 Viewport 창), 게임은 백버퍼
     → UWorldRenderer(=FSceneRenderer): ViewFamily → 렌더 그래프(RDG) 구성 → Execute
     렌더는 Δt를 입력으로 쓰지 않고 프레임당 정확히 1번 돈다
  6. 오디오
  UI 단계에서는 에디터가 ImGui::Image로 그 렌더 타깃을 붙이기만 한다.
메시 버퍼는 에셋 단위 공유, 인스턴스 데이터 분리(나중에 SSBO + vkCmdDrawIndexed instanceCount)
```

## 지금 구조 (코드 근거)
- `Engine/Framework/Engine.cpp:274-290` `Engine::Run`: 루프·Δt·`glClear`·`subsystems_.TickAll`·`Tick`·Swap·PollEvents·ESC 종료를 모두 들고 있다. PollEvents가 Swap 뒤에 있어 입력이 한 프레임 늦다.
- `Engine::Tick`(`Engine.cpp:222`): Game만 `world_->Tick` 후 `Render()`.
- `Engine/Editor/EditorEngine.cpp:684-696`: 에디터는 `Render()` 안, ImGui 프레임 안에서 PIE 월드를 Tick한다(Δt는 `ImGui::GetIO().DeltaTime`). Game과 틱 순서가 다르다.
- `Engine/World/UWorld.cpp:72-81`: 물리 → 모든 액터 Tick. 틱 그룹·타이머·월드 서브시스템이 없다.
- `Engine/Player/UPlayerController.cpp:55` `Tick(GLFWwindow*, float)`: 어디서도 호출되지 않는다. 입력을 GLFW에서 직접 읽는다.
- `Engine/Render/UWorldRenderer.cpp:338`: 매 프레임 `ExtractRenderScene(world, camera)`로 `FRenderScene`을 통째로 다시 만든다(불변 스냅샷). 지속되는 FScene·프록시·dirty 전달이 없다.
- ImGui 초기화·프레임은 `EditorEngine`이 소유(`EditorEngine.cpp:546-551, 686-695`).

## 단계 R0~R4.5
| 단계 | 내용 | 확인 |
|---|---|---|
| R0 | `FEngineLoop` 추출: 창·Δt·PollEvents·Swap을 `Engine::Run`에서 분리, `GuardedMain`(예외·종료 정리). PollEvents를 프레임 앞으로 | 에디터·게임 실행 스크린샷 동일, ESC 종료 |
| R1 | **가변 스텝: 프레임마다 `UWorld::Tick(Δt)` 1번, Δt 상한 0.1초**(결정). 틱 순서 통일: `Engine::Tick` 하나의 순서. 에디터 PIE Tick을 `Render()` 밖으로. `FUIApplication`이 ImGui NewFrame/Render 소유 | PIE에서 큐브 회전·물리 동일 |
| R2 | 입력 스냅샷 `FInputState`(PollEvents 직후 1회)를 World.Tick 첫 단계에서 소비. **자유 비행(스펙테이터) 카메라**부터(결정). PIE에서 에디터 카메라 덮어쓰기 끔 | PIE·게임 모드에서 WASD·마우스로 카메라 비행 |
| R3 | **`FTickTaskManager` + `FTickFunction`**(결정, 액터·컴포넌트·물리 틱 함수 등록/해제, StartFrame/RunTickGroup/EndFrame), 월드 틱 그룹(**기본 PrePhysics**, 결정)·액터별 틱 그룹 등록, 물리 틱 함수(StartPhysics 그룹), **틱커블**(액터 아닌 객체 Tick 등록, 결정), **틱 옵션**(TickInterval·일시정지·Time Dilation, 결정), 월드 타이머, 월드 서브시스템 | 물리 없는 액터는 같은 결과, PostPhysics 액터는 같은 프레임에 물리 결과를 봄 |
| R4 | `FConsoleManager` + 콘솔 변수 전역 dirty → 프레임 앞 sink 1회 | 설정 변경이 다음 프레임에 반영, ini 저장 유지 |
| R4.5 | 월드 행렬 즉시 계산(결정), 컴포넌트 계층 정리: `USceneComponent → UPrimitiveComponent → (UMeshComponent, UShapeComponent)`(결정), `UActorComponent`에 렌더 dirty 등록 기능, 루트 포인터화(결정). 예전 월드 호환 없음, 저장소 안 월드 파일·테스트는 새로 만듦 | 에디터 기즈모·충돌·PIE·저장/열기 동작, 콜라이더를 액터 안에서 따로 배치 |

## 단계별 세부 (검토·결정 반영)
- **UI 프레임 분리(차단)**: `ImGui::Image`·ImGuizmo는 `NewFrame`과 `Render` 사이에 있어야 한다. `FUIApplication`은 `BeginFrame`(Engine::Tick 앞)과 `EndFrame`(`ImGui::Render` + DrawData, Engine::Tick 뒤)으로 나눈다. `FEngineLoop`는 ImGui를 직접 갖지 않고 UI 인터페이스만 갖는다(게임은 no-op, 에디터만 ImGui 구현 주입; `GAME_BUILD`가 Editor/ImGui에 의존하지 않는 계약 유지, `Engine/Framework/GameEngine.h:13`, `Template/Template.vcxproj:74`). R1 범위에 `Test/main.cpp:6032-6112`(`FBoundedEditorRenderApp`/`FBoundedGameRenderApp`, `Run` 없이 `Render` 직접 호출)의 갱신을 넣는다.
- **R0 세부(권고)**: `Test/main.cpp`와 `Template/main.cpp` 둘 다 `GuardedMain`으로. PollEvents 직후 `glfwWindowShouldClose`를 다시 봐서 닫는 프레임에 렌더·스왑하지 않는다. Δt 상한(예: 0.1초)을 둔다(창 드래그·브레이크포인트 뒤 물리 폭주 방지). 지금 Game 모드는 ESC와 **Q**로 닫힌다(`Engine.cpp:287-290`).
- **R2 입력·카메라 (결정: 자유 비행 카메라부터, 2026-12-02)**: `UPlayerController`의 이동·카메라 추적은 빙의된 폰이 없으면 아무것도 안 한다(`Engine/Player/UPlayerController.cpp:147-164`). `UPlayerCharacter`는 `.world`로 로드할 수 없고 중력이 켜져 있다. PIE 중에도 에디터가 매 프레임 월드 카메라를 에디터 카메라로 덮어쓴다(`EditorEngine.cpp:1879-1883`). R2는 폰 없는 스펙테이터(자유 비행) 카메라로 입력 경로(`FInputState` → World.Tick 첫 단계 소비)만 세우고, PIE에서는 에디터 카메라 덮어쓰기를 끄며, Q 종료 키는 유지한다. 폰 빙의·3인칭 추적은 R3 뒤(추적은 PostPhysics 그룹).
- **스크립트 서브시스템 위치(설명 기록)**: `UScriptSubsystem`(`Engine/Script/UScriptSubsystem.h`)은 Lua VM·바이트코드 캐시를 가진 엔진 서브시스템이고 `Tick`을 오버라이드하지 않는다. Lua `Tick`은 `UScriptComponent::Tick`(`Engine/Script/UScriptComponent.cpp:44`)이 `AActor::DispatchTick`(`Engine/World/AActor.cpp:141-151`) 안에서, 즉 World.Tick 안에서 부른다. 새 구조에서도 같다: 서브시스템은 Engine Tick 2단계(엔진 서브시스템)에 남고(할 일이 생기면 GC 스텝 등), 스크립트 실행은 소유 액터의 틱 그룹(기본 PrePhysics)에서 돈다. 월드가 Tick하지 않으면(에디터 월드, 일시정지) 스크립트도 돌지 않고, PIE 월드만 돌린다.
- **R3 틱 그룹 (결정: 기본 PrePhysics, 2026-12-02)**: 지금은 물리 다음에 액터 Tick(= PostPhysics, `Engine/World/UWorld.cpp:72-81`). 언리얼처럼 기본을 PrePhysics로 바꾼다. 액터는 언리얼 `PrimaryActorTick.TickGroup`처럼 자기 틱 그룹을 지정해 등록할 수 있다(`AActor`에 `FActorTickFunction { ETickGroup TickGroup = PrePhysics; bool bCanEverTick; }` 같은 설정, 그룹: PrePhysics / PostPhysics, 필요 시 PostUpdateWork). `UWorld::Tick`은 그룹별로 PrePhysics → 물리 → PostPhysics 순서로 돈다(실행 장치는 아래 "R3 틱 매니저"). 틱 그룹은 직렬화해 월드에 저장한다(없으면 기본값). 물리를 쓰지 않는 기존 액터(큐브 회전 등)는 결과가 같고, 물리 액터만 한 프레임 차이가 난다. 확인 기준: 물리 없는 액터는 같은 결과, PostPhysics로 등록한 액터는 물리 결과를 같은 프레임에 본다. 월드 타이머는 `DispatchScope` 밖에서 돌리거나 스폰·파괴를 지연 큐로 미룬다(`UWorld.cpp:20-23` `RequireMutationAllowed`).
- **R3 틱 매니저 (결정, 2026-12-03, 사용자 "FTickTaskManager 안둘거임?")**: `UWorld::Tick`이 액터를 직접 그룹별로 모아 도는 대신, 언리얼처럼 틱 함수와 틱 매니저를 둔다.
  - **관계는 언리얼 5.9 소스 그대로 따른다.** 이름, 상속/멤버 구분, 등록 경로를 바꾸지 않는다(사용자 지시, 2026-12-03). 근거 경로는 `Engine/Source/Runtime/Engine/` 기준.
  - **틱 함수 계열 (`FTickTaskManager`가 관리)**:

    | 타입 | 관계 | 누가 들고 있나 | 실행되면 | 근거 |
    |---|---|---|---|---|
    | `struct FTickFunction` | 기반. `virtual ExecuteTick`, `TickGroup`, `TickInterval`, `bTickEvenWhenPaused`, 선행 조건, `RegisterTickFunction(ULevel*)`/`UnRegisterTickFunction()` | (추상) | | `Classes/Engine/EngineBaseTypes.h:183`, 341/349 |
    | `struct FActorTickFunction : public FTickFunction` | 상속. 멤버 `AActor* Target` | `AActor`가 **멤버** `PrimaryActorTick` | `Target->TickActor` → `Tick` | `EngineBaseTypes.h:566`, `Classes/GameFramework/Actor.h:318` |
    | `struct FActorComponentTickFunction : public FTickFunction` | 상속. 멤버 `UActorComponent* Target` | `UActorComponent`가 **멤버** `PrimaryComponentTick` | `ExecuteTick` → `Target->TickComponent(Δt×Time Dilation, TickType, this)` | `EngineBaseTypes.h:612`, `Classes/Components/ActorComponent.h:177`, `TickComponent` 979, `Private/Components/ActorComponent.cpp:1701` |
    | `struct FStartPhysicsTickFunction : public FTickFunction` | 상속. 멤버 `UWorld* Target` | `UWorld`가 **멤버** `StartPhysicsTickFunction` | 솔버 1스텝 시작 | `Classes/Engine/World.h:354`, 1884 |

  - **상속이 아니라 멤버인 이유**: 틱 매니저는 `FTickFunction*`만 알면 되고, 한 객체가 그룹별로 틱 함수를 여러 개 가질 수 있다. 그래서 `AActor`·`UActorComponent`는 `FTickFunction`을 상속하지 않는다.
  - **등록 경로**:
    - 컴포넌트: `UActorComponent::RegisterComponentTickFunctions(bool)`(`ActorComponent.cpp:1803`) → `SetupActorComponentTickFunction(&PrimaryComponentTick)`(1742) → `Target = this`, `RegisterTickFunction(Level)`.
    - 액터: `AActor::RegisterAllActorTickFunctions(bRegister, bIncludeComponents)`(`Private/Actor.cpp`, 호출 1362/1402/1444 부근) → `PrimaryActorTick` 등록, `bIncludeComponents`면 각 컴포넌트의 `RegisterComponentTickFunctions`.
    - 우리 엔진: 레벨이 없으므로 `RegisterTickFunction(UWorld*)`로 월드의 `FTickTaskManager`에 넣는다(언리얼과 다른 유일한 점, 레벨 개념이 생기면 맞춘다). 해제는 EndPlay·파괴 때 `UnRegisterTickFunction()`. RunTickGroup 도중 등록·해제는 다음 StartFrame에 반영(`Engine/World/UWorld.cpp:20-23` `RequireMutationAllowed`와 맞춤).
  - `FTickTaskManager`는 월드당 하나, `UWorld`가 소유한다.
  - `UWorld::Tick` 순서는 언리얼 `LevelTick.cpp`에 맞춘다: `SetupPhysicsTickFunctions`(1742) → `StartFrame(Δt)`(1744, 등록된 틱 함수를 그룹별 큐로 모으며 TickInterval 누적·일시정지 걸러내기를 여기서 한다) → `RunTickGroup(PrePhysics)`(1752) → `RunTickGroup(StartPhysics)`(1761) → DuringPhysics·EndPhysics(자리만) → `RunTickGroup(PostPhysics)`(1780) → 월드 타이머(1818) → 틱커블(1823) → `PostUpdateWork`(1879, 자리만) → `EndFrame`(1888). `RunTickGroup`은 `UWorld::RunTickGroup`(784) → `FTickTaskManagerInterface::RunTickGroup`.
  - 지금은 **단일 스레드로 큐를 순서대로 실행**한다. R7.5에서 `RunTickGroup` 안을 작업(task) + 선행 조건(prerequisite)으로 바꾸는 자리다. 틱 함수 사이 선행 조건(`AddPrerequisite`)은 그때 넣는다.
  - 프록시 갱신은 월드 Tick 뒤 `SendAllEndOfFrameUpdates` 1번을 유지한다. 언리얼처럼 시작·마무리 2단계로 나누는 것은 R7.5에서 검토한다.
  - 확인: 기존 액터 결과 동일, 틱 그룹·TickInterval·일시정지가 StartFrame 큐 수집에서 반영, 틱 중 스폰한 액터는 다음 프레임부터 Tick.
- **R1 가변 스텝 (결정, 2026-12-03)**: 고정 스텝 for문은 구현하지 않는다. 프레임마다 `UWorld::Tick(Δt)`를 **정확히 1번** 부르고, 그 뒤 `SendAllEndOfFrameUpdates`·Draw도 1번이다(지금 `Engine/Framework/Engine.cpp:274-291`과 같은 모양). Δt에는 R0에서 0.1초 상한을 건다(지금은 상한 없음, `Engine.cpp:278`). 월드 Tick 안의 틱 그룹·물리·타이머는 그 Δt 하나로 돈다.
  - 확인: 가변 스텝 동작은 지금과 같고, 디버거로 멈췄다 재개해도 한 프레임 Δt가 0.1초를 넘지 않는다.
- **검토 후 보류: 고정 틱 (2026-12-03)**: 같은 날 두 안을 검토했고 사용자가 "굳이 구현해야 하나" 싶어 보류했다. 고정 모드 CVar·최대 반복 수·렌더 보간도 넣지 않는다.
  - 참고만, 미구현: 언리얼 PIE 고정 틱. `Engine::Tick`의 for문 하나가 accumulator로 `UWorld::Tick(TickDelta)`을 0~N번 부르는 방식이다(`Engine/Source/Editor/UnrealEd/Private/EditorEngine.cpp:2205~`, 설정 `PlayLevel.cpp:1860~1871`).
  - 철회한 안: 물리 솔버 안의 서브스텝·accumulator(언리얼 `PhysicsSolverBase.cpp:585`). 사용자가 말한 고정 스텝은 솔버 안이 아니라 월드 Tick 전체에 거는 것이었다.
  - 혼동 주의: `FApp::UseFixedTimeStep`(`UnrealEngine.cpp:3004` 부근)은 Δt 값 자체를 고정값으로 속이는 벤치마크용 기능으로 위 둘과 다르다.
- **R3 물리 틱 함수 (사용자 정리, 2026-12-03)**: `UWorld::Tick` 안에서 PrePhysics 그룹 → **StartPhysics 그룹의 물리 틱 함수 1개** → PostPhysics 그룹 → 타이머·서브시스템. 물리 틱 함수(언리얼 `FStartPhysicsTickFunction::ExecuteTick`, `PhysLevel.cpp:241`)는 솔버(기존 `UPhysicsWorld`, 지금 `Engine/World/UWorld.cpp:78`의 `physics_.Tick`)를 받은 Δt로 1스텝 돌린다. 물리를 틱 함수로 두면 R7.5에서 태스크로 나눌 때 그대로 태스크 하나가 된다. 
- **R3 틱커블 (결정, 2026-12-03)**: 액터가 아니지만 매 프레임 돌아야 하는 객체(서브시스템, 매니저, 에디터 도구). **`FTickTaskManager` 밖**의 별도 계열이고, 관계는 언리얼 그대로 둔다(근거 `Engine/Source/Runtime/Engine/Public/Tickable.h`).
  - `class FTickableObjectBase`(`Tickable.h:37`): 기반. `virtual void Tick(float)`, `IsTickable()`/`GetTickableTickType()`.
  - `class FTickableGameObject : public FTickableObjectBase`(`Tickable.h:140`): 게임용. `IsTickableWhenPaused()`, `IsTickableInEditor()`, `GetTickableGameObjectWorld()`. **생성될 때 전역 목록에 자동 등록, 소멸 때 해제**. 틱 그룹·선행 조건·TickInterval은 없다.
  - 서브시스템·매니저는 이것을 **상속**한다. 예: `class UTickableWorldSubsystem : public UWorldSubsystem, public FTickableGameObject`(`Public/Subsystems/WorldSubsystem.h:80`). 틱 함수 계열(멤버)과 달리 이쪽은 상속이다.
  - 실행: `UWorld::Tick` 안, 월드 타이머 다음에 `FTickableGameObject::TickObjects(this, TickType, bIsPaused, Δt)`(`Private/LevelTick.cpp:1823`)가 게임 스레드에서 목록을 돈다. 순회 중 등록·해제는 지연 처리.
  - 에디터 전용은 `class FTickableEditorObject : public FTickableObjectBase`(`Engine/Source/Editor/UnrealEd/Public/TickableEditorObject.h:20`)로 따로 둔다. 우리 엔진에서는 `Engine/Editor` 쪽에 두고 Game 빌드에는 넣지 않는다.
  - 우리 엔진 적용: `USubsystem::Tick`(`Engine/Framework/USubsystem.h:15`)·`USubsystemManager::TickAll`은 엔진 서브시스템용으로 유지한다. 월드 서브시스템 중 Tick이 필요한 것은 `UTickableWorldSubsystem`처럼 `FTickableGameObject`를 함께 상속한다.
  - 확인: 틱커블 하나를 만들고 지우면 그 사이 월드 Tick에서만 `Tick`이 불린다. 일시정지에서는 `IsTickableWhenPaused`인 것만 돈다.
- **R3 틱 옵션 (결정, 2026-12-03)**: 언리얼의 틱 함수 설정과 같은 세 가지.
  - **TickInterval**: `FTickFunction`의 필드(액터·컴포넌트 틱 함수마다) 초 단위 간격. 틱커블에는 없다. 0이면 매 프레임. 남은 시간을 누적해 간격이 지나면 누적된 Δt로 한 번 Tick한다.
  - **일시정지**: `UWorld::SetPaused(bool)`. 일시정지면 액터 Tick·물리·월드 타이머가 멈춘다. `bTickEvenWhenPaused`인 틱 함수와 `IsTickableWhenPaused` 틱커블만 돈다. 입력 소비(카메라)는 계속 돈다(제 판단: 일시정지 중 자유 비행 카메라는 움직여야 함).
  - **Time Dilation**: 월드 전역 배율(`UWorld::TimeDilation`, 슬로모션)과 액터별 배율(`CustomTimeDilation`). 액터 Δt = 실제 Δt × 전역 × 액터별. 물리 틱 함수도 World.Tick 안이라 전역 배율이 곱해진 Δt로 1스텝 돈다.
  - 세 설정은 직렬화해 월드에 저장한다(없으면 기본값). 예전 월드 호환은 챙기지 않는다.
  - 확인: TickInterval 0.5인 액터가 1초에 두 번 Tick, 일시정지 중 물리 정지·카메라 이동, Time Dilation 0.5에서 낙하 시간이 두 배.
- **R4 범위(설계 반대 반영)**: `FConsoleManager`는 `FRenderQuality`(`EditorSettings.ini`/`GameSettings.ini`)와 일반 콘솔 변수만 다룬다. `FDeveloperSettings`(`Config/DeveloperSettings.ini`)는 제외한다(`Test/DeveloperSettingsTest.cpp:159-170`의 격리 검사 유지).
- **Push식 dirty 등록 + 프레임 끝 일괄 처리 (사용자 방향, 2026-12-02 공부 중 / R4·R5에 합침)**: 중앙에서 전부 훑어 변경을 찾지 않는다. 바뀐 쪽이 스스로 dirty 표시를 하고 목록에 자기를 넣는다(언리얼 `MarkRenderStateDirty` → `UWorld::MarkActorComponentForNeededEndOfFrameUpdate` → `SendAllEndOfFrameUpdates`).
  - **컴포넌트**: `UActorComponent`에 `MarkRenderStateDirty()`, `MarkRenderTransformDirty()`를 둔다. 처음 표시할 때만(`bRegisteredForEndOfFrameUpdate` 가드) 소유 월드의 `componentsNeedingEndOfFrameUpdate_` 배열에 자기를 넣는다. `USceneComponent`의 위치·회전·스케일 setter와 `AttachTo`/`Detach`는 월드 행렬을 **그 자리에서 다시 계산**하고 자식에게 전파하며, 전파받은 각 컴포넌트가 `MarkRenderTransformDirty()`를 부른다(아래 "R4.5 월드 행렬 즉시 계산"). 메시·머티리얼 교체는 setter를 거쳐 `MarkRenderStateDirty()`를 부르고, 공유 `UMaterial` 실시간 편집처럼 setter를 못 거는 곳은 리비전 비교로 잡는다. 컴포넌트가 파괴되면 목록에서 뺀다.
  - **처리 시점**: Engine Tick 4단계 `SendAllEndOfFrameUpdates`(World.Tick이 끝난 뒤, 렌더 전)에서 목록만 돈다. render state dirty → FScene 프록시를 새로 만든다(비쌈). transform dirty만 → 프록시의 행렬만 바꾼다(쌈, R7 뒤로는 인스턴스 버퍼 슬롯 하나만 갱신). 처리 뒤 플래그와 목록을 비운다. Tick 중 여러 번 바뀌어도 프레임당 한 번만 처리된다. FScene은 매 프레임 새로 뽑지 않고 지속되며, 갱신은 "프록시 포인터 + 새 행렬"을 렌더 명령으로 보내 렌더 쪽이 `PackedIndex`로 칸을 찾는다([03](03-scene-renderer-threads.md) "R5 FScene 프록시 저장"). 프록시 생성·삭제·재생성 경로는 [03](03-scene-renderer-threads.md) "프리미티브 추가·갱신 경로"(언리얼 `FScene::AddPrimitive` 방식): 컴포넌트는 `AddPrimitive`·`CreateSceneProxy`까지만 하고, 배열 삽입·명령 굽기는 렌더 스레드의 대기 목록 처리에서 한다.
  - **CVar(R4)**: 언리얼처럼 단순하게 한다. `FConsoleVariable::Set`이 값을 바꾸고 전역 dirty bool 하나를 켠다(UE `OnCVarChanged`, `ConsoleManager.cpp:3577`). Engine Tick 1단계에서 그 bool이 켜져 있으면 등록된 sink 전체를 한 번 부르고 끈다. 렌더 설정이 프레임 중간에 바뀌어도 반영은 다음 프레임 시작 한 번이다.
  - **세 갈래 분리에 대한 권고**: 세 종류를 비트마스크 하나(`ERenderDirty::RenderState | Transform | DynamicData`)로 둔다. 구현은 RenderState(드묾, 프록시 재생성)와 Transform(흔함, 인스턴스 행렬만 갱신) 두 가지만 하고, DynamicData는 비트 자리만 남긴다. 이유: 우리 엔진의 변경은 대부분 움직이는 액터(물리·스크립트·기즈모)라 Transform을 따로 빼는 효과가 크고, DynamicData를 쓸 스켈레탈 메시·파티클이 아직 없다. 스키닝(계획 3, C23~C24)을 시작할 때 `MarkRenderDynamicDataDirty()`와 본 행렬 SSBO 갱신을 붙인다.
  - **언리얼 5.9 참고 위치**: `MarkRenderTransformDirty`(`ActorComponent.cpp:2716`) → `MarkForNeededEndOfFrameUpdate`(2746) → `UWorld::MarkActorComponentForNeededEndOfFrameUpdate`(`LevelTick.cpp:971`, 배열 안 자기 인덱스를 기억). `SendAllEndOfFrameUpdatesInternal`(`LevelTick.cpp:1121`)이 배열을 통째로 꺼내 `DoDeferredRenderUpdates_Concurrent`(`ActorComponent.cpp:2648`)를 ParallelFor로 돌리며 플래그별로 갈린다. `FScene::UpdatePrimitiveTransforms`(`RendererScene.cpp:1739`)는 모인 행렬을 렌더 명령 하나로 보내고 이전 행렬(모션 블러·TAA용)도 같이 넘긴다.
  - **우리 쪽에 가져올 세부**: (1) 컴포넌트가 **dirty 목록 안** 자기 인덱스를 기억해 파괴 시 O(1) swap-remove. 이 인덱스는 FScene 프록시 칸 번호(`PackedIndex`, 렌더 쪽만 앎)와 별개다. (2) 처리 때 배열을 지역 변수로 옮긴(move) 뒤 돈다(처리 중 새 등록은 다음 프레임 목록으로). (3) 병렬 처리는 하지 않는다(액터 수가 작고 GL 컨텍스트가 단일 스레드). (4) Transform 갱신은 행렬 묶음을 한 번에 FScene에 넘기고, 프록시가 이전 행렬도 보관한다. 지금 `reconstruction_`의 시간 누적이 움직이는 물체에서 이전 행렬(모션 벡터)을 쓰게 되면 바로 쓰인다.
  - **역할 나누기 (결정: 언리얼과 같은 구조, 2026-12-02)**: `UActorComponent`가 `MarkRenderStateDirty`, `MarkRenderTransformDirty`, `MarkRenderDynamicDataDirty`, 월드 프레임 끝 목록 등록(인덱스 기억), `DoDeferredRenderUpdates` 같은 처리 함수(렌더 상태 생성·파괴 훅 포함)를 가진다. `USceneComponent`는 트랜스폼, 부모·자식 계층, 캐시 행렬 dirty 전파만 가지며, 전파할 때 `MarkRenderTransformDirty`를 부른다. 트랜스폼은 `UActorComponent`로 올리지 않는다(`UScriptComponent` 같은 공간 없는 컴포넌트가 트랜스폼을 갖지 않게).
  - **결정 1 (승인, 2026-12-02): Primitive 계층을 언리얼처럼.** `USceneComponent → UPrimitiveComponent → (UMeshComponent, UShapeComponent → UBoxComponent/USphereComponent)`. 지금은 `UPrimitiveComponent : UActorComponent`(`Engine/Physics/UPrimitiveComponent.h:21`, 물리 전용·트랜스폼 없음), `UMeshComponent : USceneComponent`(`Engine/Mesh/UMeshComponent.h:17`)라 충돌체 위치가 액터 루트를 빌려 쓰고 액터 안에서 따로 옮겨 붙일 수 없다. Primitive가 렌더 프록시 생성과 바운드의 공통 부모가 된다. 시뮬레이션 규칙은 처음엔 "루트 Primitive만 시뮬레이션하고 액터가 따라간다". 직렬화 타입 이름(Box/Sphere 콜라이더 등)은 그대로 유지한다.
  - **결정 2 (사용자 확인, 2026-12-02): 루트를 포인터로.** `AActor`의 `USceneComponent rootComponent;`(`Engine/World/AActor.h:47`)를 `USceneComponent*`로 바꾸고, 소유는 기존 `components_`의 `unique_ptr`가 한다. 그러면 메시·캡슐이 루트가 될 수 있다(언리얼 `TObjectPtr<USceneComponent> RootComponent`). **예전 월드 호환은 하지 않는다**(사용자: "예전 월드 호환성은 신경쓰지 말자"): DefaultSceneRoot 이전·저장 형식 버전 올림은 빼고, 예전 `.world`는 열리지 않아도 된다. 대신 저장소 안의 월드 파일(`Test/Fixtures/RenderParityScene.world` 등, `Scripts/GenerateProject.ps1`이 만드는 기본 월드)과 그것을 읽는 테스트는 새 형식으로 다시 만든다. 영향: 에디터 기즈모, `mesh`/`physics` 별칭 포인터, `AActor`의 Get/SetActorLocation 위임(`AActor.h:52-57`), 직렬화, Undo/PIE `CloneActor`의 루트 복사.
  - 결정 1·2는 R5(지속 FScene·프록시) 전에 구현한다(새 단계 R4.5). 프록시를 만드는 클래스와 dirty 단위가 이 계층에 달려 있다.
- **R4.5 월드 행렬 즉시 계산 (결정, 2026-12-03, 사용자 "ㅇㅇ 그렇게 넘겨.")**: 지금의 lazy 캐시를 언리얼처럼 즉시 계산으로 바꾼다.
  - 지금: setter·`AttachTo`가 `MarkDirty()`(`Engine/World/USceneComponent.cpp:83`)로 자기와 자식의 `worldDirty_`만 켜고, `const GetWorldMatrix()`가 읽을 때 `mutable` 캐시를 갱신한다(65-76, `s_recomputeCount`).
  - 바꾼 뒤: 위치·회전·스케일 setter와 `AttachTo`/`Detach`가 `UpdateComponentToWorld()`로 자기 `ComponentToWorld`를 바로 다시 계산하고, `PropagateTransformUpdate` → `UpdateChildTransforms`로 자식에게 바로 전파해 자식도 각자 재계산한다. 전파 중 각 컴포넌트가 `MarkRenderTransformDirty()`를 부른다. 언리얼 근거: `Engine/Source/Runtime/Engine/Private/Components/SceneComponent.cpp` `PropagateTransformUpdate` 968, `MarkRenderTransformDirty` 호출 1009, `UpdateChildTransforms` 2909.
  - 없애는 것: `worldDirty_`, `GetWorldMatrix` 안의 `mutable` 갱신, `MarkDirty()`. `GetWorldMatrix()`는 저장된 값만 읽는 순수 getter가 된다.
  - 이유: (1) R7.5 뒤 여러 스레드가 읽으면 `const` getter 안의 쓰기가 데이터 경쟁이 된다. (2) `SendAllEndOfFrameUpdates`가 어차피 움직인 컴포넌트의 월드 행렬을 전부 읽으므로 lazy로 아끼는 게 거의 없다. (3) 물리 스윕·바운드 갱신이 setter 직후의 월드 값을 쓴다.
  - 비용: 한 프레임에 여러 번 옮기면 그만큼 다시 계산한다. 감수한다. 언리얼 `FScopedMovementUpdate`(같은 파일 971 `IsDeferringMovementUpdates`) 같은 묶음 장치는 지금 넣지 않고 필요할 때 넣는다.
  - 에디터 기즈모: `Engine/Editor/EditorEngine.cpp:1963-1968`은 `inverse(parent) * model`을 상대 TRS로 분해한 뒤 `SetActorLocation/Rotation/Scale`을 차례로 부른다. setter를 거치므로 즉시 계산·dirty 등록은 그대로 탄다. 다만 세 번 재계산되므로 상대 TRS를 한 번에 넣는 `SetRelativeTransform(t, r, s)`(언리얼 `SetRelativeTransform`)를 두고 기즈모는 그것을 부른다(제 판단). 직렬화·Undo·PIE 복제처럼 필드를 직접 채우는 경로도 마지막에 `UpdateComponentToWorld()`를 부르게 한다.
  - 같이 고칠 것: `Test/scenegraph_test.cpp:77-85` T6(값이 안 바뀌면 재계산 0)은 lazy 캐시 전제라 "setter 1회 = 자기+자식 재계산 1회씩, getter는 재계산 0"으로 바꾼다. 루트 `CLAUDE.md` 46행 "dirty cached parent * relative matrices; setters propagate dirtiness" 문장도 새 방식으로 고친다.
  - 확인: 부모를 옮긴 직후(같은 Tick 안) 자식 `GetWorldMatrix()`가 새 값, 기즈모로 자식 액터를 옮겨도 상대 TRS 유지, `GetWorldMatrix()` 호출이 상태를 바꾸지 않음.
  - **R5 순서와의 관계**: 이 목록은 지속 FScene(R5)이 있어야 의미가 있다. R5 전에는 매 프레임 `ExtractRenderScene` 전체 추출을 유지하고, R5에서 목록 처리로 바꾼다. 확인 기준: 정지 장면에서 프록시 재생성 0·행렬 갱신 0, 액터 하나 이동 시 행렬 갱신 1·재생성 0, 머티리얼 교체 시 재생성 1.
