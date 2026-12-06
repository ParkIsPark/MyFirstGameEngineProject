# 엔진 리팩토링 3묶음 (R4.5 즉시 월드 행렬 + 렌더 dirty 등록 + 컴포넌트 계층·루트 포인터) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.
>
> 실행 규칙(사용자 전역 지침):
> - 구현은 Codex terra 작업자, 지휘는 Opus 스레드가 맡는다. 커밋은 지휘자가 한다.
> - 두 Task는 같은 파일(USceneComponent, AActor, 직렬화)을 고친다. 그래서 병렬로 띄우지 않고 한 작업자가 차례로 한다.
> - 보고서는 UTF-8로 쓴다.

**Goal:**
- 언리얼처럼 setter에서 월드 행렬을 바로 계산하고 자식에게 전파한다.
- 컴포넌트가 스스로 렌더 dirty를 등록한다.
- `USceneComponent → UPrimitiveComponent → (UMeshComponent, UShapeComponent)` 계층과 루트 포인터를 도입한다. 이렇게 하면 콜라이더를 액터 안에서 따로 배치할 수 있다.

**Architecture:**
- 스펙 02의 R4.5 행과 다음 절이 설계를 확정했다:
  - "Push식 dirty 등록 + 프레임 끝 일괄 처리"
  - "역할 나누기"
  - "결정 1", "결정 2"
  - "R4.5 월드 행렬 즉시 계산"
- R5(지속 FScene) 전이므로 프레임 끝 목록은 쌓고 비우기만 한다. 렌더는 지금처럼 매 프레임 `ExtractRenderScene`으로 전체를 추출한다.

**Tech Stack:** C++17, VS2022 Win32, OpenGL, GLM, Dear ImGui/ImGuizmo.

**Spec:** `docs/superpowers/specs/engine-refactor/02-loop-tick-components.md`, `00-index.md`(결정 기록 2026-12-02~03).

## Global Constraints

- **예전 월드 호환은 하지 않는다**(사용자 결정).
  - DefaultSceneRoot 이전 분기와 저장 형식 버전 올림은 만들지 않는다.
  - 대신 저장소 안 월드 파일(`Test/Fixtures/*.world`)과 `Scripts/GenerateProject.ps1`의 기본 월드, 이것들을 읽는 테스트는 새 형식으로 다시 만든다.
  - 형식 1·2 render settings 마이그레이션 테스트는 그 마이그레이션의 의미(숫자 모드 → 이름 기능)를 그대로 검사해야 한다.
- 직렬화 타입 이름은 바꾸지 않는다: Scene, Box/Sphere 콜라이더, Mesh, PointLight, EnvLight, ScriptComponent 등.
- 회전은 degree다(이 GLM 빌드). FCG 투영 규약과 `UMesh::GenerateSphere` 순서는 건드리지 않는다.
- 트랜스폼은 `USceneComponent`에만 둔다. `UActorComponent`로 올리지 않는다. `UScriptComponent`는 공간이 없다.
- 렌더 dirty 비트: `ERenderDirty { None=0, RenderState=1, Transform=2, DynamicData=4 }`. DynamicData는 자리만 둔다.
- 처리 시점은 Engine Tick 4단계 `UWorld::SendAllEndOfFrameUpdates()`다: World.Tick 뒤, Render 전. 처리 때 목록을 지역 변수로 move한 뒤 돈다. R5 전에는 플래그와 목록만 비우고, 처리 개수 통계만 남긴다.
- 실패 격리, Lua 규칙, `FLuaBindingRegistry`(Engine.Log만)는 바꾸지 않는다.
- 6개 프로젝트/필터 등록 규칙과 GAME_BUILD 분리는 지금 그대로다. 커밋 메시지 끝: `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`.

## Review Focus

- 부모를 옮긴 직후(같은 Tick 안) 자식 `GetWorldMatrix()`가 새 값인가. getter는 상태를 바꾸지 않는가. → Task 1 테스트
- 컴포넌트가 dirty 목록에 든 채 파괴되거나 액터가 Destroy될 때 dangling이 없는가(swap-remove). → Task 1 테스트
- 기즈모로 자식 액터·자식 컴포넌트를 옮겨도 상대 TRS가 유지되고, Undo가 한 단계로 되돌리는가. → Task 2 확인
- 콜라이더를 액터 안에서 따로 옮겼을 때 충돌 위치가 콜라이더 월드 위치를 따르는가. 루트 Primitive만 시뮬레이션하는가. → Task 2 확인
- 저장 → 열기 → PIE → Stop 뒤 계층, 루트, 별칭 포인터(mesh/physics)가 같은가. Undo/PIE 복제가 루트 포인터를 새 객체로 다시 연결하는가. → Task 2 확인

## 구성

| Task | 작업자 | 담당 파일 | 검수 묶음 |
|---|---|---|---|
| 1 즉시 월드 행렬·렌더 dirty | W-A | `Engine/World/USceneComponent.*`, `UActorComponent.*`, `UWorld.*`(목록·SendAllEndOfFrameUpdates), `AActor.h`(위치 setter 위임만), `Engine/Framework/Engine.cpp`(Tick 4단계 한 줄), 필드를 직접 채우는 경로(직렬화·CloneActor·CopyWorld)의 마지막 `UpdateComponentToWorld()` 호출, `Test/scenegraph_test.cpp` T6, 루트 `CLAUDE.md`의 해당 문장 | A |
| 2 계층·루트 포인터 | W-A | `Engine/Physics/*`, `Engine/Mesh/UMeshComponent.*`, `Engine/World/AActor.*`, `UWorld.*`, `Engine/Serialization/*`, `Engine/Editor/EditorEngine.*`(기즈모·Details·Add/Clone), `Engine/Render/FRenderScene.cpp`(필요한 만큼), `Test/Fixtures/*.world`, `Scripts/GenerateProject.ps1` 기본 월드, 이것들을 읽는 테스트 | B |

---

### Task 1: 즉시 월드 행렬과 렌더 dirty 등록

**Interfaces (Produces):**
```cpp
// UActorComponent
enum ERenderDirty : uint8_t { RD_None = 0, RD_RenderState = 1, RD_Transform = 2, RD_DynamicData = 4 };
void MarkRenderStateDirty();
void MarkRenderTransformDirty();
void MarkRenderDynamicDataDirty();     // 자리만. 비트를 켜고 등록만 한다
uint8_t GetRenderDirtyFlags() const;
virtual void DoDeferredRenderUpdates(); // R5 전: 플래그만 비운다
// 내부: bRegisteredForEndOfFrameUpdate, int32 endOfFrameIndex = -1 (월드 목록 안 자기 인덱스)

// UWorld
void MarkActorComponentForNeededEndOfFrameUpdate(UActorComponent*);  // 인덱스 기억
void ClearActorComponentEndOfFrameUpdate(UActorComponent*);          // O(1) swap-remove
void SendAllEndOfFrameUpdates();   // 목록 move → 각 DoDeferredRenderUpdates → 통계
struct FEndOfFrameStats { int renderStateUpdates = 0; int transformUpdates = 0; };
const FEndOfFrameStats& LastEndOfFrameStats() const;

// USceneComponent
void UpdateComponentToWorld();                // 자기 ComponentToWorld 재계산 → PropagateTransformUpdate
void SetRelativeTransform(const glm::vec3& loc, const glm::vec3& rotDeg, const glm::vec3& scale);
const glm::mat4& GetWorldMatrix() const;      // 저장된 값만 읽는다
// 없앤다: MarkDirty(), worldDirty_, mutable cachedWorld_ 갱신
```

- [ ] **Step 1:** `Test/scenegraph_test.cpp` T6을 스펙 문구대로 바꾼다. 내용: "setter 1회 = 자기+자식 재계산 1회씩, getter는 재계산 0". 같은 파일에 검사를 둘 더 넣는다:
  - (a) 부모 `SetRelativeLocation` 직후 자식 `GetWorldMatrix()`의 이동 성분이 새 값이다.
  - (b) dirty 목록에 든 컴포넌트를 파괴한 뒤 `SendAllEndOfFrameUpdates()`가 죽지 않는다. 이때 같은 목록의 다른 컴포넌트는 처리된다.
- [ ] **Step 2:** 위 인터페이스를 구현한다.
  - setter·`AttachTo`·`Detach`·`SetRelativeTransform`은 `UpdateComponentToWorld()`를 부른다.
  - 전파받은 컴포넌트마다 `MarkRenderTransformDirty()`를 부른다.
  - 소유 월드가 없을 때(스폰 전)는 플래그만 켠다. 스폰 때 켜진 플래그가 있으면 목록에 넣는다.
  - 메시·머티리얼 교체 setter(`UMeshComponent::SetMesh` 등 지금 있는 setter)는 `MarkRenderStateDirty()`를 부른다.
  - `AActor::SetActorLocation/Rotation/Scale`은 루트의 `SetRelative*`를 부른다.
  - 직렬화, CloneActor, CopyWorld처럼 필드를 직접 채우는 경로는 마지막에 루트의 `UpdateComponentToWorld()`를 한 번 부른다.
- [ ] **Step 3:** Engine Tick 4단계에서 `TickWorld()->SendAllEndOfFrameUpdates()`를 부른다. 월드 Tick 뒤, Render 전이다.
- [ ] **Step 4:** 루트 `CLAUDE.md`의 "Root/component transforms use dirty cached parent * relative matrices; setters propagate dirtiness."를 즉시 계산 방식 설명으로 바꾼다.
- [ ] **Step 5:** 빌드와 확인(빌드 잠금). 기존 게이트와 `RunStandaloneTests.ps1` 전체를 돌린다. 에디터에서 기즈모로 액터를 옮기는 화면을 캡처해 이동이 반영되는지 본다.

### Task 2: 컴포넌트 계층과 루트 포인터

**Interfaces (Produces):**
- `class UPrimitiveComponent : public USceneComponent`.
  - 강체 필드(mass, restitution, friction, bAffectedByGravity, bSimulate, velocity, force, isGrounded)와 AddForce/Integrate/ClearForces는 여기에 남긴다(UE BodyInstance에 해당).
  - `localOffset`은 없앤다. 콜라이더 위치는 상대 트랜스폼(relLocation)이다.
  - `virtual void GetWorldBounds(glm::vec3& outMin, glm::vec3& outMax) const` 하나를 둔다.
- `class UShapeComponent : public UPrimitiveComponent`.
  - `virtual EShape GetShape() const = 0`을 둔다.
  - Box/Sphere의 크기와 AABB 계산은 컴포넌트 월드 행렬(위치·스케일)을 쓴다.
- `class UMeshComponent : public UPrimitiveComponent`. 렌더 메시 컴포넌트이며 시뮬레이션하지 않는다. `bSimulate=false`가 기본값이다.
- `AActor`:
  - `USceneComponent* RootComponent`: 소유는 `components_`의 unique_ptr가 한다.
  - `void SetRootComponent(USceneComponent*)`, `USceneComponent* GetRootComponent() const`.
  - 기본 생성 액터는 이름이 "DefaultSceneRoot"인 `USceneComponent`를 루트로 만든다.
  - `mesh`·`physics` 별칭은 non-owning으로 유지한다. `physics`의 타입은 `UShapeComponent*`다.
  - Get/SetActorLocation 등은 `RootComponent`에 위임한다.
- `UPhysicsWorld`는 `UShapeComponent`만 다룬다. 시뮬레이션 규칙:
  - 루트인 Shape만 Integrate한다. 그 결과로 루트 상대 위치를 바꾸고, 액터가 따라간다.
  - 루트가 아닌 Shape는 bSimulate와 관계없이 움직이지 않는다. 충돌은 하고, 월드 위치로 판정한다.

- [ ] **Step 1:** 계층과 루트 포인터를 구현한다. 타입 이름은 바꾸지 않는다.
  - Box·Sphere를 액터에 붙일 때, 그 액터에 Shape 루트가 없으면 지금처럼 액터를 대표하게 루트로 둘지 정해야 한다. 지금의 "Physics 컴포넌트가 액터를 움직인다"는 사용감을 유지하는 쪽을 고른다. 에디터가 새 Box/Sphere 콜라이더를 붙일 때 루트가 DefaultSceneRoot뿐이면 그 콜라이더를 새 루트로 삼고 기존 루트 자식들을 옮긴다. 고른 규칙을 보고에 적는다.
- [ ] **Step 2:** 직렬화. Actor/component 계층에 루트 표시를 저장한다(예: 컴포넌트 `Root=true` 또는 Actor의 `Root=<index>`). 로드한 뒤 별칭 포인터를 다시 연결한다. Undo/PIE `CloneActor`·`CopyWorld`는 루트와 별칭을 새 객체로 다시 연결한다.
- [ ] **Step 3:** 에디터.
  - 기즈모는 `SetRelativeTransform` 한 번으로 적용한다(`EditorEngine.cpp`의 `inverse(parent) * model` 분해 부분).
  - Details 패널에서 선택한 액터의 콜라이더 상대 위치·회전·스케일을 편집할 수 있게 한다. 지금 localOffset을 편집하던 UI가 있으면 그 자리를 쓴다.
  - Add / Cube는 지금처럼 공유 Cube.mesh를 쓴다.
- [ ] **Step 4:** 저장소 월드 파일을 새 형식으로 다시 만든다.
  - 대상: `Test/Fixtures/RenderParityScene.world`, `ScriptComponentWorld.world`, `WorldFormat1Mode*.world`. 형식 1 파일은 render settings 마이그레이션 입력이니 마이그레이션 키는 그대로 두고 액터 부분만 새 형식으로 바꾼다.
  - `Scripts/GenerateProject.ps1` 기본 월드도 새 형식으로 바꾼다.
  - 이것들을 읽는 테스트의 기대값은 같은 장면을 뜻하도록 맞춘다.
- [ ] **Step 5:** 빌드와 확인(빌드 잠금, 화면을 쓰면 screen 잠금).
  - 기존 게이트 전부, `RunStandaloneTests.ps1`, `ScriptPackagingTest.ps1`, `--render-parity` 계열 fixture 게이트(있으면).
  - 에디터 관찰 증거(백버퍼 캡처 방식, 임시 훅은 끝나면 반드시 제거):
    - (a) 콜라이더를 메시와 다른 위치로 옮긴 액터가 바닥 Box와 충돌할 때, 콜라이더 위치에서 멈춘다
    - (b) 자식 액터를 기즈모로 옮긴 뒤 부모를 옮기면 자식의 상대 위치가 유지된다
    - (c) 저장 → 열기 → PIE → Stop 뒤 같은 장면이다
