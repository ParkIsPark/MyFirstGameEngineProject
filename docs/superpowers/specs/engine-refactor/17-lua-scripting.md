# 17. Lua 스크립팅: 바인딩·리플렉션·게임 스크립트

> Status: Implemented through plan 15 L1–L5. See [Lua Actor Scripting](../../../scripting/lua-actor-scripting.md) for the current API, constraints, and sample.

Status: implemented; see the API reference for current behavior and limitations.

## 1. 목적

Lua만으로 작은 게임 하나를 만들 수 있게 한다. 예: 공을 굴려 점수를 먹고 다음 레벨로 간다. 그러려면 스크립트가 다음을 할 수 있어야 한다.

- 엔진 객체(액터, 컴포넌트)를 객체처럼 다룬다.
- 게임 규칙을 한곳에 둔다.
- 엔진 서비스(입력, 물리, 오디오, 카메라, UI, 레벨)를 부른다.

## 2. Historical baseline (current API linked above)

- `UScriptSubsystem`이 Lua 5.4.9 VM 하나를 가진다. 안전 라이브러리(base, coroutine, table, string, math, utf8)만 연다.
- `FLuaBindingRegistry`는 이름별 설치 함수를 받아 Lua C API로 등록한다. 지금 바인딩은 `Engine.Log` 하나다.
- `UScriptComponent`는 스크립트마다 따로 된 `_ENV`를 가진다. 같은 파일의 바이트코드는 공유한다.
- BeginPlay, Tick, EndPlay는 `lua_pcall`로 부른다. 실패는 그 컴포넌트에서 끝난다.
- 스크립트 Tick은 게임 스레드에서만 돈다. 트랜스폼 setter도 게임 스레드를 요구한다.
- 리플렉션(UCLASS 같은 메타데이터)은 없다. Details 패널과 직렬화는 손으로 짠 코드다.
- 서브시스템 뼈대: `USubsystem`(엔진 수명), `UWorldSubsystem`/`UTickableWorldSubsystem`(월드 수명), `USubsystemManager::Get<T>()`.
- 이미 있는 것: `UAudioSubsystem`, `UPhysicsWorld`, `FInputState`, `ACamera`.
- 게임 UI는 구현되어 있지 않다(08).
- 레포 CLAUDE.md는 "Engine.Log만, 바인딩을 함부로 늘리지 말 것"이다. 이 설계를 시작할 때 이 문장을 바꾼다.

## 3. 접근 비교

| 방식 | 장점 | 단점 |
|---|---|---|
| Lua C API 수동(지금) | 의존성 없음 | 함수마다 스택 조작 10~20줄, 클래스·연산자·상속을 다 손으로 짬 |
| 바인딩 라이브러리(sol2) | 헤더 전용(MIT), C++17·Lua 5.4 지원, 클래스·프로퍼티·연산자를 한 줄로 | 컴파일 시간 증가 |
| 리플렉션 자동 바인딩(언리얼 UnLua식) | 메타데이터 한 번으로 Lua·Details·직렬화가 따라옴 | 리플렉션 시스템을 먼저 만들어야 함 |

### 언리얼은 어떻게 하나

- UHT(Unreal Header Tool, UE5부터 C#)가 빌드 전에 `UCLASS`/`UPROPERTY`/`UFUNCTION`이 붙은 헤더를 파싱한다. 그리고 `.generated.h`/`.gen.cpp`를 만든다.
- 생성물에는 다음이 들어 있다.
  - `UClass`
  - `FProperty`(이름, 타입, 오프셋, 플래그)
  - `UFunction`과 그 thunk(`execFoo`: 파라미터 버퍼를 풀어 진짜 함수를 부름)
- 블루프린트는 `ProcessEvent(UFunction*, 파라미터 버퍼)`로 C++을 부른다. `BlueprintImplementableEvent`는 반대 방향이다. C++이 이름으로 UFunction을 찾아 스크립트 구현을 부른다.
- UnLua는 이 리플렉션 위에 얹힌다.
  - UClass를 Lua 메타테이블로 만든다.
  - `__index`가 FProperty와 UFunction을 이름으로 찾는다.
  - 이벤트 덮어쓰기는 UFunction의 실행 포인터를 자기 thunk로 바꿔치기한다.
  - 리플렉션 안 된 타입은 정적 export 매크로로 손 바인딩한다.
- 따라가 볼 곳: UE 5.9 소스 `ScriptCore.cpp`의 `UObject::ProcessEvent`, 아무 `.gen.cpp`의 `exec` thunk.

### 결정(추천)

- 처음에는 sol2로 손수 고른 API를 바인딩한다.
- 바인딩이 많아져 반복이 보이면, 매크로로 손 등록하는 경량 리플렉션(§5)으로 옮긴다.
- 코드 생성기(UHT 같은 것)는 만들지 않는다.

## 4. 구조: 3층 + 이벤트 버스

1. **서비스 모듈**
   - 각 C++ 서브시스템이 자기 Lua 테이블을 `FLuaBindingRegistry`에 등록한다. 예: `UAudioSubsystem` → `Audio.Play("hit.wav")`.
   - 무거운 일(물리, 렌더, 오디오 믹싱)은 C++에 둔다. Lua는 "언제 무엇을"만 정한다.
2. **게임 스크립트**
   - 월드 하나에 하나다. 언리얼 GameMode나 Unity 매니저에 해당한다.
   - 구현됨: `UScriptWorldSubsystem`이 `Config/GameSettings.ini`의 `[ScriptSubsystems] Scripts` 목록을 순서대로 실행한다. 각 파일은 수명주기 콜백을 담은 테이블을 반환한다.
   - 콜백: `OnStart`, `Tick`, `OnActorSpawned`, `OnActorDestroyed`, `OnLevelLoaded`.
   - 점수, 승패, 웨이브, 상태 머신이 여기 들어간다.
3. **액터 스크립트**
   - 지금의 `UScriptComponent`다. 개별 물체의 행동을 맡는다.

층 사이는 이벤트 버스로 잇는다: `Events.Emit(name, ...)`, `Events.On(name, fn)`. 액터 스크립트가 게임 스크립트를 직접 들고 있지 않는다.

## 5. 경량 리플렉션(손 매크로)

클래스마다 표 하나를 둔다. 매크로는 이 표를 채우는 문법이다.

```cpp
enum class EPropType { Float, Int, Bool, Vec3, Color, String, ObjectRef };
struct FPropInfo  { const char* name; EPropType type; size_t offset; uint32_t flags; };
struct FFuncInfo  { const char* name; int (*thunk)(lua_State*, void* self); };
struct FClassInfo {
    const char* name; const FClassInfo* parent;
    std::vector<FPropInfo> props; std::vector<FFuncInfo> funcs;
    void* (*create)();
};
FClassInfo* FindClass(const char* name);
```

```cpp
REFLECT_BEGIN(APointLight, ALight)
    PROP(Intensity,         Editable | Script)
    PROP(AttenuationRadius, Editable | Script)
    PROP(Color,             Editable | Script)
    FUNC(SetColor)
REFLECT_END()
```

매크로가 하는 일:
- `PROP(X)`는 이름, 오프셋, `TypeOf<decltype(T::X)>()`로 정한 타입, 플래그를 넣는다.
- `FUNC(F)`는 템플릿 thunk를 만든다. 시그니처에서 인자 타입을 읽어 Lua 스택에서 꺼내고, `self->F(...)`를 부르고, 반환값을 푸시한다.
- `REFLECT_BEGIN`/`END`는 .cpp의 정적 객체 생성자로 등록부에 넣는다. 컴포넌트 팩토리 자동 등록과 같은 방식이다.

같은 표를 세 곳이 읽는다.
- **Lua:** `__index`/`__newindex`가 이름으로 prop을 찾아 `(char*)obj + offset`을 읽고 쓴다.
- **Details 패널:** `Editable` prop을 돌며 타입별 위젯을 그린다.
- **직렬화:** prop을 돌며 `이름 = 값`으로 저장하고 읽는다.

주의:
- 상속은 `parent`를 따라 찾는다.
- 가상 함수가 있는 클래스의 `offsetof`는 표준상 조건부 지원이다. 멤버 포인터 저장을 대안으로 둔다.
- 값 변경 뒤처리(`MarkRenderDirty` 등)는 prop별 변경 콜백으로 한다. 언리얼의 `PostEditChangeProperty`에 해당한다.

## 6. 런타임

```
엔진 시작   UScriptSubsystem → lua_State 1개, 안전 라이브러리, 바인딩 설치
PIE 시작    파일 → luaL_loadbuffer(파일당 1번, 캐시) → 컴포넌트마다 _ENV
            → 청크 실행 → 모듈 테이블 → 인스턴스 테이블(self.Actor = 핸들)
            → lua_pcall(BeginPlay)
매 프레임   게임 스레드 TickFunction → lua_pcall(Tick, dt)
            코루틴 스케줄러가 Wait이 끝난 코루틴을 lua_resume
PIE 끝      lua_pcall(EndPlay) → 참조 해제 → GC
```

- **액터 핸들:** 액터는 포인터가 아니라 핸들(액터 id + 세대) userdata로 넘긴다. 지워진 액터를 건드리면 "destroyed actor" Lua 에러가 나고 크래시는 없다.
- **스폰과 삭제:** 프레임 끝으로 미룬다.
- **월드 범위:** 스크립트는 PIE/게임 월드만 바꾼다. 에디터 월드는 건드리지 않는다.
- **에러:** 스택 트레이스(`luaL_traceback`)와 함께 Build Log에 남긴다.
- **`Wait(sec)`:** `coroutine.yield`와 스케줄러로 만든다.
- **`require`:** Content/Scripts 안의 모듈만 불러오는 자체 로더로 한다. 표준 `package`는 계속 막는다.

## 7. 스크립트 모양(목표)

```lua
local Spinner = {}
Spinner.Properties = { Speed = 90 }          -- Details에 노출, 월드에 저장

function Spinner:BeginPlay()
  self.light = self.Actor:GetComponent("PointLight")
end

function Spinner:Tick(dt)
  local t = self.Actor.Transform
  t.Rotation = t.Rotation + Vec3(0, self.Speed * dt, 0)
  if Input.IsKeyDown(Key.Space) then
    World.Spawn("Cube", { Location = t.Location + Vec3(0, 2, 0) })
  end
end

function Spinner:OnHit(other)
  self.light.Intensity = 5
  Wait(0.5)
  self.light.Intensity = 1
end
return Spinner
```

## 8. 게임 하나에 필요한 것

| 영역 | 지금 | 필요 |
|---|---|---|
| 수학·트랜스폼 | 없음 | Vec3/Quat/Color(연산자, tostring), Transform |
| 입력 | `FInputState` | 바인딩 |
| 물리 | `UPhysicsWorld` | 충돌 이벤트, 레이캐스트, 힘/속도 |
| 오디오 | `UAudioSubsystem` | Play/Stop/볼륨 |
| 카메라 | `ACamera` | 따라가기, 전환 |
| 스폰·삭제·찾기 | C++만 | 바인딩, 프리팹 |
| 게임 UI/HUD | 없음(08) | 텍스트·이미지·버튼 최소 기능(엔진 기능부터) |
| 레벨 전환 | 월드 로드 | `Game.LoadLevel` |
| 타이머 | 코루틴만 | `Wait`, 타이머 |
| 저장 | 없음 | 작은 키-값 저장 |

가장 큰 빈칸은 게임 UI다. 바인딩이 아니라 엔진 기능부터 필요하다.

## 9. 단계

1. sol2를 도입한다. Vec3/Transform/Time/Log를 바인딩하고, 서비스 모듈 등록 구조를 만든다. 완료 기준: 큐브를 Lua로 돌린다.
2. 게임 스크립트(`UScriptWorldSubsystem`)와 이벤트 버스.
3. 입력, 물리(충돌·레이캐스트), 오디오, 카메라 바인딩. 스폰·삭제·찾기, `Wait` 코루틴.
4. 게임 UI 최소 기능(엔진)과 바인딩.
5. 레벨 전환, 저장, `Properties`의 Details 노출과 저장, `require`, 핫 리로드.
6. (선택) §5 경량 리플렉션으로 바인딩·Details·직렬화를 한 번에 옮긴다.

## 10. 열린 질문

- sol2 도입 여부. 대안은 LuaBridge3나 지금의 수동 C API 유지다.
- 게임 UI를 08 설계대로 먼저 만들지, Lua용 최소 HUD만 먼저 만들지.
- 핫 리로드 때 인스턴스 상태를 유지할지(Properties만 유지 vs 전체 재시작).
