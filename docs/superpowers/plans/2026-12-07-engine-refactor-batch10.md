# 엔진 리팩토링 10묶음 (렌더 기능 값 이전 + GI/ambient 이중 합산 수정) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 툴바의 렌더 기능 값을 월드에서 빼서 RT·Shadows는 품질 프로필 CVar(프로젝트 기본값), 셰이딩 선택은 에디터 뷰포트 설정으로 옮기고, 월드는 선택적 덮어쓰기만 갖게 한다. 그리고 GI가 켜지면 환경 ambient를 더하지 않게 고친다.

**Architecture:**
- 지금 값의 위치: `UScene`의 셰이딩 값(`Engine/Core/UScene.h:19`, 0 Flat / 1 Gouraud / 2 Phong)과 `renderFeatures`(`Engine/Render/FRenderFeatures.h:17-27`), 월드 저장 `[RenderFeatures]`(`Engine/Serialization/FWorldSerializer.cpp:140-146, 267-287`). 품질 값은 이미 `FRenderQuality` + `r.<Profile>.<Field>` CVar(`Engine/Render/FRenderQualityCVars.cpp:12-27`) + 프로젝트 설정(`FRenderQualitySettings`, `FProjectDescriptor`)에 있다.
- 바꾼 뒤: 실효 값 = (월드 덮어쓰기가 있으면 그 값) 아니면 (뷰 값: 에디터 뷰포트는 뷰포트 셰이딩, 게임은 프로필 CVar 기본) → 렌더 요청. 언리얼의 뷰 모드(에디터 뷰포트) + 프로젝트 CVar + Post Process Volume식 레벨 덮어쓰기와 같은 층.

**Tech Stack:** Win32 VS2022 C++17, OpenGL 3.3/4.3, ImGui.

**Spec/결정:** 사용자 승인 2026-12-07 ("ㅇㅇ 그렇게 옮기자", "그것도 고쳐"). `00-index.md`에 10묶음 행 추가. 관련 스펙 `05-render-features.md`, `11-editor-ui.md`, `02-loop-tick-components.md`(CVar R4).

## Global Constraints

- **기존 월드의 보이는 결과 유지:** 예전 월드 파일의 `[RenderFeatures]` 값과 셰이딩 값은 읽을 때 월드 덮어쓰기로 들어간다. 그래서 이전 월드를 열면 지금과 같은 화면이다(GI 수정분 제외). 저장은 덮어쓰기가 설정된 키만 쓴다. 월드 포맷 번호는 올리지 않는다(없는 키 = 덮어쓰기 없음).
- **새 프로필 CVar:** `r.<Profile>.ShadingModel`(기본 Phong), `.RayTracing`(기본 off), `.Shadows`(기본 on), `.RayTracedShadows`·`.RayTracedGI`·`.RayTracedReflections`·`.RayTracedTranslucency`(기본 on), `.RayTracingBackend`(기본 Auto). Editor·Game 두 프로필, 프로젝트 설정에 저장, 없는 키는 기본값. 바뀌면 다음 프레임 시작 sink 1회(R4 규칙), RT 이력 무효화.
- **에디터 뷰포트 셰이딩:** 툴바의 Flat/Gouraud/Phong은 활성 에디터 뷰포트의 셰이딩(에디터 로컬 설정, `Config/DeveloperSettings.ini`와 같은 gitignore 로컬 파일 또는 기존 에디터 설정 파일)에 쓴다. 게임 산출물·월드·프로젝트 설정에 직렬화하지 않는다. PIE 창은 Game 프로필을 따른다.
- **툴바 RT·Shadows 토글**은 Editor 프로필 CVar를 바꾼다. 월드 덮어쓰기가 있는 값이면 툴바에 덮어쓰기 표시(아이콘·툴팁)를 하고, 토글은 덮어쓰기를 바꾼다(사용자가 왜 안 바뀌는지 헷갈리지 않게).
- **월드 덮어쓰기 편집:** World settings(8묶음에서 만든 Render Settings의 `World settings` 칸)에 키마다 "덮어쓰기" 체크 + 값.
- **포워드에서 RT 금지**(사용자 확정) 유지: 실효 셰이딩이 Flat·Gouraud면 실효 RT off, 저장값은 유지.
- **GI 수정:** `CompositeHDR`(`Engine/Render/Shaders/HybridPresentationShaders.h:39`)에서 GI radiance가 있으면 `environmentAmbient`를 더하지 않는다. GL33 Compatible 경로도 같은 합성을 쓰는지 확인하고 같게. RT off·GI off 이미지는 픽셀 차이 0, GI on 이미지는 의도된 변화(새 기준).
- **바꾸지 않는 곳:** 레이 백엔드 내부 계산, Lua 바인딩, 폐기 예정 실행기.
- 새 파일은 여섯 프로젝트·필터 파일에. 직렬 MSBuild + `_CL_=/FS`, 잠금 문장. 작업자는 커밋하지 않는다.

## Review Focus

1. **예전 월드 열기:** RT on으로 저장된 예전 월드를 열면 RT on(덮어쓰기), 다른 월드로 바꾸면 프로필 값으로 돌아간다. 덮어쓰기 없는 새 월드는 프로필 값.
2. **게임 빌드:** Game 실행은 Game 프로필 + 월드 덮어쓰기만 본다(에디터 뷰포트 셰이딩·Developer Settings 무관).
3. **PIE:** PIE 중 툴바 변경이 Editor 프로필에만, PIE 화면은 Game 프로필 + 덮어쓰기.
4. **Undo/Redo·클립보드 월드**가 덮어쓰기 값을 보존한다.
5. **GI on 장면:** 점광원·바닥이 있는 장면에서 GI가 이중으로 밝지 않고(ambient 빠짐), GI off는 그대로.

---

| Task | 담당 | 파일 | 병렬 |
|---|---|---|---|
| 1 값 이전 | W-U | `FRenderFeatures.h`(덮어쓰기 구조), `UScene.h`, `FWorldSerializer.cpp`, `FRenderQuality*`/`FRenderQualityCVars`/`FRenderQualitySettings`/`FProjectDescriptor`, `EditorEngine.cpp`, `Engine/Editor/UI/*`, `GameEngine.cpp`, 실효 값 계산이 들어갈 렌더 요청 조립부, 관련 테스트(`world_serialize_test`, `RenderQualityMathTest`, 픽스처) | Task 2와 병렬 |
| 2 GI 합성 | W-R | `HybridPresentationShaders.h`(및 GL33 대응 합성), 레이 효과 GL 게이트 기대값 | Task 1과 병렬 |

검수 묶음: **L = Task 1 + 2** (하나).

### Task 1: 렌더 기능 값 이전 (W-U)

- [ ] `FRenderFeatureOverrides`(키마다 `std::optional`)를 월드(`UScene`)에 두고, 기존 `renderFeatures`·셰이딩 필드는 실효 값 계산으로 대체. 실효 값 함수 하나(`ResolveRenderFeatures(profile, viewportShading?, overrides)`)를 에디터·게임·PIE가 같이 쓴다.
- [ ] 프로필 CVar 추가·저장·정규화, 이력 무효화.
- [ ] 월드 읽기: 예전 키는 덮어쓰기로. 쓰기: 설정된 덮어쓰기만. 정규 픽스처 갱신은 이 규칙에 맞는 만큼만.
- [ ] 툴바(셰이딩 → 뷰포트, RT·Shadows → Editor 프로필 또는 덮어쓰기 표시), World settings의 덮어쓰기 편집, Render Settings 프로필 탭에 새 CVar.
- 확인: 빌드, 독립 테스트, GL 게이트 4종, 예전 월드 3개(RT on/off, Flat) 열기 전후 이미지 동일, Review Focus 1~4 수동 경로를 스크립트·증거 생성기로, 에디터 스크린샷(툴바·World settings).

### Task 2: GI·ambient 이중 합산 수정 — 셰이더 퍼뮤테이션 (W-R)

사용자 결정(2026-12-07 "3번 ㄱㄱ"): 유니폼 분기(1)·specialization constant(2)가 아니라 **셰이더 퍼뮤테이션(3)**으로 한다. 언리얼 `FShaderPermutationDomain`·`ShouldCompilePermutation` 방식.

- [ ] 셰이더 시스템(7묶음 `FShaderType`/`FGlobalShaderMap`/`TShaderRef`)에 퍼뮤테이션 도메인 추가: 셰이더 타입이 bool 차원 목록(이번엔 `GI_ON` 하나)을 선언하고, 퍼뮤테이션 번호 = 차원 비트 조합. `ShouldCompilePermutation(id)`로 거를 수 있게(이번엔 둘 다 컴파일). 맵 키 = (타입, 퍼뮤테이션 번호). 소스는 `#version` 줄 바로 뒤에 `#define GI_ON 0/1`을 넣어 만든다.
- [ ] 합성 셰이더(`HybridPresentationShaders.h` CompositeHDR)를 `#if GI_ON` (emissive + optical.a·(direct + gi) + optical.rgb) / `#else` (emissive + optical.a·(environmentAmbient + direct) + optical.rgb)로 나눈다. `uHasGIRadiance` 유니폼 분기는 지운다. 반사 검사는 퍼뮤테이션마다 돌고, GI 끔 퍼뮤테이션에 `uGIRadiance` 샘플러가 없는 것을 오류가 아니라 그 퍼뮤테이션의 정상으로 다룬다.
- [ ] GL 단계: 두 프로그램을 미리 컴파일하고, 프레임에 GI radiance가 실제로 있는지(GI 켬 + 레이 효과가 그 프레임에 GI를 냈는지)로 고른다. 파이프라인 캐시 키에 퍼뮤테이션 번호가 들어간다.
- [ ] Vulkan 연결(문서만): V2에서 빌드 시 퍼뮤테이션마다 SPIR-V 하나(`glslc -DGI_ON=0/1`), PSO 캐시 키에 같은 번호. 이 연결을 `07-rhi.md`·`10-vulkan-migration.md`의 셰이더 절에 한 단락으로 적는다.
- [ ] GL33 Compatible 경로가 같은 합성을 쓰는지 확인하고 같게.
- 확인: RT off·GI off 5모드 픽셀 차이 0, GI on 전후 이미지(기본 큐브 장면, 점광원+바닥 장면) 직접 보고 report에, 레이 효과 게이트 기대값 변경은 이유와 함께.
