# 계획 5. 게임 UI (`FWidgetApplication`, UMG/Slate를 작게 줄인 것)

Status: **Implemented**. Runtime widgets and Lua UI bindings are implemented; the widget editor and asset serialization remain future work. The plan below is historical; see [00-index.md](00-index.md) and the audit for current scope and outstanding verification.

결정: 사용자 승인(2026-12-04, 고컴그 공부 스레드). C05(원·음함수)를 SDF UI로 녹이자는 사용자 아이디어에서 나왔다.

## 배경

- 지금 엔진에는 게임 안 UI가 없다. 에디터 ImGui뿐이다.
- 에디터는 ImGui, 게임 UI는 새 위젯 시스템으로 **나란히** 간다. 이름은 `FWidgetApplication`이고, 기존 `FUIApplication`(에디터 ImGui 프레임 래퍼, [02](02-loop-tick-components.md) R1 "UI 프레임 분리", [03](03-scene-renderer-threads.md) 23행)과는 따로 둔다.

## ① 틱 (게임 스레드)

- 엔진 루프에서 **월드 틱 뒤에** `FWidgetApplication::Tick()`(델타 인자 없음, 아래 "자기 시계")을 돌린다.
- 순서: 입력(위젯 히트 테스트, 위에 있는 위젯부터, 아래 "입력 구조") → 위젯 틱 → 레이아웃(앵커, 오프셋, 크기) → `OnPaint`로 그리기 요소 목록 생성 → `EnqueueRenderCommand("DrawUI", 목록 복사본)`.
- 틱 그룹(`FTickTaskManager`)이나 월드에 속하지 않는다. 그래서 월드 없는 메인 메뉴·로딩 화면, 게임 일시정지 중에도 돈다. `FTickTaskManager`·틱커블과 별개로 엔진 루프가 직접 부르는 세 번째 틱 경로다.
- 언리얼 근거:
  - `Source/Runtime/Launch/Private/LaunchEngineLoop.cpp` 6012 `GEngine->Tick` 뒤 6074 `FSlateApplication::Get().Tick(ESlateTickType::PlatformAndInput)`, 6144 `Tick(TimeAndWidgets)`.
  - `Source/Runtime/Slate/Private/Framework/Application/SlateApplication.cpp` 1715 `Tick`, 1860 `TickAndDrawWidgets`, 1931 `DrawWindows` 호출 → 1514 `PrivateDrawWindows` → 1607 `Renderer->DrawWindows`.
  - UMG: `Source/Runtime/UMG/Private/Slate/SObjectWidget.cpp:114/128` → `UserWidget.cpp:2127` `NativeTick`.

### 자기 시계와 자기완결 (결정, 2026-12-04, 사용자 "위젯이 자기 스스로 시스템을 언리얼처럼 완결성 있게 들고있고 시계도 들고있게")

- `FWidgetApplication`은 **자기 시계를 직접 가진다**. 월드 시계(일시정지, Time Dilation이 적용된 값)에 종속되지 않는다.
- `Tick()`은 델타를 인자로 받지 않는다. 안에서 플랫폼 시간(`glfwGetTime` 등)으로 실제 델타를 재고, 너무 큰 값은 자른다.
- 그 델타 하나로 안에서 순서대로 돈다: 입력 라우팅(히트 테스트 → `OnClicked`) → 위젯 트리 Tick(위젯 Tick, Lua 연결 뒤에는 Lua `OnTick(dt)`) → 그릴 목록 생성.
- UI 모듈은 월드·게임 프레임워크에 의존하지 않는 **자기완결 시스템**으로 둔다. 그래야 일시정지 메뉴가 멈추지 않고, 나중에 모달 루프처럼 엔진 루프 밖에서 UI만 돌릴 때도 그대로 쓴다.
- 언리얼 근거(`Source/Runtime/Slate/`):
  - `Launch/Private/LaunchEngineLoop.cpp:6074` `FSlateApplication::Get().Tick(ESlateTickType::PlatformAndInput)`. 델타 인자가 없다. 선언도 `Tick(ESlateTickType)`뿐이다(`Public/Framework/Application/SlateApplication.h:458`).
  - `Private/Framework/Application/SlateApplication.cpp:1734` `GetDeltaTime()` ← `TickTime()`(1770)이 `CurrentTime = FPlatformTime::Seconds()`(1773)로 재고 1777에서 자른다(`MaxQuantumBeforeClamp`).
  - 같은 델타가 `TickPlatform`(1744)과 `TickAndDrawWidgets`(1760)로 내려간다.
  - 모달 루프(2376~2398)는 엔진 루프 밖에서 Slate가 혼자 `TickPlatform`·`TickAndDrawWidgets`를 부른다.
- 확인: 월드 Time Dilation 0.1이나 일시정지 중에도 UI 애니메이션·버튼 반응이 실제 시간대로 돈다.

## ② 그리기 (렌더 스레드)

- 게임 창에서는 씬 그래프 `Execute` 뒤, Present 전에 `DrawUI`가 스왑체인에 그린다. PIE에서는 전방·지연 렌더링 모두 마지막 후처리 뒤에 `GameUI` 패스를 붙여 뷰포트 텍스처에 그린다. ImGui가 그 텍스처를 읽는다.
- 게임 스레드가 `shared_ptr<const FWidgetDrawList>`로 그릴 목록과 텍스처 픽셀을 고정한다. 빈 목록은 패스를 만들지 않는다.
- 이유: (1) UI는 씬 업스케일과 상관없이 화면 원래 해상도로 그린다. (2) 월드 없이도 그린다. (3) 뷰포트가 여러 개여도 창 단위로 그린다.
- 언리얼 근거: `Source/Runtime/SlateRHIRenderer/Private/SlateRHIRenderer.cpp` 1414 `DrawWindows` → 1764 `ENQUEUE_RENDER_COMMAND(SlateDrawWindowsCommand)` → 1467 `DrawWindows_RenderThread`.
- R7.5 전에는 `EnqueueRenderCommand`가 즉시 실행이라([03](03-scene-renderer-threads.md) R5) 같은 코드로 동작한다.

## 그리기 방식

- 모든 요소를 **쿼드 + SDF 픽셀 셰이더 하나**로 그린다: 사각형, 둥근 사각형, 원, 고리, 테두리.
- 거리 함수에 `fwidth`를 적용해 출력 대상의 한 픽셀 폭을 구하고 `smoothstep`으로 안티에일리어싱한다.
- 이미지는 텍스처, 글자는 폰트 아틀라스(나중에 SDF 폰트).
- U2 결정(2026-12-15) — Vulkan GLSL 450과 진단용 OpenGL GLSL 330에서 같은 RHI 패스를 지원한다. 단위 쿼드(정점 4개, 인덱스 6개)를 인스턴싱하고 그리기 순서에서 같은 텍스처가 연속하는 구간마다 한 번 호출한다. 기존 색상을 불러와 미리 알파를 곱한 색으로 합성한다.
- 좌표는 왼쪽 위가 원점이다. 반지름은 왼쪽 위부터 시계 방향 순서이고 고리의 `ringInner`는 픽셀 단위 내부 반지름이다. `ringFill`은 12시에서 시계 방향으로 0~1이다. `clip`과 `uv`는 최소 x·y와 최대 x·y 순서다. 기본값은 클리핑 없음과 전체 이미지다. `clipEnabled`를 켜면 최소 좌표를 포함하고 최대 좌표를 제외한다. 어느 축이든 최소가 최대 이상이면 빈 영역이므로 아무것도 그리지 않는다.
- 글꼴과 이미지는 프로젝트의 `Content` 폴더에서 먼저 찾고 없으면 엔진 루트의 `Content` 폴더에서 찾는다. 기본 글꼴은 `Content/Engine/Fonts/Inter-Regular.ttf`다. 이미지는 `FWidgetTextureCache::Acquire`로 얻은 ID를 `Bind`로 연결한다. 이미지 로딩 실패는 캐시마다 경로별로 한 번만 기록하고 ID 0을 반환한다.
- `FWidgetFontAtlas::Find`는 크기와 문자별로 1024×1024 R8 페이지에 글자를 추가한다. `Bind`는 해당 목록에 페이지를 연결한다. 각 글자의 위치는 기준선 위치에 `bearing`을 더한 값이다. 첫 업로드 뒤에는 새 글자의 사각형만 전송한다.
- 아틀라스는 한 페이지를 쓰며 기존 글자를 제거하지 않는다. 공간이 부족하면 아틀라스당 한 번 경고하고 미리 확보한 네모 글자를 쓴다. 글꼴에 없는 문자는 `nullptr`를 반환한다.
- 언리얼 근거: `Shaders/Private/SlateShaderCommon.ush` 69 `GetRoundedBoxDistance`(81 `length(pos) - radius`), 84 `GetRoundedBoxElementColorInternal`(104/107 `smoothstep`), `SlateElementPixelShader.usf` 470.

## 입력 구조 (결정, 2026-12-04, 사용자 "ㅇㅇ")

- `UWidget`이 언리얼 `SWidget` 역할을 겸한다. Slate(SWidget)와 UMG(UWidget)를 두 층으로 나누지 않는다.
- `UWidget`에 입력 가상 함수를 둔다: `OnMouseDown`/`OnMouseUp`/`OnMouseMove`/`OnMouseEnter`/`OnMouseLeave`, `OnKeyDown`/`OnKeyUp`. 반환값은 처리 여부 `bool handled`(언리얼 `FReply::Handled/Unhandled`에 해당).
- `OnClicked`는 `UButton`만 가진다. 누름과 뗌이 같은 버튼 위인지 판정한 뒤 C++ 델리게이트와(Lua 연결 뒤) Lua 콜백을 부른다.
- `FWidgetApplication` 입력 처리:
  - 마우스: 히트 테스트로 루트→잎 경로를 뽑고, 잎→루트로 버블링하다 handled면 멈춘다. Tunnel(Preview) 단계는 나중에 붙인다.
  - 키보드: 포커스를 가진 위젯의 경로로 보낸다. 그래서 포커스 개념(현재 포커스 위젯, 클릭 시 포커스 이동)이 필요하다.
  - UI가 처리하지 않은 입력만 게임(플레이어 입력)으로 넘긴다.
- 언리얼 근거(직접 확인, `Source/Runtime/`):
  - `SlateCore/Public/Widgets/SWidget.h` 357 `OnKeyDown`, 388 `OnMouseButtonDown`, 406 `OnMouseButtonUp`, 423 `OnMouseEnter`. `SlateCore/Public/Input/Reply.h` 233 `Handled`, 241 `Unhandled`.
  - `UMG/Public/Components/Button.h:76` `OnClicked`. `Slate/Private/Widgets/Input/SButton.cpp` 351 `OnMouseButtonDown`, 403 `OnMouseButtonUp` → 569 `ExecuteOnClick`.
  - `Slate/Private/Framework/Application/SlateApplication.cpp` 5443 `ProcessMouseButtonDownEvent` → 5533 `LocateWindowUnderMouse` → 5565 `RoutePointerDownEvent`. 라우팅 정책 363 `FTunnelPolicy`, 409 `FBubblePolicy`. 키보드 5112 `ProcessKeyDownEvent`.
- 확인: 버튼 위 클릭은 게임 입력으로 안 넘어가고 빈 곳 클릭은 넘어감, 누른 뒤 버튼 밖에서 떼면 `OnClicked` 안 불림, 포커스된 입력칸에만 키가 감.

## 기본 위젯 계층 (결정, 2026-12-04, 언리얼 UMG 상속 구조를 따름)

```
UWidget                       기반: 레이아웃(지오메트리), 가시성, 입력 가상 함수
├─ UPanelWidget               자식 여러 개, 슬롯 배치
│  ├─ UCanvasPanel            앵커/오프셋
│  ├─ UVerticalBox, UHorizontalBox, UOverlay
│  └─ UContentWidget          자식 하나
│     ├─ UButton
│     └─ UBorder
├─ 잎 위젯: UImage, UTextBlock, UProgressBar, USlider(드래그 바), UScrollBar, UCheckBox, UEditableText
└─ UUserWidget                위 위젯들을 조합한 위젯 에셋 단위. Lua 스크립트는 여기에 붙인다
```

- 언리얼 근거(직접 확인, `Source/Runtime/UMG/Public/`): `Components/Button.h:32` `UButton : UContentWidget`, `ContentWidget.h:12` `: UPanelWidget`, `PanelWidget.h:14` `: UWidget`, `CanvasPanel.h:25`·`VerticalBox.h:23` `: UPanelWidget`, `Image.h:30`·`Slider.h:26`·`ScrollBar.h:15`·`ProgressBar.h:21` `: UWidget`, `Blueprint/UserWidget.h:280` `UUserWidget : UWidget`.

## 곡선 위젯은 만들지 않음 (결정, 2026-12-04, 사용자 "곡선 기반 위젯까지 추가하는건 언리얼에도 없고 우리도 만들 필요 없을 것 같긴해")

- 게임 UI(`FWidgetApplication`)에는 곡선 기반 위젯이나 런타임 곡선 편집 위젯을 만들지 않는다. 언리얼 UMG에도 런타임 곡선 편집 위젯은 없다.
- Slate `FSlateDrawElement::MakeSpline`(`Source/Runtime/SlateCore/Public/Rendering/DrawElementTypes.h:195`), `UWidgetBlueprintLibrary::DrawSpline`(`Source/Runtime/UMG/Public/Blueprint/WidgetBlueprintLibrary.h:85`) 같은 곡선 그리기 요소도 지금 계획에 넣지 않는다(직접 확인).
- 곡선 편집은 에디터(ImGui) 몫이다: [09-math-utility.md](09-math-utility.md) "곡선 그리기".

## 첫 단계 범위

- 1단계: 기반 `UWidget`, `UPanelWidget`, `UContentWidget` + `UCanvasPanel`, `UImage`, `UTextBlock`, `UButton`, `UProgressBar`(원형 게이지 포함), `USlider`.
- 2단계: `UVerticalBox`, `UHorizontalBox`, `UOverlay`, `UBorder`, `UScrollBar`, `UCheckBox`, `UEditableText`, `UUserWidget`.
- 앵커 레이아웃, 클릭 판정, 버블링, 포커스.
- C++ 데모: 체력바, 버튼, 슬라이더.
- 다음 단계로 미룸: 위젯 편집기(아래), 위젯 에셋 저장, Lua 연결.
- **Lua 연결은 별도 결정이 필요하다**: 루트 `CLAUDE.md` 계약은 "`FLuaBindingRegistry`는 Engine.Log만, 바인딩 확장 금지"다. Lua에서 UI를 다루려면 이 계약을 바꾸는 결정을 먼저 받는다.
- 확인: 월드 없는 화면·일시정지 중에도 UI가 그려지고 클릭이 먹힘, 창 크기를 바꿔도 앵커대로 배치, 원·고리 가장자리가 계단 없이 부드러움(스크린샷), 요소 수 대비 draw 수가 배치로 줄어듦(Stats).

## 위젯 편집기 (결정, 2026-12-04, 사용자 "위젯 편집기도 엔진 UI에 포함")

- 에디터(기존 ImGui `FUIApplication` 쪽)에 위젯 에셋(`UUserWidget`)을 만들고 편집하는 패널을 넣는다. 언리얼 UMG Designer에 해당한다.
- 구성:
  - 왼쪽: 팔레트(위젯 종류), 계층 트리.
  - 가운데: 디자인 화면. 실제 `FWidgetApplication` 렌더 결과를 보여 주고, 선택·드래그 배치, 캔버스 앵커 조정.
  - 오른쪽: 디테일(속성 편집), 이벤트에 붙일 Lua 함수 지정(Lua 연결 결정 뒤).
- 저장 형식은 위젯 에셋 파일(직렬화, `FArchive`/팩토리 경로).
- 순서: 런타임 위젯(`FWidgetApplication`과 기본 위젯)이 먼저, 편집기는 그다음 단계.
- 언리얼 근거(파일 존재 확인): `Source/Editor/UMGEditor/Private/WidgetBlueprintEditor.cpp`, `Designer/SDesignSurface.cpp`.
- 확인: 팔레트에서 버튼을 끌어 놓고 저장 → 다시 열면 같은 배치, 게임 실행에서 같은 모양으로 뜸(스크린샷).

## 위치

- 렌더 그래프(R6) 뒤에 둔다(제안). 단계 번호는 [00-index.md](00-index.md)의 순서 표.

## 강의 연결 ([04-lecture-roadmap.md](04-lecture-roadmap.md))

- C05: SDF 원·고리·원형 게이지.
- C06~07: 커브로 UI 이징.
- C13~14: 배경 블러.
- C14-2: FBO로 월드 공간 UI.
