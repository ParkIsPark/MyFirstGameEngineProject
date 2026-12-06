# 엔진 리팩토링 2묶음 (R3 틱 매니저·틱커블·틱 옵션·타이머·월드 서브시스템 + R4 콘솔 변수) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.
>
> 실행 규칙(사용자 전역 지침):
> - 구현은 Codex terra 작업자가, 지휘는 Opus 스레드가 맡는다.
> - 병렬 작업자는 같은 작업 트리를 쓴다. 그래서 커밋하지 않고, 빌드·실행도 하지 않는다(지휘자가 허락한 Task만 예외).
> - 새 파일의 6개 프로젝트/필터 등록은 작업자가 직접 한다. 같은 파일을 여럿이 고칠 때는 편집 직전에 다시 읽고, 패치로만 고친다.
> - 보고서는 UTF-8로 쓴다.

**Goal:**
- 월드 틱을 언리얼 5.9 구조로 바꾼다: 틱 함수와 틱 매니저, 틱 그룹, 물리 틱 함수, 틱커블, 틱 옵션, 월드 타이머, 월드 서브시스템.
- 렌더 품질 설정을 콘솔 변수(CVar)로 옮기고, 다음 프레임 앞에서 한 번 반영한다.

**Architecture:** 스펙 02가 설계를 확정했다(R3, R4 행과 "R3 틱 매니저", "R3 물리 틱 함수", "R3 틱커블", "R3 틱 옵션", "R4 범위", "CVar(R4)" 절). 관계·이름·등록 경로는 UE 5.9 소스 그대로 따른다. 다른 점은 하나뿐이다: 레벨이 없으므로 `RegisterTickFunction(UWorld*)`를 쓴다. 지금은 단일 스레드로 큐를 순서대로 실행한다. 작업(task)과 선행 조건은 R7.5에서 넣는다.

**Tech Stack:** C++17, VS2022 Win32, OpenGL, GLFW, GLM, Dear ImGui.

**Spec:** `docs/superpowers/specs/engine-refactor/02-loop-tick-components.md`, `00-index.md`(결정 기록 2026-12-02~03 R3·R4 행).

## Global Constraints

- **언리얼과 같은 관계:**
  - 틱 함수는 멤버로 들고 있다. `AActor::PrimaryActorTick`, `UActorComponent::PrimaryComponentTick`, `UWorld::StartPhysicsTickFunction`.
  - 틱커블은 상속한다. `FTickableGameObject`, `UTickableWorldSubsystem : UWorldSubsystem, FTickableGameObject`.
  - 이름을 바꾸지 않는다.
- **기본 틱 그룹은 `TG_PrePhysics`.** 그룹 목록은 `TG_PrePhysics, TG_StartPhysics, TG_DuringPhysics, TG_EndPhysics, TG_PostPhysics, TG_PostUpdateWork` 순서다. DuringPhysics·EndPhysics·PostUpdateWork는 자리만 둔다.
- **`UWorld::Tick` 순서**(LevelTick.cpp 순서):
  1. 입력 소비(스펙테이터. 일시정지 중에도 돈다)
  2. `SetupPhysicsTickFunctions`
  3. `StartFrame(Δt)`
  4. `RunTickGroup(TG_PrePhysics)`
  5. `RunTickGroup(TG_StartPhysics)`
  6. DuringPhysics·EndPhysics(자리만)
  7. `RunTickGroup(TG_PostPhysics)`
  8. 월드 타이머
  9. `FTickableGameObject::TickObjects`
  10. 월드 서브시스템
  11. PostUpdateWork(자리만)
  12. `EndFrame`
- **Δt 계산:** 월드 Δt = 루프 Δt(0.1초 상한) × `TimeDilation`. 액터·컴포넌트 Δt = 월드 Δt × 액터의 `CustomTimeDilation`. 물리 틱 함수는 월드 Δt로 `UPhysicsWorld::Tick`을 한 번 부른다.
- **일시정지:** `UWorld::SetPaused(true)`면 액터·컴포넌트 Tick, 물리, 월드 타이머가 멈춘다. 그래도 도는 것은 `bTickEvenWhenPaused` 틱 함수와 `IsTickableWhenPaused()` 틱커블이다.
- **TickInterval:** 0이면 매 프레임 돈다. 0보다 크면 누적 시간이 간격을 넘을 때 누적된 Δt로 한 번 돈다. 틱커블에는 TickInterval이 없다.
- **등록·해제 시점:** `RunTickGroup` 도중의 등록·해제는 다음 `StartFrame`에 반영한다. 틱 중 스폰한 액터는 다음 프레임부터 Tick한다. 파괴된 액터의 틱 함수는 그 프레임에 더 실행되지 않는다(dangling 금지).
- **실패 격리는 지금 동작을 유지한다**(`AActor::DispatchTick`, `CLAUDE.md` "Failures remain component-local"):
  - Tick 실패는 그 액터 또는 그 컴포넌트의 이후 Tick만 막는다.
  - 다른 액터와 컴포넌트는 계속 돈다.
  - Lua `UScriptComponent`의 Begin/Tick/End 규칙은 그대로다.
- **직렬화:**
  - 액터: `TickGroup`, `TickInterval`, `CustomTimeDilation`.
  - 월드: `TimeDilation`.
  - 키가 없으면 기본값을 쓴다. 예전 월드 호환 분기는 만들지 않는다.
  - 저장소 안 월드 파일은 기본값으로 읽혀야 한다. 일부러 다시 쓰지 않는다.
- **R4 범위:**
  - `FConsoleManager`는 `FRenderQuality`의 Editor/Game 두 프로필과 일반 CVar만 다룬다.
  - `FDeveloperSettings`는 제외한다(`Test/DeveloperSettingsTest.cpp:159-170` 격리 유지).
  - 지금의 ini 형식(`EditorSettings.ini`의 `[Editor]`/`[Game]`, `GameSettings.ini`의 `[Render]`)으로 저장되는 것을 유지한다.
- `GAME_BUILD`는 Editor/ImGui에 의존하지 않는다. `FTickableEditorObject`는 `Engine/Editor`에 두고 Game 빌드에 넣지 않는다.
- 테스트는 아래 Task가 이름을 든 것만 만든다. 기존 게이트를 먼저 쓴다.
- 커밋 메시지 끝: `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`(지휘자가 커밋).

## Review Focus

- 틱 중에 액터를 스폰하거나 파괴할 때: 스폰된 액터는 다음 프레임부터 Tick하고, 파괴된 액터의 틱 함수는 같은 프레임 뒤 그룹에서 실행되지 않는다. → Task 1 테스트, Task 3 확인
- PostPhysics 액터가 같은 프레임의 물리 결과를 본다. 물리가 없는 액터는 지금과 같은 결과다. → Task 3 확인
- 일시정지 중 자유 비행 카메라는 움직이고, 물리·액터·타이머는 멈춘다. → Task 3 확인
- 타이머 콜백 안에서 스폰·파괴할 때 `RequireMutationAllowed` 예외로 죽지 않는다. → Task 2 테스트
- 에디터에서 품질 값을 여러 번 바꾼 프레임에도 sink는 다음 프레임 앞에서 한 번만 돈다. ini 저장 결과는 지금과 같다. → Task 4 테스트

## 병렬 구성과 담당 파일

| 단계 | 작업자 | Task | 담당 파일 |
|---|---|---|---|
| A (병렬) | W-A | 1 틱 함수·틱 매니저 | `Engine/World/TickFunction.h/.cpp`(새), `Engine/World/FTickTaskManager.h/.cpp`(새), `Test/TickTaskManagerTest.cpp`(새) |
| A (병렬) | W-B | 2 틱커블·타이머·월드 서브시스템 | `Engine/World/Tickable.h/.cpp`(새), `Engine/World/FTimerManager.h/.cpp`(새), `Engine/World/UWorldSubsystem.h/.cpp`(새), `Engine/Editor/TickableEditorObject.h/.cpp`(새), `Test/TimerManagerTest.cpp`(새) |
| A (병렬) | W-C | 4 콘솔 변수 | `Engine/Core/FConsoleManager.h/.cpp`(새), `Engine/Render/FRenderQualityCVars.h/.cpp`(새), `Engine/Editor/EditorEngine.cpp`의 품질 UI·ini 저장 부분, `Engine/Framework/GameEngine.cpp`의 품질 읽기 부분, `Engine/Framework/Engine.cpp`의 Tick 1단계, `Test/ConsoleManagerTest.cpp`(새) |
| B (A 뒤) | W-A | 3 월드·액터·컴포넌트 통합 | `Engine/World/UWorld.*`, `Engine/World/AActor.*`, `Engine/World/UActorComponent.*`, `Engine/Serialization/FWorldSerializer.cpp`와 액터 직렬화, `Engine/Framework/Engine.cpp`의 Tick 2단계(에디터 틱커블), `Engine/Editor/EditorEngine.cpp`의 일시정지·TimeDilation 툴바(있으면 최소) |

검수 묶음:
- 묶음 1: Task 4(R4). W-C가 끝나면 합쳐서 정식 검수를 받는다.
- 묶음 2: Task 1~3(R3). Task 3이 끝나면 정식 검수를 받는다.

---

### Task 1: 틱 함수와 틱 매니저 (W-A, 단계 A)

**Files:** Create `Engine/World/TickFunction.h/.cpp`, `Engine/World/FTickTaskManager.h/.cpp`, `Test/TickTaskManagerTest.cpp`

**Interfaces (Produces):**
```cpp
enum ETickingGroup : uint8_t { TG_PrePhysics, TG_StartPhysics, TG_DuringPhysics, TG_EndPhysics, TG_PostPhysics, TG_PostUpdateWork, TG_MAX };
enum ELevelTick { LEVELTICK_TimeOnly, LEVELTICK_ViewportsOnly, LEVELTICK_All, LEVELTICK_PauseTick };
struct FTickFunction {
    ETickingGroup TickGroup = TG_PrePhysics;
    float TickInterval = 0.f;
    bool bCanEverTick = false;
    bool bTickEvenWhenPaused = false;
    bool bStartWithTickEnabled = true;
    virtual ~FTickFunction();
    virtual void ExecuteTick(float DeltaTime, ELevelTick TickType) = 0;
    void RegisterTickFunction(UWorld* World);
    void UnRegisterTickFunction();
    bool IsTickFunctionRegistered() const;
    void SetTickFunctionEnable(bool bEnabled);
    bool IsTickFunctionEnabled() const;
};
struct FActorTickFunction : FTickFunction { AActor* Target = nullptr; void ExecuteTick(float, ELevelTick) override; };
struct FActorComponentTickFunction : FTickFunction { UActorComponent* Target = nullptr; void ExecuteTick(float, ELevelTick) override; };
struct FStartPhysicsTickFunction : FTickFunction { UWorld* Target = nullptr; void ExecuteTick(float, ELevelTick) override; };
class FTickTaskManager {
public:
    void AddTickFunction(FTickFunction*);    // RegisterTickFunction이 부름
    void RemoveTickFunction(FTickFunction*); // UnRegisterTickFunction이 부름
    void StartFrame(float WorldDeltaSeconds, ELevelTick TickType, bool bPaused);
    void RunTickGroup(ETickingGroup Group);
    void EndFrame();
};
```
- `FActorTickFunction::ExecuteTick`과 `FActorComponentTickFunction::ExecuteTick`의 본문은 Task 3이 채운다. Task 1에서는 Target 쪽 함수를 부르는 선언만 둔다. Task 1 테스트는 테스트용 `FTickFunction` 파생으로 검증한다.
- `UWorld::GetTickTaskManager()`는 Task 3이 만든다. Task 1의 `RegisterTickFunction(UWorld*)`는 이 함수 이름으로 매니저를 얻는다.
- 액터별 Δt 배율은 틱 매니저가 아니라 `ExecuteTick` 쪽(Task 3)에서 곱한다.

- [ ] **Step 1:** 위 인터페이스를 구현한다.
  - `StartFrame`: 등록·해제 대기열을 반영하고, 그룹별 큐를 모은다. 이때 TickInterval을 누적하고, 일시정지 중이면 `bTickEvenWhenPaused`가 아닌 것을 걸러 낸다.
  - `RunTickGroup`: 그 그룹 큐를 등록 순서대로 실행한다. 실행 도중 해제된 함수는 건너뛴다.
  - `EndFrame`: 큐를 비운다.
- [ ] **Step 2:** `Test/TickTaskManagerTest.cpp`(자체 `main()`, `RunStandaloneTests.ps1`이 자동으로 찾는다). 검사 항목:
  - (a) 그룹 순서: Pre → StartPhysics → Post
  - (b) TickInterval 0.5에서 Δt 0.1로 10프레임을 돌리면 2번 실행되고, 각 실행의 Δt 합이 0.5다
  - (c) 일시정지 중에는 `bTickEvenWhenPaused`만 실행된다
  - (d) RunTickGroup 도중 등록한 함수는 그 프레임에 실행되지 않고 다음 프레임에 실행된다
  - (e) RunTickGroup 도중 해제한 함수는 같은 프레임의 뒤 그룹에서 실행되지 않는다
- [ ] **Step 3:** 단독 컴파일로 테스트를 실행한다. 레시피는 `Test/MathUtilityTest.cpp` 머리 주석과 같은 방식으로 파일 머리에 적는다. 빌드 잠금 없이 `cl`로 단독 컴파일만 한다. MSBuild는 하지 않는다.

### Task 2: 틱커블·월드 타이머·월드 서브시스템 (W-B, 단계 A)

**Files:** Create `Engine/World/Tickable.h/.cpp`, `Engine/World/FTimerManager.h/.cpp`, `Engine/World/UWorldSubsystem.h/.cpp`, `Engine/Editor/TickableEditorObject.h/.cpp`, `Test/TimerManagerTest.cpp`

**Interfaces (Produces):**
```cpp
enum class ETickableTickType { Conditional, Always, Never };
class FTickableObjectBase { public: virtual ~FTickableObjectBase(); virtual void Tick(float DeltaTime) = 0; virtual bool IsTickable() const { return true; } virtual ETickableTickType GetTickableTickType() const { return ETickableTickType::Conditional; } };
class FTickableGameObject : public FTickableObjectBase {
public:
    FTickableGameObject();  ~FTickableGameObject() override;   // 생성 때 전역 목록에 등록, 소멸 때 해제
    virtual bool IsTickableWhenPaused() const { return false; }
    virtual bool IsTickableInEditor() const { return false; }
    virtual UWorld* GetTickableGameObjectWorld() const { return nullptr; }  // nullptr이면 모든 월드에서 돈다
    static void TickObjects(UWorld* World, ELevelTick TickType, bool bIsPaused, float DeltaSeconds);
};
class FTickableEditorObject : public FTickableObjectBase { public: FTickableEditorObject(); ~FTickableEditorObject() override; static void TickObjects(float DeltaSeconds); };
struct FTimerHandle { uint64_t Handle = 0; bool IsValid() const; void Invalidate(); };
class FTimerManager {
public:
    FTimerHandle SetTimer(std::function<void()> Callback, float Rate, bool bLoop, float FirstDelay = -1.f);
    void ClearTimer(FTimerHandle& Handle);
    bool IsTimerActive(FTimerHandle Handle) const;
    float GetTimerRemaining(FTimerHandle Handle) const;
    void Tick(float DeltaSeconds);
};
class UWorldSubsystem { public: virtual ~UWorldSubsystem(); virtual void Initialize(UWorld& World); virtual void Deinitialize(); UWorld* GetWorld() const; };
class UTickableWorldSubsystem : public UWorldSubsystem, public FTickableGameObject {
    // GetTickableGameObjectWorld()는 자기 월드를 돌려준다
};
```
- `ELevelTick`은 Task 1의 `TickFunction.h`에서 가져온다. 두 작업자가 같은 시각에 쓰므로, W-B는 이 enum을 다시 선언하지 말고 `#include "TickFunction.h"`만 한다.

- [ ] **Step 1:** 구현한다.
  - `TickObjects`: 순회 도중 등록·해제가 일어나면 지연 처리한다. 순회가 끝난 뒤 반영하고, 해제된 객체는 그 순회에서 건너뛴다.
  - 일시정지 중에는 `IsTickableWhenPaused()`만 돈다.
  - `FTimerManager::Tick`: 콜백이 그 안에서 `SetTimer`나 `ClearTimer`를 불러도 안전해야 한다. 루프 타이머는 Δt가 Rate보다 커도 한 프레임에 한 번만 부르고 남은 시간을 이월한다(UE 기본 동작).
- [ ] **Step 2:** `Test/TimerManagerTest.cpp`(자체 `main()`). 검사 항목:
  - (a) 1회 타이머가 Rate가 지난 프레임에 정확히 한 번 실행된다
  - (b) 루프 타이머가 1초에 Rate 0.25로 4번 실행된다
  - (c) 콜백 안에서 자기 자신을 ClearTimer해도 안전하다
  - (d) 틱커블을 만들고 지우면 그 사이 TickObjects에서만 Tick이 불린다
  - (e) 일시정지 중에는 IsTickableWhenPaused인 틱커블만 돈다
- [ ] **Step 3:** 단독 컴파일로 테스트를 실행한다(Task 1과 같은 방식).

### Task 3: 월드·액터·컴포넌트 통합 (W-A, 단계 B)

**Files:** Modify `Engine/World/UWorld.h/.cpp`, `Engine/World/AActor.h/.cpp`, `Engine/World/UActorComponent.h/.cpp`, 액터·월드 직렬화(`AActor::Serialize`, `FWorldSerializer.cpp`의 `[World]` 절), `Engine/Framework/Engine.cpp`(Tick 2단계에 `FTickableEditorObject::TickObjects`. 에디터 빌드에서만 돈다. 방법은 Engine의 가상 훅을 EditorEngine이 오버라이드하는 것이다), 필요하면 `Engine/Editor/EditorEngine.cpp`의 PIE 툴바(일시정지 토글 하나)

**Interfaces:**
- Consumes: Task 1, Task 2의 전부.
- Produces:
  - `AActor`: `FActorTickFunction PrimaryActorTick`, `float CustomTimeDilation = 1.f`, `void RegisterAllActorTickFunctions(bool bRegister, bool bIncludeComponents)`, `virtual void TickActor(float DeltaTime, ELevelTick TickType, FActorTickFunction& ThisTickFunction)`(기본 동작은 `Tick(DeltaTime)`).
  - `UActorComponent`: `FActorComponentTickFunction PrimaryComponentTick`, `void RegisterComponentTickFunctions(bool bRegister)`, `void SetupActorComponentTickFunction(FTickFunction*)`, `virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)`(기본 동작은 기존 `Tick(float)`).
  - `UWorld`: `FTickTaskManager& GetTickTaskManager()`, `FTimerManager& GetTimerManager()`, `FStartPhysicsTickFunction StartPhysicsTickFunction`, `void SetupPhysicsTickFunctions(float DeltaSeconds)`, `void SetPaused(bool)`, `bool IsPaused() const`, `float TimeDilation = 1.f`, `template<class T> T* GetSubsystem() const`. 월드 서브시스템은 월드가 생성·소유한다(등록 함수 또는 템플릿 `AddSubsystem<T>()`).

- [ ] **Step 1:** 스펙 02의 "R3 틱 매니저" 등록 경로대로 한다.
  - BeginPlay에서 `RegisterAllActorTickFunctions(true, true)`를 부른다. EndPlay와 Destroy에서 해제한다.
  - 지금의 `UWorld::Tick` 본문(스펙테이터 → 물리 → 모든 액터 DispatchTick)을 Global Constraints의 순서로 바꾼다.
  - 실패 격리는 지금 `DispatchTick`과 같게 유지한다. 실패 플래그는 액터와 컴포넌트에 각각 있다. 보고는 기존 `ReportNativeFailure`를 쓴다.
  - 스크립트 컴포넌트의 Tick은 소유 액터의 틱 그룹(기본 PrePhysics)에서 돈다.
  - 컴포넌트 틱 함수의 `bCanEverTick`은 지금 Tick을 오버라이드하는 컴포넌트(스크립트 등)만 켠다. 나머지는 끈다.
  - 타이머 콜백 안에서의 스폰·파괴를 지금의 `DispatchScope`·`RequireMutationAllowed`와 맞춘다. 방법은 둘 중 하나다:
    - 타이머를 DispatchScope 밖에서 돌린다.
    - 스폰·파괴를 지연 큐에 넣는다.
    고른 쪽과 이유를 보고에 적는다.
- [ ] **Step 2:** 직렬화 키를 추가한다. 이름은 `TickGroup`(정수 또는 이름), `TickInterval`, `CustomTimeDilation`, `[World]`의 `TimeDilation`이다. 키가 없으면 기본값을 쓴다. Undo/PIE 복제(`CloneActor`·`CopyWorld`)도 이 값을 복사한다.
- [ ] **Step 3:** 빌드와 확인을 맡긴다. 잠금은 `build:myfirstgameengineproject`, 화면을 쓰면 `screen`도 잡는다.
  - 기존 게이트: `--meshrevisiontest`, `--render-performance-selftest`, `--raster-lighting-selftest`, `RunStandaloneTests.ps1`, `ScriptPackagingTest.ps1`.
  - 실제 에디터 PIE 확인(임시 캡처 훅은 `.superpowers/sdd/<이번 묶음>/`의 백업을 참고해 잠시 넣었다가 반드시 지운다):
    - (a) ExampleActor.lua Tick 로그가 프레임당 1줄
    - (b) Box 콜라이더가 있는 물리 액터가 낙하한다. PostPhysics로 지정한 액터의 Tick에서 같은 프레임의 물리 위치를 읽는 것을 로그로 확인한다
    - (c) 일시정지 중 낙하가 멈추고, 자유 비행 카메라는 움직인다
    - (d) TimeDilation 0.5에서 같은 높이 낙하 시간이 약 두 배다

**확인(지휘자):** 위 Step 3의 결과 기록과 캡처. 저장한 월드를 다시 열었을 때 틱 설정 값이 유지되는지.

### Task 4: 콘솔 변수 (W-C, 단계 A, 묶음 1)

**Files:** Create `Engine/Core/FConsoleManager.h/.cpp`, `Engine/Render/FRenderQualityCVars.h/.cpp`, `Test/ConsoleManagerTest.cpp`. Modify `Engine/Framework/Engine.cpp`(Tick 1단계), `Engine/Editor/EditorEngine.cpp`(품질 UI가 CVar를 거치게, ini 저장), `Engine/Framework/GameEngine.cpp`(GameSettings.ini 읽기 뒤 CVar 반영)

**Interfaces (Produces):**
```cpp
class IConsoleVariable { public: virtual ~IConsoleVariable(); virtual void Set(const char* Value) = 0; virtual int GetInt() const = 0; virtual float GetFloat() const = 0; virtual bool GetBool() const = 0; virtual std::string GetString() const = 0; };
class FConsoleManager {
public:
    static FConsoleManager& Get();
    IConsoleVariable* RegisterConsoleVariable(const char* Name, int Default, const char* Help);
    IConsoleVariable* RegisterConsoleVariable(const char* Name, float Default, const char* Help);
    IConsoleVariable* RegisterConsoleVariable(const char* Name, bool Default, const char* Help);
    IConsoleVariable* FindConsoleVariable(const char* Name) const;
    void RegisterConsoleVariableSink(std::function<void()> Sink);   // 이름은 UE RegisterConsoleVariableSink_Handle과 같은 뜻
    void CallAllConsoleVariableSinks();   // 전역 dirty가 켜져 있으면 sink 전부를 한 번 부르고 dirty를 끈다
};
```
- `Set`은 값이 바뀌었을 때만 전역 dirty를 켠다(UE `OnCVarChanged`).
- `Engine::Tick` 1단계에서 `CallAllConsoleVariableSinks()`를 한 번 부른다.

- [ ] **Step 1:** `FRenderQuality` 필드마다 CVar를 만든다.
  - 이름은 Editor 프로필이 `r.Editor.<Field>`, Game 프로필이 `r.Game.<Field>`다. 예: `r.Editor.SSAA`, `r.Game.GISamples`.
  - sink가 CVar 값을 `editorRS_`·`gameRS_`(EditorEngine)와 `renderQuality_`(GameEngine)에 복사한다.
  - 에디터 품질 UI는 값을 바꿀 때 직접 필드를 쓰지 않고 CVar `Set`을 부른다.
  - ini 읽기는 CVar에 값을 넣는다. ini 쓰기는 지금처럼 `WriteRenderQuality`가 같은 형식으로 쓴다.
  - `depthView`는 에디터 전용이고 요청마다 명시하는 값이다. CVar로 옮기지 않는다.
  - `FDeveloperSettings`는 건드리지 않는다.
- [ ] **Step 2:** `Test/ConsoleManagerTest.cpp`(자체 `main()`). 검사 항목:
  - (a) 같은 프레임에 Set을 3번 해도 sink는 다음 `CallAllConsoleVariableSinks`에서 1번만 불린다
  - (b) 같은 값으로 Set하면 dirty가 켜지지 않는다
  - (c) Read/WriteRenderQuality 왕복 결과가 CVar를 거쳐도 같다
- [ ] **Step 3:** 단독 컴파일로 테스트를 실행한다. MSBuild 빌드는 지휘자가 합칠 때 한다.

**확인(지휘자):**
- 빌드 뒤 기존 게이트를 돌린다.
- 에디터에서 SSAA를 바꾼다(명령으로 CVar를 Set해도 되고, UI로 바꿔도 된다). 다음 프레임 렌더에 반영되는지 백버퍼 캡처로 본다.
- 저장한 `EditorSettings.ini`의 diff가 형식을 유지하는지 본다.
