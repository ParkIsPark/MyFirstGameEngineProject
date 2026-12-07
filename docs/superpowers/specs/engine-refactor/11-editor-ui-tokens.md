# 시안 스레드가 준 구현 값 (2026-12-07, Figma Proposal A)

아이콘은 Lucide로 통일(Segoe Fluent Icons 쓰지 않음).

## 색
- WindowBg·ChildBg·TabSelected #1E1E1E / DockingEmptyBg·메인 배경 #0E0E0E(패널 사이 2px 틈) / MenuBarBg·탭 줄·TabDimmed #161616
- Header #262626, HeaderHovered #2E2E2E / FrameBg #141414 + Border #2E2E2E, FrameBorderSize 1 / Button #2A2A2A
- 선택 줄 #2C5A9E, 선택 글자 #FFFFFF, 선택 줄 보조 글자 #CFE0FF
- 강조 #3D8BFF(체크박스 배경, 세그먼트 활성, SliderGrab, 탭 윗선) / Play #2E7D32 / 뷰포트 선택 외곽선 #FFB020
- 글자 기본 #D6D6D6, 제목 #E6E6E6, 보조 #7A7A7A, 비활성 #555555
- Rounding Window·Frame·Tab 4, 세그먼트 바깥 5, 칩 11

## 탭
- dock 탭에 맞춘다. 활성 탭 위 2px 파란 선 = ImGuiCol_TabSelectedOverline #3D8BFF, TabBarOverlineSize 2
- 비활성 탭은 배경 없음, 글자 #8A8A8A, 아이콘 #6E6E6E

## 위젯
- Vec3Row: 라벨 78px + XYZ 3등분, 각 칸 왼쪽 3px 색 막대(X #D9493D, Y #5BB450, Z #3D7BE0)를 AddRectFilled 후 DragFloat
- 세그먼트: 바깥 #111111, 안 여백 2, 간격 0, 활성만 #3D8BFF + 흰 글자(RadioButton 대체)
- Outliner: 2열 BeginTable + RowBg(#222222), 첫 열 TreeNodeEx, 들여쓰기 16, 행 24
- Content Browser 타일 96×124, 썸네일 80, 3px 종류 색 띠, 이름 11px Medium, 종류 10px 보조색
- 종류 색: World #5BB450, Mesh #3D8BFF, Material #E8954A, Texture #D9493D, Script #A77BF0, HDRI #F2C14E(칩 점 동일)
- 아이콘 색: Mesh #8FC1FF, PointLight #F2D27A, EnvLight #F2C14E, Actor·Script #C9A0FF, Collision #7FD3C8, 폴더 #C9A35A, World·Add #7FCF8A
- Details 섹션 헤더 = 화살표 + 종류 아이콘 13px + 제목 SemiBold + 오른쪽 보조 정보
- 뷰포트 겹침 바: 알약 #141414 82%, 흰 테두리 1px 6%, 높이 26; 통계 상자 검정 35% (UI-C)

## 크기
- 메뉴바 30, 툴바 46, 상태바 24, 툴바 버튼 28, 입력칸 26, 아이콘 16(목록 14). Inter 12px가 흐리면 13px 허용

## 비활성 상태
- PBR 비활성·포워드 RT 비활성은 시안에 없음. 비활성은 글자 #555555 + 툴팁

## 상태·치수 (시안 스레드 2차 답, hover·disabled는 시안 스레드가 정한 값, Inter, px@96DPI)

- dock 탭: 패딩 12/7, 높이 ~28, 아이콘 14 + 간격 6, 라벨 12 Medium. active 배경 #1E1E1E, 윗선 2px #3D8BFF, 라벨 #E6E6E6, 아이콘 #9FB7D9. inactive 배경 없음, 라벨 #8A8A8A, 아이콘 #6E6E6E. hover 배경 #232323, 라벨 #BDBDBD. 포커스 없는 창 active는 윗선 #3D8BFF 50%(TabDimmedSelectedOverline).
- TreeRow(Outliner·컴포넌트·폴더 공용): 높이 24(컴포넌트·폴더 22), 왼 패딩 8 + 깊이당 16(폴더 14), 화살표 12, 아이콘 14, 간격 6, 라벨 12 Regular, Type 11 #7A7A7A, 눈 14 #6E6E6E. 홀수 줄 #222222, hover #2A2A2A, selected #2C5A9E 모서리 3 + 라벨 #FFFFFF, Type·눈 #CFE0FF. 루트 World 라벨 SemiBold #E6E6E6. 숨김은 라벨·아이콘 45% + eye-off. 컴포넌트 트리는 눈 숨김, 폴더 트리는 Type·눈 숨김.
- AssetTile: 96×124, 모서리 4, 썸네일 80(#303030, 아이콘 36), 색 띠 3, 아래 칸 패딩 7/5, 이름 11 Medium #E0E0E0, 종류 10 #7A7A7A, 간격 8. 기본 #262626, hover #2E2E2E, selected 2px 테두리 #3D8BFF, 드래그 중 원본 50%, 이름 변경 중 입력칸(#141414).
- Vec3Row: 라벨 78(12 Regular #BDBDBD), XYZ 3등분 간격 4, 높이 22, 색 막대 3, 값 11 #E0E0E0, 패딩 6/4, 모서리 3. 기본 #141414, hover #1A1A1A + 1px #3A3A3A, 편집 중 1px #3D8BFF, disabled(PIE) 값 #555555, 막대 40%.
- 툴바 버튼: 높이 28, 패딩 7(라벨 있으면 오른쪽 10), 아이콘 16, 모서리 4. 기본 배경 없음(드롭다운형 Add Actor·Ray Tracing은 #2A2A2A), hover #333333, pressed #3A3A3A, disabled #555555. Play #2E7D32, hover #388E3C, 흰 SemiBold.
- 세그먼트: 바깥 #111111 모서리 5 여백 2, 버튼 높이 24, 활성 #3D8BFF 흰 Medium, 비활성 글자 #A8A8A8, hover #222222, disabled #555555.
- 입력칸: 높이 26, 패딩 8, #141414, 테두리 #2E2E2E, 자리표시 #7A7A7A, 포커스 테두리 #3D8BFF.
- 섹션 머리: #262626, 패딩 8/6, 화살표 12, 아이콘 13, 제목 12 SemiBold. 본문 패딩 12/8/10/10, 줄 간격 6, 속성 라벨 칸 104.
- 체크박스 16 모서리 3, 켜짐 #3D8BFF + 흰 체크, 꺼짐 #141414 + 테두리 #444444.
- 칩: 높이 22, 패딩 8/3, 모서리 11. 활성 #3D8BFF 25% 배경 + #3D8BFF 테두리 + 글자 #DCE9FF, 비활성 #262626 + #333333 테두리, 종류 점 6.

## Lucide 이름 (lucide.dev에서 확인, filter→funnel 등 개명 있음)

- 메뉴·툴바: save, undo-2, redo-2, plus, chevron-down, move, rotate-cw, scaling, globe, play, pause, square(Stop), app-window, sun(RT), settings
- 뷰포트 바: menu, video, sun(Lit), layers, eye, grid-3x3, drafting-compass(없으면 rotate-ccw), maximize
- Outliner·Details: search, funnel, eye/eye-off, lock/lock-open, ellipsis, check
- 종류: box, circle, rectangle-horizontal, lightbulb, sun(EnvLight), locate-fixed, square-dashed, file-code, mountain, folder, palette, image, earth, list, square-terminal, hammer, download, refresh-cw
- Play는 채워 보이게 DrawList 삼각형 권장(선 그대로도 OK).

## dock 탭

- PanelTab을 ImGuiCol_Tab/TabSelected/TabSelectedOverline/TabDimmed*에 맞춘다. 탭 줄 배경 #161616, 탭 이름에 아이콘 글리프 + 고정 ID(`"\uXXXX World Outliner###WorldOutliner"`).
- 기본 패널은 닫기·창 메뉴 버튼 숨김(ImGuiWindowClass DockNodeFlagsOverrideSet), 다시 열기는 Window 메뉴. 뷰포트 노드는 NoTabBar/AutoHideTabBar 추천. 탭 줄 오른쪽 ⋯·잠금은 패널 안 첫 줄 오른쪽으로 옮긴다.

## Details 섹션 머리 보조 글자 (접어도 보이는 한 단어 상태, 기존 값만)

- Transform: 비움, attachParent 있으면 "local"
- Mesh: "1,984 tris"(mesh 삼각형 수), 없으면 "No mesh"
- Material: 비움, 없으면 "None"
- Physics: "Sphere"/"Box", Simulate Physics 켜지면 "Simulating"
- Light: "Point"/"Environment"
- Script: "Enabled"/"Disabled", 스크립트 검증 오류가 있으면 빨간 "Error"(#F25C54)

## 구현 메모 (시안 스레드가 짚은 어려운 부분)

1. dock 탭 줄 안 위젯은 공식 API가 없다 → 패널 첫 줄로.
2. "Unsaved changes": 월드 dirty 상태가 지금 없다. 변경 카운터를 두고 저장 시점 값과 비교한다.
3. 뷰포트 겹침 바: 버튼 hover 때 viewportFocused_로 카메라·기즈모 입력을 막는다. R6(ImGui::Image) 뒤 UI-C에서.
4. 슬라이더 + 숫자 칸: 기본 SliderFloat도 되고, 시안처럼은 SliderFloat(format "") + 폭 52 DragFloat.
5. 세그먼트·색 체크박스·칩·색 막대는 커스텀(Button + PushStyleColor + DrawList) → FEditorWidgets.
6. 타일 격자: 가용 폭 ÷ 104로 열 수 계산, SameLine.
7. Outliner: 2열 BeginTable(RowBg), 첫 열 TreeNodeEx + SpanAllColumns, 들여쓰기와 줄무늬 겹침 확인.
8. 글꼴: Inter 12px가 흐리면 13px 또는 imgui_freetype. Lucide 병합 시 GlyphOffset.y ~+2, GlyphMinAdvanceX, 한글 malgun 범위도 같은 아틀라스에.
9. 패널 2px 틈: DockingSeparatorSize 2, Separator #0E0E0E, WindowRounding 4. 노드 안쪽 직각이어도 OK.
10. 메뉴바 가운데 월드 이름·오른쪽 "Unsaved changes": CalcTextSize + SetCursorPosX.
