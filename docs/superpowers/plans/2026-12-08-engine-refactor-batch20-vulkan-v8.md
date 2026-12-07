# 20묶음: Vulkan V8 (기본값 Vulkan, GL Deprecated 격리) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 기본 RHI를 Vulkan으로 바꾸고, OpenGL을 "Deprecated(진단용)"로 표시해 선택 시 경고하며, GL 전용 코드를 `ENGINE_WITH_GL` 빌드 스위치(기본 켬) 뒤로 격리해 스위치를 끈 Engine·Template 빌드에는 Vulkan 코드만 남게 한다.

**Architecture:** 백엔드 해석 순서는 `--rhi=` > Editor Developer Settings `[Rendering] RHI=` > **Vulkan**. Vulkan을 쓸 수 없을 때(드라이버 없음·요청 GPU 없음)는 GL이 빌드돼 있으면 Deprecated 경고와 함께 GL로 내려가고, 없으면 이유를 남기고 종료한다. GL 전용 파일은 GL 폴더로 모으고 파일 전체를 스위치로 감싸며, 섞인 파일은 GL 부분을 GL 전용 도우미 파일로 빼거나 짧으면 `#if ENGINE_WITH_GL`로 감싼다.

**Tech Stack:** C++17 Win32, MSBuild props, Vulkan 1.3, OpenGL 3.3/4.3(진단용).

**Spec:** `docs/superpowers/specs/engine-refactor/10-vulkan-migration.md` "GL 백엔드 제거 (V8)", 결정 기록 `00-index.md` 2026-12-08 "V8 GL 처리 결정"(사용자 승인). 조사: `.superpowers/sdd/2026-12-08-engine-refactor-batch20-vulkan-v8/gl-inventory.md`.

## Global Constraints

- 사용자 결정: 기본 Vulkan, GL은 Deprecated(진단용)·선택 시 경고, GL 전용 코드(GL RHI·GL 레이 백엔드·GL 컨텍스트 협상·ImGui GL 백엔드·GL만 쓰는 교육용 렌더러)를 한곳에 모아 `ENGINE_WITH_GL` 뒤에 둠, 스위치 기본 켬.
- 기본 빌드(`ENGINE_WITH_GL=1`)의 동작·게이트는 바뀌지 않는다: 모든 GL↔Vulkan 비교 게이트, `RunVulkanSmoke.ps1`, standalone 47, ScriptPackaging, 실제 GL 게이트(hw-raster·raster-lighting·ray-effects·perf·ray-compute-init)가 통과한다.
- GL 기준이 필요한 스크립트와 GL 전용 자체 검사는 기본값 변경에 기대지 않고 GL을 명시한다(`--rhi=gl` 또는 Test의 GL 강제). 기본값이 바뀌어 GL 기준이 몰래 Vulkan으로 바뀌는 일이 없어야 한다.
- Lua 바인딩 확장 금지, 직렬화 형식 변경 없음(Developer Settings INI의 `RHI=`는 로컬 설정이라 예외 아님: 기존 값 그대로 읽힌다).
- 6개 프로젝트·필터 파일 등록 규칙, 직렬 MSBuild `/FS`, 커밋 제외 목록(실행 파일·오브젝트·테스트 이미지·`.spv`·`imgui.ini`·`demo_cube.obj`·`docs/index.bleve/`).

## 결정 (Rulings)

- R1 스위치 모양: MSBuild 속성 `EngineWithGL`(기본 `true`)을 `OpenglViewer.props`에 두고, 참이면 전처리기 `ENGINE_WITH_GL=1`과 GL 라이브러리(`glew32.lib;opengl32.lib;glu32.lib;freeglut.lib`), 거짓이면 `ENGINE_WITH_GL=0`이고 GL 라이브러리를 링크하지 않는다. 명령줄 `/p:EngineWithGL=false`로 끈다.
- R2 스위치를 끈 빌드의 범위: `Engine.vcxproj`(Engine.lib)와 `Template`(Editor·Game 구성)이 빌드되고 실행 파일이 `glew32.dll`/`opengl32.dll`에 의존하지 않는다. `Test.vcxproj`는 GL 기준 비교 하네스이므로 항상 GL을 켠 채 빌드한다(스위치 무시).
- R3 Vulkan 사용 불가 처리: Editor·Game 모두 `Unavailable`/`RequestedDeviceNotFound`이면 GL이 빌드돼 있을 때 GL로 내려가며 Deprecated 경고와 이유를 로그에 남긴다. GL이 없거나 `Failed`면 이유를 로그에 남기고 종료한다(지금 Game의 즉시 throw를 이 규칙으로 바꾼다).
- R4 Deprecated 표시: `FFeatureLifecycleRegistry`에 `rhi.vulkan`(Stable)과 `rhi.opengl`(Deprecated, replacement `rhi.vulkan`, 경고 문구)을 추가한다. `--rhi=gl`, Developer Settings `RHI=OpenGL`, R3 폴백 어느 경로로 GL이 골라져도 경고 한 번. Developer Settings 설명에 RHI 선택지를 넣는다(GL에는 Deprecated 배지).
- R5 교육용 렌더러: GL을 쓰는 Deprecated 경로(CPU software, Pure GPU raytracer, `FDeprecatedWorldRenderExecutor`, `UHybridPass`, `UMeshRayTracer`)는 스위치 뒤로 간다. 스위치를 끈 빌드에서 Developer override는 None만 남고 진단 메시지를 낸다. `URasterizer.h`의 `EShadingModel`처럼 공용 타입이 걸린 곳은 타입을 공용 헤더로 옮겨 끊는다.
- R6 폴더: GL RHI는 지금 `Engine/RHI/OpenGL/`에 그대로 둔다. GL 레이 백엔드(`UGL33*`, `UGL43*`, `FGL43ComputeApi*`, `FRayEffectsBackendCommon.h`, `FPixelUnpackGuard.h`)와 GL 전용 교육용 렌더러는 `Engine/Render/OpenGL/`로 옮긴다. 섞인 파일에서 GL 부분이 30줄을 넘으면 GL 폴더의 도우미 파일로 뺀다(예: Engine.cpp의 GL 컨텍스트 협상·capability 소스). 옮긴 파일은 6개 프로젝트·필터 파일을 함께 고친다.

## Review Focus

1. 기본값이 바뀐 뒤 GL 기준을 만드는 스크립트·GL 전용 자체 검사가 실제로 GL로 도는가(로그의 선택 백엔드 줄) → Task 1.
2. Vulkan 드라이버가 없는 상황(강제 `Unavailable`)에서 Editor와 Game이 GL로 내려가 경고를 남기고 뜨는가, GL이 없는 빌드에서는 이유를 남기고 끝나는가 → Task 1(진단 인자로 강제), Task 2(GL 끈 빌드).
3. Developer Settings INI의 기존 `RHI=Vulkan`/`RHI=OpenGL`/값 없음이 각각 Vulkan/GL(경고)/Vulkan으로 읽히는가 → Task 1.
4. 스위치를 끈 빌드가 실제로 GL을 링크하지 않는가(`dumpbin /dependents`) → Task 2.
5. 스위치를 끈 빌드의 Vulkan 에디터·게임이 기본 기능(HDRI 하늘, 레이 효과, 스크린샷)을 그대로 하는가 → Task 2.

---

### Task 1: 기본값 Vulkan, GL Deprecated 표시, GL 명시

**Files:** `Engine/Framework/Engine.{h,cpp}`(`ResolveRHIBackend` 97-122, `rhiBackend_` 기본값, Init/Start 폴백 180-213·427-460), `Engine/Developer/FDeveloperSettings.{h,cpp}`, `Engine/Core/FFeatureLifecycle.{h,cpp}`, `Engine/Editor/DeveloperSettingsPanel.cpp`(RHI 선택지 표시), `Test/main.cpp`(`--rhi-selection-selftest`, GL 전용 분기 8046-8115의 GL 강제), `Test/*.ps1` 중 GL 기준 실행, `README.md`, `CLAUDE.md`, `docs/rendering/vulkan-notes.md`

- [ ] **Step 1: `--rhi-selection-selftest` 기대값 갱신·추가:** 인자 없음 → Vulkan, `--rhi=gl` → OpenGL + Deprecated 경고 1회, INI `RHI=OpenGL` → OpenGL + 경고, INI 값 없음 → Vulkan, 잘못된 값 → 경고 + Vulkan, 진단 인자 `--vulkan-force-unavailable`(테스트용, 새로 추가) → GL 폴백 + 경고.
- [ ] **Step 2: 실패 확인 후 구현**(R3·R4). Game의 즉시 throw를 R3로 바꾼다.
- [ ] **Step 3: GL 명시.** `Test/main.cpp`의 GL 전용 분기는 엔진 해석 전에 GL을 강제한다(argv에서 `--rhi`를 지우는 현재 동작과 무관하게). `Test/*.ps1`에서 GL 기준·GL 게이트 실행에 `--rhi=gl`이 빠진 곳을 모두 채운다(`grep`으로 목록을 보고서에 남긴다).
- [ ] **Step 4: 확인.** 직렬 빌드, `--rhi-selection-selftest`, 실제 GL 게이트 5개(로그에 GL 선택 줄), `RunVulkanSmoke.ps1` 전체, standalone, ScriptPackaging. 인자 없이 Editor를 띄운 캡처 한 장(`--capture`)과 `--vulkan-force-unavailable` Editor·Game 로그·캡처.
- [ ] **Step 5: 문서**(CLAUDE.md 백엔드 문단·README 실행법·vulkan-notes V8 절). 보고서.

### Task 2: `ENGINE_WITH_GL` 격리

**Files:** `OpenglViewer.props`, 6개 프로젝트·필터 파일, 조사 문서 1(a)~(f)의 GL 전용·섞인 파일(`Engine/RHI/OpenGL/*`, `Engine/RHI/RHIDeviceFactory.cpp`, GL 레이 백엔드, `Engine/Framework/{Engine,FEngineLoop}.cpp`, `Engine/Editor/{FUIApplication,EditorEngine}.cpp`, `Engine/Editor/UI/FEditorPanels.cpp`, `Engine/Render/{FRenderTarget,FSceneRenderer,URayEffectsReconstruction,FTextureSamplingPolicy,USkyHDRI}.cpp`, `Engine/Framework/GameEngine.cpp`, 교육용 렌더러, `Engine/Developer/FDeveloperWorldRenderRoute.cpp`, `FRenderShowFlag.h`), 새 `Engine/Render/OpenGL/` 폴더

- [ ] **Step 1: 스위치 추가**(R1). 기본 빌드 결과가 바뀌지 않음을 직렬 빌드로 확인.
- [ ] **Step 2: GL 전용 파일 이동·전체 감싸기**(R6), 섞인 파일 정리. Vulkan 경로가 GL 코드(예: `USkyHDRI`의 직접 gl 호출, `FTextureSamplingPolicy`의 `glGetFloatv`)에 기대고 있으면 RHI 경로로 옮긴다.
- [ ] **Step 3: 끈 빌드 확인.** `MSBuild Engine.vcxproj` 및 `Template/Template.vcxproj`(Editor·Game) `/p:EngineWithGL=false` 종료 0. 결과 exe `dumpbin /dependents`에 `glew32.dll`·`opengl32.dll` 없음. 끈 Editor·Game을 Vulkan으로 띄워 `--capture` 캡처(RT on 장면 포함), `--rhi=gl` 요청 시 "GL not built" 이유를 남기고 Vulkan으로 진행하거나 종료하는 동작을 로그로 남긴다(R3와 같은 규칙: 요청을 존중할 수 없으면 경고 후 Vulkan).
- [ ] **Step 4: 켠 빌드 전체 확인.** 직렬 빌드, `RunVulkanSmoke.ps1` 전체, 실제 GL 게이트 5개, standalone 47, ScriptPackaging(토폴로지 변경 후 필수).
- [ ] **Step 5: 문서**(CLAUDE.md 빌드 절에 `EngineWithGL`, vulkan-notes, README). 보고서.

## 묶음·병렬

- 묶음 A = Task 1, 묶음 B = Task 2. `Engine.cpp`·`Test/main.cpp`를 같이 고치므로 순서대로 한다. 정식 검수는 묶음 끝마다(Neon). PR 없음.
