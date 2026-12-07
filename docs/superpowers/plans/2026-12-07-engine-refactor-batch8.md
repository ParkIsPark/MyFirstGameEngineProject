# 엔진 리팩토링 8묶음 (R6c 래스터 기능: 포워드 그래프, Backface Culling, 섀도 맵) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Flat·Gouraud(와 Depth View)를 포워드 렌더 그래프(`BuildForwardGraph`)로 옮겨 모든 셰이딩이 그래프를 타게 하고, Backface Culling(음수 행렬식 뒤집기·양면 재질·임포트 감김 정리·CPU 절두체 컬링 포함)과 점광원 큐브 섀도 맵을 넣는다.

**Architecture:**
- `FSceneRenderer`는 셰이딩으로 그래프를 고른다: Phong(Lit) → `BuildDeferredPhongGraph`(7묶음), Flat·Gouraud → `BuildForwardGraph`, Depth View → 포워드 그래프의 디버그 출력. 기존 `passPlan` 스위치 경로는 이번에 없앤다.
- 두 그래프가 공유하는 패스는 같은 함수(`AddShadowDepthPass`, `AddCompositePass` 등)를 쓴다.
- 컬링 상태는 RHI 파이프라인 기술자의 래스터 상태(`cullMode`, `frontFace`)로 표현한다. 인스턴스별 행렬식 부호는 front face를 고른다.
- 섀도 맵은 `ShadowDepth` 패스(첫 그림자 대상 PointLight의 큐브 6면)가 그래프 전이 텍스처로 쓰고, Lighting(디퍼드)·포워드 BasePass가 `Read`로 받아 비교한다.

**Tech Stack:** Win32 VS2022 C++17, OpenGL 3.3/4.3 compatibility, GLSL 330.

**Spec:** `docs/superpowers/specs/engine-refactor/06-render-graph.md` R6c (1)~(3)과 확인. 결정 기록 `00-index.md`(2026-12-03 R6c, 2026-12-07 포워드에서 RT 금지, 2026-12-07 이번 묶음 판단).

## Global Constraints

- **셰이딩 단계 구분 유지:** Flat, Gouraud, Phong의 서로 다른 셰이딩 단계(CLAUDE.md)를 그대로. Blinn-Phong N·H. FCG 투영 규약(음수 near/far, 셰이더의 `-P`, `z = -z`)을 바꾸지 않는다.
- **포워드에서 RT 금지(사용자 확정):** 포워드 그래프는 RayEffects·PathTracing을 등록하지 않는다. 저장된 RT 값은 지우지 않고 실행 시 off로 취급. RT off 계약(레이 백엔드 초기화·할당·업로드·드로우·디스패치·동기화 없음).
- **결과 동일성(Task 1, 2):** 섀도 맵이 들어가기 전까지 Flat·Gouraud·Phong·Depth·RT 이미지는 batch5 기준 PNG와 픽셀 차이 0. 닫힌 메시(기준 장면의 큐브·구)는 컬링을 켜도 같아야 한다. 다르면 감김 방향(FCG 투영의 부호 처리)부터 확인한다.
- **섀도 맵(Task 3)은 의도된 이미지 변화:** 새 기준 이미지를 만들고, RT off 그림자가 보이는 스크린샷과 그림자 없는 설정(섀도 끔)에서 기존 기준과 픽셀 차이 0을 함께 낸다.
- **RT 그림자와 섀도 맵:** RT on이고 RT 그림자가 켜져 있으면 섀도 맵을 샘플하지 않는다(이중으로 어두워지지 않게). 그때 `ShadowDepth`는 그래프에서 컬링된다. RT off면 섀도 맵.
- **계측:** BasePass 전용 `IndexedDrawCalls`/`hardwareDrawCalls` 의미 유지. 절두체 밖 인스턴스는 드로우하지 않으므로 컬링된 수를 별도 계측(`culledInstances` 등)으로 보이고, 큐브 1/100/1000이 모두 화면 안인 기존 검사는 그대로 통과해야 한다. ShadowDepth 드로우는 BasePass 계측에 넣지 않는다. 업로드 1회 계약 유지.
- **GL 3.3 하한, 6묶음 RHI·7묶음 RDG 계약 유지:** 패스는 `FRHICommandList`로만 그린다. 셰이더는 셰이더 타입·맵·이름 연결로.
- **직렬화:** 양면 플래그는 `.material`과 월드 머티리얼 오버라이드에 저장되고, 없는 키는 기본값(양면 아님). 섀도 설정은 렌더 기능(`[RenderFeatures]`)의 이름 있는 키로, 없으면 켬. 월드 포맷 번호는 올리지 않는다(없는 키 = 기본값 규칙).
- **바꾸지 않는 곳:** 레이 백엔드 계열 내부, 폐기 예정 실행기, Lua 바인딩.
- **새 파일**은 여섯 프로젝트·필터 파일 모두에. **빌드·잠금:** 직렬 MSBuild + `_CL_=/FS`, `build:myfirstgameengineproject`, `screen`, `file:myfirstgameengineproject-vcxproj`. 작업자는 커밋하지 않는다.

## Review Focus

1. **음수 스케일:** x만 -1인 큐브가 뒷면이 아니라 앞면으로 보여야 한다(행렬식 뒤집기). 섀도 패스도 같은 규칙.
2. **양면 재질:** 평면(Plane) 양면 재질은 뒤에서도 보이고, 양면이 아닌 평면은 뒤에서 안 보인다.
3. **임포트 감김:** 감김이 뒤집힌 OBJ를 불러와도 바깥면이 보인다(정리 규칙이 뒤집힌 법선 기준으로 동작).
4. **절두체 컬링:** 카메라 뒤·옆 인스턴스는 드로우 0, 화면 가장자리에 걸친 인스턴스는 그려진다(보수적 바운드).
5. **섀도 경계:** 라이트가 물체에 아주 가깝거나 화면 밖이거나 장면이 빈 경우에도 NaN·검은 화면 없이 동작한다(큐브 6면 경계에서 이음새 없음, 라이트 없음·빈 장면이면 섀도 패스 생략).

---

## 파일 경계와 순서

| Task | 작업자 | 담당 | 손대지 않음 |
|---|---|---|---|
| 1 포워드 그래프 | W-R | `FSceneRenderer.*`, 패스 파일(래스터·라이팅·합성)의 포워드 진입점, 포워드 셰이더 클래스 | 머티리얼·임포터·에디터 UI |
| 2a 컬링 데이터 | W-U | 머티리얼 양면 플래그(`UMaterial`·`.material` 직렬화·월드 오버라이드), Details 체크박스, `UObjImporter`/`UFbxImporter` 감김 정리, 렌더 장면 추출의 CPU 절두체 컬링과 계측 | `FSceneRenderer.*`, 패스 파일 |
| 2b 컬링 상태 | W-R | RHI 래스터 상태(`cullMode`, `frontFace`), 두 그래프의 BasePass·PrePass에서 인스턴스 행렬식 부호와 양면 플래그로 상태 선택 | 임포터·UI |
| 3 섀도 맵 | W-R | `AddShadowDepthPass`, 섀도 셰이더 클래스, 디퍼드 Lighting·포워드 BasePass의 섀도 샘플, `[RenderFeatures]` 섀도 키, Render Settings·툴바의 토글(W-U와 조율 없이 W-R이 한 줄 추가) | 레이 백엔드 |

- Task 1(W-R)과 Task 2a(W-U)는 병렬. Task 2b는 Task 1·2a 다음, Task 3은 2b 다음.
- 검수 묶음: **H = Task 1 + 2a + 2b**(포워드 그래프와 컬링, 이미지 동일), **I = Task 3**(섀도 맵, 의도된 변화).

---

### Task 1: 포워드 그래프 (`BuildForwardGraph`)

**Interfaces:**
```cpp
void BuildDeferredPhongGraph(FRDGBuilder&, const FSceneRenderRequest&);   // 7묶음, 이름은 기존 것
void BuildForwardGraph(FRDGBuilder&, const FSceneRenderRequest&);          // Flat, Gouraud, Depth View
struct FForwardSceneTextures { FRDGTextureHandle SceneColorHDR; FRDGTextureHandle SceneDepth; };
```
- [ ] 포워드 그래프: DepthPrePass(공유) → ForwardBasePass(Flat 또는 Gouraud 셰이더 클래스, 조명을 정점/면 단계에서 끝냄) → Composite(공유). Depth View는 ForwardBasePass 대신 깊이 시각화 출력.
- [ ] 지금 Flat·Gouraud가 쓰는 셰이더 계산을 그대로 옮긴다(결과 픽셀 차이 0이 기준). G-buffer를 거치던 부분이 있으면 같은 수식을 포워드 셰이더 안으로.
- [ ] 기존 `passPlan` 스위치 경로와 그 전용 코드를 지운다(`UHardwareGBuffer`는 디퍼드 그래프 전용으로 남김). 계측 기대값이 바뀌면 고치기 전에 보고.
- [ ] 그래프 덤프에 Gouraud 모드의 포워드 패스 목록.
- 확인: 빌드·독립 테스트·GL 게이트 4종·5모드 픽셀 차이 0·samples 14,496, RT 저장값 on + Gouraud에서 레이 호출 0, 셰이딩 전환 반복 할당 안정, 에디터 스크린샷(Gouraud).

### Task 2a: 컬링 데이터 (W-U, Task 1과 병렬)

- [ ] 머티리얼 양면 플래그 `bool twoSided=false`: `.material` 저장/읽기(키 없으면 false), 컴포넌트 오버라이드, 렌더 프록시까지 전달(렌더 장면 추출 결과에 필드). Details Material 섹션에 체크박스.
- [ ] 임포트 감김 정리: 삼각형 법선(감김 기준)과 파일 정점 법선의 평균 내적이 음수인 메시(또는 서브메시)는 인덱스 순서를 뒤집는다. 정점 법선이 없으면 손대지 않는다. 진단 로그 한 줄.
- [ ] CPU 절두체 컬링: 렌더 장면 추출(또는 계획) 단계에서 인스턴스 월드 바운드(구 또는 AABB) vs 카메라 절두체(FCG 투영 규약으로 평면 추출). 보수적으로 걸치면 그린다. 계측 `culledInstances`(이름은 구현이 정함)를 Stats에 추가. 레이 백엔드 입력(인스턴스 목록)은 컬링하지 않는다(화면 밖 물체도 반사·그림자에 필요).
- [ ] 독립 테스트: 절두체 평면 판정(앞·뒤·옆·걸침), 감김 정리(뒤집힌 법선 메시), `.material` 왕복.
- 확인: 빌드·독립 테스트·ScriptPackagingTest·render-performance 게이트(1/100/1000 큐브가 컬링되지 않음).

### Task 2b: 컬링 상태 (W-R, Task 1·2a 다음)

- [ ] RHI `FRHIGraphicsPipelineDesc`에 `cullMode{None,Back}`, `frontFace{CCW,CW}` 추가, GL 구현은 `glEnable/Disable(GL_CULL_FACE)`, `glCullFace`, `glFrontFace`. 파이프라인 캐시 키에 포함.
- [ ] 두 그래프의 PrePass·BasePass: 기본 Back 컬링. 인스턴스 월드 행렬 상위 3x3 행렬식이 음수면 front face 반대. 양면 재질은 None. 같은 상태끼리 묶어 그리되 BasePass 인스턴스당 드로우 1회 계약 유지.
- [ ] `UHardwareRasterizer`에 있던 "일부러 끔" 주석·코드 정리.
- 확인: 5모드 픽셀 차이 0, samples, 새 장면 스크린샷 3장(x=-1 큐브, 양면/단면 평면 뒤에서, 뒤집힌 감김 OBJ), 삼각형 수 Stats(뒷면 컬링 전후).

### Task 3: 점광원 큐브 섀도 맵 (W-R)

> 판단(2026-12-07): 엔진에는 방향광이 없고(PointLight·EnvironmentLight만) 레이 백엔드를 이번에 바꾸지 않으므로, 방향광을 새로 넣으면 RT 조명과 래스터 조명이 어긋난다. 방향광은 신설하지 않고 스펙 06 R6c (2)의 "점광원은 큐브맵"을 따른다.

- [ ] `AddShadowDepthPass(FRDGBuilder&, request, light) → FRDGTextureHandle`: 영향 범위가 화면에 닿는 PointLight 중 첫 번째(추출 순서) 하나의 전방향 큐브 섀도. GL 3.3 범위(지오메트리 셰이더 없이 6면을 6번 그림). 거리 저장(R32F 큐브 + 깊이) 또는 깊이 큐브 중 택1하고 이유는 report에. 기본 1024²(설정 512/1024/2048). 라이트 없음·빈 장면이면 패스 생략. 컬링·행렬식 규칙 동일, 바이어스.
- [ ] 디퍼드 Lighting과 포워드 BasePass가 같은 셰이더 함수로 섀도 비교(큐브 방향 샘플 몇 개의 PCF). 섀도 켬/끔은 `[RenderFeatures]`의 `Shadows` 키(없으면 켬), Render Settings와 툴바 RT 옆에 토글.
- [ ] RT on + RT 그림자 켬이면 섀도 맵 샘플 안 함, ShadowDepth 컬링.
- 확인: 섀도 끔에서 5모드 픽셀 차이 0, 섀도 켬 새 기준 이미지(Flat·Gouraud·Phong), RT on 이미지 변화 없음, 물체에 아주 가까운 라이트·라이트 없음·빈 장면에서 NaN·검은 화면 없음, GL 게이트 4종, 에디터 스크린샷.
