# 11. 에디터 UI 정리 (Proposal A 시안 적용)

Status: **Implemented**. The approved editor UI was applied; the design description below is historical. See the audit for remaining interaction verification.

## 의도

- 지금 에디터(`Engine/Editor/EditorEngine.cpp`, ImGui 고정 좌표 5분할)는 기능은 다 있지만 툴바 한 줄에 RT 체크박스 6개·백엔드 콤보·셰이딩·기즈모·FPS·Demo가 몰려 있고 모양이 기본 ImGui다.
- 목표: **기능은 하나도 빼지 않고** 배치·모양을 시안(언리얼 느낌 다크)대로 정리한다. 엔진 리팩토링(R5~R8)과 같은 흐름에서 함께 진행한다.
- 시안: Figma https://www.figma.com/design/ZBIX9vPsOwc4jUTjNS7qhA, 프로젝트 파일 `01_main_editor.png`(메인), `02_raytracing_menu_open.png`(RT 메뉴), `03_notes_card.png`(설명 카드).

## 목표 (시안 "정리한 것" 전부 + "새로 제안한 것" 대부분)

1. 툴바 세 묶음: 왼쪽 편집(저장·Undo/Redo·Add Actor·Gizmo Move/Rotate/Scale 아이콘 세그먼트·Local), 가운데 Play(Play/Pause/Stop·Play in Window), 오른쪽 렌더(Shading 세그먼트·`Ray Tracing · <백엔드> ▾`·Render Settings).
2. `Ray Tracing ▾` 메뉴(02 시안): Rasterization 칸에 `Hardware Raster (always on)` 체크(비활성), Enable Ray Tracing, 그 아래 Shadows·Global Illumination·Reflections·Ray-Traced Translucency, Backend 세그먼트(Auto/Compatible/Compute), `Render Settings...` 항목. 툴바 버튼 글자는 `Ray Tracing · Auto`처럼 요청 백엔드를, RT가 꺼져 있으면 `Ray Tracing · Off`를 보인다.
3. Shading 세그먼트: Flat / Gouraud / Phong / **PBR(비활성, 툴팁 "아직 구현 안 됨")**. Flat·Gouraud를 고르면 `Ray Tracing ▾` 버튼과 메뉴 안 RT 칸이 비활성이 되고 툴팁으로 "포워드(Flat·Gouraud)에서는 RT를 쓸 수 없음"을 보인다(00-index 2026-12-07 결정). 저장된 RT 값은 지우지 않는다. 실제 렌더 경로에서 RT를 끄는 것은 R6c (3)의 몫이고, R6c 전까지는 UI 비활성 + 렌더 요청 시 `rayTracing=false`로 넘기는 한 줄로 맞춘다.
4. Depth 토글과 FPS는 뷰포트 위로: Depth View 토글은 뷰포트 상단 바, FPS·ms와 `RT On (Compute) · requested Auto` 통계는 뷰포트 오른쪽 위 겹침 글자.
5. 메뉴바: File·Edit·Window·Build·Help. Window에 Build Log·Render Settings·Developer Settings·ImGui Demo(지금 툴바의 Demo 체크를 옮김). 오른쪽 끝에 "Unsaved changes" 표시(월드가 마지막 저장 뒤 바뀌었으면). 가운데에 월드 이름과 경로.
6. 하단 탭: Content Browser | Build Log(빌드 결과 배지 OK/FAIL/실행 중).
7. Content Browser: 왼쪽 폴더 트리 + 경로 표시 + 색 칩 필터(All/World/Mesh/Material/Texture/Script) + 에셋 검색 + 타일 아래 종류별 색 띠. New·Import·새로고침 버튼은 지금 있는 기능만 연결한다.
8. World Outliner: 검색, 필터, 열 머리(Label/Type), 종류별 아이콘, 표시 토글(눈, 에디터 뷰포트에서만 숨김, 저장하지 않음), 선택 줄 파란색, 하단 "N actors · M selected". Add 버튼은 지금 Add Actor와 같은 동작.
9. Details: 이름 칸 + 액터 종류·에셋 경로 한 줄 + 컴포넌트 트리(루트·자식, Add) + 속성 검색 + 잠금(선택이 바뀌어도 이 액터 유지) + **접히는 섹션을 한 화면에 쌓기**(Transform·Mesh·Material·Physics·Light·Script). Transform XYZ 칸은 빨/초/파 색 막대. 섹션 순서는 시안 순서.
10. 뷰포트 상단 바: 메뉴(≡), Perspective 드롭다운(지금은 Perspective 하나만 활성, 나머지는 비활성 표시), `Lit · <셰이딩>` 표시, Depth View, Show 드롭다운(콜라이더·라이트 아이콘·그리드 표시 토글), 그리드 스냅 0.5, 회전 스냅 15°(ImGuizmo snap 값), 최대화 버튼(뷰포트를 패널 영역까지 넓힘). 아래 도움말 글자(RMB+WASD/QE Fly 등).
11. 상태바: 모드(Editor/PIE) · 선택 · `Hardware Raster | RT On (Compute) | requested Auto` · 빌드 상태 · FPS.
12. 모양: 색 배경 #0E0E0E, 패널 #1E1E1E, 헤더 #262626, 입력칸 #141414, 강조 #3D8BFF, Play #2E7D32, 선택(뷰포트) #FFB020. 둥근 모서리 4px, 패널 사이 2px. 패널 크기 시안대로 Outliner 260px, Details 320px, 하단 236px.

## 비목표·반목표

- docking은 넣는다(사용자 "docking은 구현하기 힘들어?" 2026-12-07 → 넣는 쪽으로 답함). 벤더 ImGui 1.91.5(master)를 공식 `v1.91.5-docking` 태그의 같은 판으로 바꾸고 `ImGuiConfigFlags_DockingEnable` + 메인 창 `DockSpaceOverViewport`. 시안 배치는 첫 실행·`Window > Reset Layout` 때 `DockBuilder`(imgui_internal)로 만든다. 레이아웃은 에디터 전용 `imgui.ini`(gitignore, 패키지·Game 제외). 멀티 뷰포트(창을 OS 창으로 떼기)는 켜지 않는다(GL 컨텍스트 공유·V5 Vulkan ImGui와 얽혀서, 제 판단). 바꾸기 전에 지금 벤더 파일이 원본 1.91.5와 다른지 비교해 로컬 수정이 있으면 옮긴다.
- 비목표: Render Settings·Project/Developer Settings·Material Editor 창, PIE 화면의 새 디자인. 시안에 아직 없다. 새 테마 색만 자동으로 적용된다.
- 비목표: 새 렌더 기능(PBR 구현, 다른 투영 카메라). 버튼만 비활성으로 둔다.
- 반목표(이러면 실패): 지금 되던 기능이 하나라도 사라지거나 동작이 바뀜(Play/Pause/Stop, Play (Window), Undo/Redo, Add Actor, Gizmo, Shading, RT 토글, 컴포넌트 추가, 에셋 드래그 앤 드롭, 스크립트 Details, 머티리얼 편집, 빌드 로그). 개발자 설정을 Game 산출물에 연결함(CLAUDE.md). Game 빌드(`GAME_BUILD`)에 에디터 UI 코드가 들어감.

## 제약

- Win32/VS2022/C++17, 벤더 Dear ImGui·ImGuizmo 그대로. 새 헤더·소스는 여섯 프로젝트·필터 파일에 모두 등록(CLAUDE.md).
- 글꼴: 사용자가 내려받기를 허락함(2026-12-07). 시안대로 Inter(본문 12px)와 Lucide 아이콘 글꼴을 공식 배포본에서 받아 라이선스(OFL·ISC)와 함께 저장소에 넣고 패키지에도 복사한다. 파일이 없으면 ImGui 기본 글꼴로 대체한다.
- 한글 표시가 필요한 곳(경로·로그)은 `malgun.ttf` 한글 범위를 같은 아틀라스에 합친다(제 판단).
- 에디터 전용 설정(패널 크기, Outliner 눈 토글, 잠금)은 월드·프로젝트 파일에 저장하지 않는다.

## 방법 (고른 것)

| 방법 | 내용 | 장단 |
|---|---|---|
| A. 제자리 수정 | `EditorEngine.cpp`(2,232줄) 안에서 Draw 함수들을 고쳐 꾸밈 | 빠르지만 R6(뷰포트 클라이언트)과 같은 파일을 동시에 고쳐 병렬 작업이 막히고 파일이 더 커진다 |
| **B. 패널을 파일로 나눈 뒤 꾸밈 (추천·채택)** | `Engine/Editor/UI/`에 `FEditorTheme`, `FEditorToolbar`, `FEditorOutliner`, `FEditorDetailsPanel`, `FEditorContentBrowser`, `FEditorBottomTabs`, `FEditorStatusBar`, `FEditorWidgets`(Vec3Row·세그먼트·칩·아이콘 버튼)를 두고, `EditorEngine`은 배치와 상태만 가진다 | 엔진 리팩토링 작업자와 파일이 겹치지 않아 병렬이 된다. 처음에 옮기는 비용이 있다 |
| (B에 더함) docking | 패널을 dock 창으로 두고 DockSpace에 기본 배치 | 같은 판 docking 태그로 교체라 API가 그대로다. 고정 좌표 배치 코드가 DockBuilder 기본 배치로 바뀐다 |

각 패널 클래스는 `EditorEngine&`(또는 필요한 상태만 담은 참조)를 받아 그리는 얇은 클래스다. 상태(선택, 플레이 중, Undo 스택 등)는 지금처럼 `EditorEngine`에 둔다.

## 순서 (엔진 리팩토링 묶음과 맞물림)

- **UI-A (4묶음, R5와 병렬)**: ImGui docking 판 교체와 DockSpace 기본 배치(맨 먼저), 테마·글꼴(Inter 본문 + Lucide 아이콘, 공식 배포본을 내려받아 OFL·ISC 라이선스와 함께 벤더), 패널 파일 분리(동작 그대로 옮김), 툴바 세 묶음 + RT 메뉴 + Shading 세그먼트(PBR 비활성, 포워드 RT 비활성), 메뉴바(Window·Help·Unsaved changes), 하단 탭(Build Log), 상태바. R5 작업자는 `Engine/Editor/`를 고치지 않는다.
- **UI-B (5묶음, R6와 병렬)**: World Outliner, Content Browser, Details. R6 작업자는 뷰포트 그리기만 맡고 UI-B 파일은 고치지 않는다.
- **UI-C (R6 다음)**: 뷰포트 상단 바·FPS 겹침·스냅·최대화. R6이 뷰포트를 `FEditorViewportClient` + `ImGui::Image`로 바꾼 뒤에 그 위에 얹는다.

## 확인

- 각 단계 끝에 에디터 스크린샷(백버퍼 캡처)을 시안과 나란히 놓고 배치·색·글자를 직접 비교한다(눈으로 판단하는 결과라 증거 필수).
- 기능 보존: 기존 에디터 테스트(`ScriptEditorBootTest`, `ScriptEditorWorkflowTest`, `ScriptEditorBootTest`의 CopyWorld 경로 등)와 빌드, `GAME_BUILD` Game 구성 빌드, `ScriptPackagingTest`.
- 수동 경로(스크립트로 재현): Play→Pause→Stop, Undo/Redo, Add Actor, 기즈모 이동, Shading 전환(Flat 선택 시 RT 메뉴 비활성), RT 메뉴 토글이 `FRenderFeatures`에 반영, Build Log 탭 배지.

## 작업자에게 남긴 것

- 아이콘 글리프 선택(Lucide 이름), 드롭다운 항목의 문구. 색·크기·위젯 치수는 시안 스레드가 준 값([11-editor-ui-tokens.md](11-editor-ui-tokens.md))을 따른다.
- 패널 클래스 경계를 더 나눌지(예: Details 섹션별 함수).

## 끝난 뒤 보고 (사용자 요청, 2026-12-07)

- UI-A·B·C를 모두 마친 뒤 사용자에게 보고서를 낸다(사용자 "ui 리팩트는 다 한 다음에 구체적으로 화면을 어떻게 구성하는지 아키텍쳐는 어떻게 되는지, 구조도랑 그래프로 표현해서 나한테 보고서로 보고해줘").
- 담을 것: 화면 구성(영역별 패널·위젯과 실제 스크린샷), UI 아키텍처 구조도(`EditorEngine` ↔ 패널 클래스 ↔ 위젯 ↔ 엔진 상태: 월드·`FRenderFeatures`·CVar·Undo 스택), 한 프레임의 그리기 흐름 그래프(Tick → EndOfFrame → 뷰포트 Draw → UI 패널 순서), 상태 변경 흐름(예: Shading을 Flat으로 바꾸면 RT 메뉴 비활성 → 렌더 요청 RT off).
- 형식: 다이어그램이 들어간 문서(Claude Doc 또는 아티팩트)로, 근거 코드 위치를 함께 적는다.
