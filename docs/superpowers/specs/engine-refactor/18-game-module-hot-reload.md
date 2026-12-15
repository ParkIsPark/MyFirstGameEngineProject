# 18. 게임 모듈 DLL, Play 빌드·재로드, 리플렉션 (계획 13)

상태: implemented (runtime). 사용자 결정(2026-12-14): "플레이 버튼이 아예 빌드를 담당하게 하고, VS에서 빌드하면 변수 등이 바인딩되어 에디터에 들어가게", "아예 처음부터 해버리자"(게임 UI 계획 12의 B·C묶음보다 먼저).

## 1. 목표

- 사용자가 C++로 게임 코드(액터·컴포넌트 서브클래스)를 짠다.
- **Play를 누르면 게임 코드만 빌드한다.**
  - 성공하면 실행 중인 에디터에 다시 올리고 PIE를 시작한다.
  - 실패하면 Build Log에 오류를 보이고 시작하지 않는다.
- **VS에서 빌드해도** 에디터가 DLL 변경을 보고 같은 재로드를 한다(PIE 중이 아닐 때).
- **리플렉션 매크로로 표시한 변수는**
  - Details 패널에 자동으로 뜨고,
  - 월드 파일에 저장되고,
  - 나중에 Lua에서도 같은 표로 보인다(17 §5).
- **출시용 Game 구성은 지금처럼 exe 하나다(monolithic).** DLL 구조는 에디터 구성에만 쓴다.

## 2. 지금 구조 (조사 결과)

- **Engine.vcxproj**는 StaticLibrary(`bin/Engine.lib`)다. Test.vcxproj와 Template.vcxproj는 엔진 .cpp를 직접 컴파일한다.
- **생성 프로젝트의 사용자 코드**는 `main.cpp`뿐이다(엔진 선택 + `GuardedMain`). C++ 게임 코드 폴더나 모듈 진입점이 없다. 게임플레이는 Lua다.
- **export 매크로가 없다.** Engine/에는 헤더 170개, .cpp 122개, class 정의 약 140개가 있다.
- **CRT는 기본값(/MDd, /MD)이다.** 모듈끼리 new/delete를 주고받아도 CRT만 같으면 안전하다.
- **둘로 쪼개면 깨지는 전역:**
  - `TFactory<Base>::table()`: 헤더 템플릿 안의 static이라 모듈마다 한 벌씩 생긴다. Unregister도 없다.
  - `FConsoleManager` 싱크: 해제 수단이 없다.
  - Tickable 레지스트리.
  - 메시·재질·텍스처 캐시.
  - 렌더 스레드 큐와 `IsInGameThread`.
  - `FTaskGraph`.
  - 셰이더 타입 등록.
  - 입력 콜백 맵.
  - volk 함수 포인터.
  - ImGui `GImGui`와 ImGuizmo 컨텍스트.

  → 이것들은 모두 **Engine.dll 한 곳에만** 있어야 한다.
- **PIE 복사**(`CloneActor`)는 닫힌 타입 목록이다. 모르는 액터는 `AActor`로 뭉개고, 모르는 컴포넌트는 예외를 던진다. 그래서 게임 타입은 PIE를 통과하지 못한다.
- **Undo 스냅숏**은 살아 있는 월드 복사본이다. DLL을 내릴 때 옛 vtable을 쥐고 있게 된다.
- **텍스트 왕복이 이미 있다.** `FWorldSerializer::Save/Load`가 팩토리를 거쳐 객체를 다시 만드는 유일한 경로다.

## 3. 접근 비교

| 방식 | 장점 | 단점 |
|---|---|---|
| A. Engine.dll + 게임 DLL + 직렬화 재로드(언리얼 Hot Reload식) | 구조가 명확함, 에디터 안 꺼짐, 리플렉션과 자연스럽게 연결 | 엔진 export 작업, 재로드 때 옛 객체 정리를 엄격히 |
| B. Play마다 에디터 전체를 재시작(빌드 → 에디터 재실행 → 같은 월드·카메라 복원) | 구현 쉬움, 크래시 위험 없음 | 매번 에디터 재시작(수 초), "실행 중 에디터에 들어간다"는 요구와 다름 |
| C. 함수 단위 패치(Live++ / 언리얼 Live Coding식) | 가장 빠름 | 바이너리 패치 도구를 직접 만들기 비현실적, 상용 도구 필요 |

**결정(추천): A.** B는 사용자가 원한 "빌드해서 에디터에 들어가게"와 다르다. C는 범위 밖이다.

## 4. 모듈 구성

**에디터 구성(생성 프로젝트):**
```
bin/<Project>-Editor.exe   얇은 런처: Engine.dll의 RunEditor(argc, argv) 호출
bin/Engine.dll             엔진 전부 + 에디터 + ImGui + Lua + volk (전역은 여기 하나)
bin/<Project>.dll          사용자 게임 코드, Play/VS 빌드 때 이것만 다시 빌드
```

**Game 구성:** `bin/<Project>-Game.exe` 하나다. main, 게임 코드, 엔진을 정적으로 링크하고 `GAME_BUILD`를 정의한다.
- **바뀌는 점:** 지금 Game 구성에 들어가는 `EditorEngine.cpp`와 `FUIApplication`을 뺀다. 확인하고 정리한다.

**엔진 레포의 `Test.exe`·standalone 테스트:** 지금처럼 정적이다. `ENGINE_API`는 빈 매크로가 된다.

**매크로:**
```cpp
#if defined(ENGINE_DLL_EXPORT)
  #define ENGINE_API __declspec(dllexport)
#elif defined(ENGINE_DLL_IMPORT)
  #define ENGINE_API __declspec(dllimport)
#else
  #define ENGINE_API
#endif
```
- 게임 코드가 쓰는 공개 클래스에 붙인다(`class ENGINE_API AActor`).
- 같은 툴셋·같은 CRT이므로 C4251은 프로젝트 단위로 끈다.

**솔루션(생성 프로젝트):**
- `Engine.vcxproj`
  - Editor 구성: DynamicLibrary, `ENGINE_DLL_EXPORT`.
  - Game 구성: StaticLibrary, `GAME_BUILD`.
- `<Project>.vcxproj`
  - Editor 구성: DynamicLibrary `<Project>.dll`, `ENGINE_DLL_IMPORT`.
  - Game 구성: Application `<Project>-Game.exe`.
- `<Project>Launcher.vcxproj`: Editor 구성만, `<Project>-Editor.exe`.

`TargetName`은 역할마다 따로 둔다. CLAUDE.md의 Editor ↔ Game 교대 빌드 보존 규칙은 그대로다.

## 5. 게임 모듈 진입점

```cpp
class IGameModule {
public:
  virtual ~IGameModule() = default;
  virtual void Startup(FModuleRegistrar& reg) = 0;   // 타입·CVar·리플렉션 등록
  virtual void Shutdown() {}
};
#define IMPLEMENT_GAME_MODULE(T) \
  extern "C" __declspec(dllexport) IGameModule* CreateGameModule() { return new T(); }
```

- 게임 DLL의 정적 초기화로 등록하지 않는다. `Startup`에서 `FModuleRegistrar`를 통해서만 등록한다.
- 레지스트라는 등록마다 모듈 핸들을 기록한다. 내릴 때 그 모듈 것만 한 번에 해제한다.
  - 대상: 팩토리 항목, CVar 싱크, 리플렉션 클래스.
- Game 구성(monolithic)에서는 같은 `CreateGameModule()`을 엔진이 직접 부른다. 등록 경로를 하나로 유지한다.

## 6. 엔진 쪽 바꿀 것

1. **팩토리:**
   - `TFactory::table()`을 Engine.dll 안의 out-of-line 함수로 옮긴다(템플릿 명시적 인스턴스화 + export).
   - `Unregister(type, module)`를 더한다.
   - 엔진 자체 `REGISTER_*`는 그대로 둔다(엔진 모듈 소속).
2. **CVar:** 싱크 등록이 핸들을 돌려주고 `Unregister(handle)`를 더한다.
3. **Tickable:** 등록 해제는 객체 소멸자가 이미 한다. 재로드 순서(§7)가 소멸을 보장한다.
4. **PIE 복사:** `CloneActor`를 직렬화 왕복(`Save` → `Load`)으로 바꾼다. 게임 타입도 팩토리로 다시 만들어진다. 기존 PIE 동작(계층, 컴포넌트 순서, 스크립트 설정, 메시 공유)이 같아야 한다.
5. **Undo:** 스냅숏을 직렬화 텍스트로 바꾼다. `EditorEngine.h:72` 주석이 원래 의도한 방식이다. 그래야 재로드 뒤에도 Undo가 산다.
6. **에디터 raw 포인터:** 선택, `gHiddenActors`, Details 대상. 재로드 전에 비우고, 뒤에 이름이나 id로 다시 잡는다.
7. **리플렉션(17 §5):**
   - `REFLECT_BEGIN/PROP/FUNC/REFLECT_END`.
   - 게임 DLL은 `Startup`에서 등록한다. 엔진 클래스는 정적 등록한다.
   - Details 패널은 반영된 prop을 타입별 위젯으로 자동으로 그린다.
   - 직렬화는 반영된 prop을 `Name=value`로 쓰고 읽는다. 모르는 키는 무시한다.

## 7. Play 흐름

```
Play 클릭
 1. 게임 DLL 빌드: msbuild <Project>.sln /t:<Project> /p:Configuration=Editor  (Build Log)
    실패 → 멈춤, 로그 표시
 2. DLL이 안 바뀌었으면 바로 PIE 시작
 3. 바뀌었으면 재로드:
    a. 에디터 월드 → 텍스트(메모리), 카메라·선택 이름 기억
    b. Undo 스택은 이미 텍스트라 유지
    c. 에디터 월드 EndPlay·삭제, 렌더 스레드 flush (옛 vtable 참조 0)
    d. module->Shutdown(); registrar.UnregisterAll(module); delete module; FreeLibrary
    e. 새 DLL과 PDB를 bin/HotReload/<Project>-<n>.dll로 복사 (원본 잠금 방지)
    f. LoadLibrary → CreateGameModule → Startup
    g. 텍스트 → 월드 복원, 선택·카메라 복원
 4. PIE 시작
```

- **VS 빌드:**
  - 에디터가 매 초 `bin/<Project>.dll`의 수정 시각을 본다.
  - 바뀌었고 PIE 중이 아니면 3단계를 한다.
  - PIE 중이면 Stop 뒤에 한다.
- **재로드 실패:** DLL을 열 수 없거나 `CreateGameModule`이 없으면 검증 단계에서 중단하고 기존 모듈, 월드와 뷰포트를 유지한다.
  - 월드 텍스트·선택·Demo HUD 설정을 기록하고 기존 월드를 EndPlay·삭제한 뒤 기존 모듈을 종료한다. 새 모듈의 시작이나 복원이 실패하면 이전 DLL을 다시 시작하고 텍스트에서 월드와 선택을 복원한다.
  - 이전 DLL 재시작까지 실패하면 엔진 타입의 복구 월드에 알 수 없는 타입의 직렬화 내용을 보존하고 모듈 비활성 상태를 표시한다. 빈 월드로 조용히 대체하지 않는다.
  - 위젯 객체는 월드보다 먼저 정리한다. Demo HUD 설정은 유지된다. 모듈은 재로드 Startup에서 `FModuleRegistrar::EditorViewport()`가 제공되면 저장된 설정으로 HUD를 재생성한다. 일반 위젯 트리 자체의 자동 직렬화는 지원하지 않는다.
- **바꿀 수 없는 경우:** 엔진(Engine.dll) 코드를 바꿨으면 에디터를 다시 켜야 한다. Build 메뉴에서 안내한다.

Reload failures appear in Build Log and the status bar, including deferred reloads. If rollback also fails, the game module is inactive; Play is blocked until the user rebuilds a changed game DLL. Identical failed DLL contents are not retried.

## 8. 하지 않는 것

- Undo와 복사·붙여넣기에서 메시를 복원하려면 `meshRef` 또는 메시 디스크립터를 지정한다.

- 함수 단위 패치(Live Coding).
- 실행 중인 PIE 월드의 상태 유지 재로드. 재로드는 PIE 밖에서만 한다.
- 게임 DLL이 `UMesh`/셰이더/렌더 기능을 서브클래스하는 것. 액터·컴포넌트·서브시스템만 허용한다.
- 리플렉션 코드 생성기(UHT식). 매크로로 손 등록한다.

## 9. 확인

- **샘플 프로젝트:**
  - 생성 프로젝트에 C++ 액터 `ARotatingCube`(`PROP(Speed)`)를 만들어 배치하고 저장한다.
  - Speed를 Details에서 바꾸면 월드 파일에 저장된다.
- **Play 재로드:**
  - `.cpp`에서 회전축을 바꾸고 Play를 누른다. 빌드, 재로드, PIE가 이어지고 바뀐 동작이 보인다.
  - 에디터는 꺼지지 않는다.
  - Undo가 재로드 전 단계까지 된다.
- **새 변수:** `PROP(Color)`를 더하고 VS에서 빌드한다. 에디터 Details에 Color가 자동으로 뜬다.
- **실패 경로:** 컴파일 오류를 낸다. Play가 멈추고 로그가 보이며, 에디터 월드는 그대로다.
- **안정성:** 재로드 20회를 반복해도 크래시나 누수가 없다(핸들, 메모리 추세). Vulkan validation도 0이다.
- **Game 구성:** 같은 게임 코드로 `<Project>-Game.exe` 하나가 만들어지고 실행된다. Package도 된다.
- **회귀:** 엔진 레포 Test.exe와 standalone 매트릭스, Vulkan 스모크, ScriptPackagingTest를 돌린다.

## 10. 열린 질문(제 판단으로 진행, 바꾸려면 말해 주세요)

- **런처를 프로젝트마다 둔다:** `<Project>-Editor.exe` 이름 규칙을 지키기 위해서다. 대안은 엔진 공용 런처 하나다.
- **Undo를 텍스트로 바꾼다:** 큰 월드에서 Undo 메모리와 시간이 늘 수 있다. 측정하고 보고한다.
- **엔진 레포 Test.exe는 정적으로 남긴다:** 엔진 개발용이다. 핫 리로드는 생성 프로젝트에서만 한다.
