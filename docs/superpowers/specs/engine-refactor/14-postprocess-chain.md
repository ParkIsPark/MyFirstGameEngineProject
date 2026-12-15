# 계획 9: GPU 포스트프로세스 패스 체인 (언리얼 PostProcessing 방식)

Status: **Implemented**. The post-processing chain and volumes are implemented. The plan below is historical; see [00-index.md](00-index.md) and the audit for current scope and outstanding verification.

출처: 고컴그 C13·C14 공부 중 사용자 요청(2026-12-12): "우리 쪽도 포스트 프로세스 계획에 대해서, 이것처럼 postpass를 바꾸는 계획(언리얼처럼, 포스트 프로세스 볼륨의 속성이나 필터에 따라서 화면 픽셀을 gpu 병렬처리하는거) 넣어줄 수 있어?". 강의 근거: `ACG_C13_Image Processing with Shader.pdf` p.7–8(풀스크린 쿼드 + 프래그먼트 셰이더 = 픽셀마다 커널), p.16–21(이웃 텍셀 읽기), p.22–27(네거티브·가우시안·박스 필터), p.33–34(리드백 없이 화면에 바로), `ACG_C14_ImageProcessingII.pdf` p.3–7(히스토그램), p.8–9(점 연산), p.14–18(지역 연산: 저역·메디안·고역, Sobel·Laplacian), p.23(큰 커널은 FFT), `ACG_C14-2_FBO.pdf` p.2–16(텍스처에 그리기 = 패스 출력을 다음 패스 입력으로).

이 계획은 [05-render-features.md](05-render-features.md)의 "포스트프로세스 볼륨" 결정(2026-12-03, 볼륨이 설정값을 섞어 뷰 단위로 넘김)에 **그 값을 실제로 쓰는 GPU 패스 체인**을 더한다. 볼륨 쪽 결정은 그대로 두고 여기서 참조한다.


**세부 설계 원칙(사용자 지시, 2026-12-12 "세부적인 내용은 언리얼을 참고하라하고")**: 이 문서에 적지 않은 세부(패스 순서·입출력 크기·셰이더 식·설정 항목 이름과 기본값·볼륨 blend 방식·히스토그램 구간·FXAA 품질 값 등)는 아래 "언리얼 참고 위치"의 코드를 읽고 그대로 따른다. 이 문서의 값과 언리얼이 다르면 언리얼을 따르고, 이 문서를 그에 맞게 고친다. 축소(머티리얼 그래프 대신 내장 필터, 모바일·DOF·TSR 제외)만 우리 판단이다.

## 지금 상태

- 디퍼드 그래프 끝: `Composite`(HDR `SceneColorHDR`에 합성) → `Present`(`Engine/Render/FSceneRenderer.cpp` `AddPresentPass`). 포워드 그래프는 `Present`만.
- `Present`는 풀스크린 셰이더 하나(`Engine/Render/Shaders/HybridPresentationShaders.h` `PresentationFragment`, Vulkan은 `FPresentShader`)에서 `exp2(uExposureEV)` 노출 → `acesFitted` 톤매핑 → `linearToSRGB`를 한 번에 한다. 노출 값은 `FRenderQuality::exposureEV`(CVar·Render Settings 슬라이더, `Engine/Editor/EditorEngine.cpp`의 "Exposure EV").
- `Engine/Core/UPostProcessFilter.cpp`는 노출·대비·채도·감마·비네트를 **CPU 픽셀 for 루프**로 하는 교육용 소프트웨어 경로(`UScene::outputImage`)다. 하드웨어 렌더러는 쓰지 않는다.
- 즉 "효과마다 패스 하나, 패스 출력이 다음 패스 입력"인 체인이 없고, 이웃을 보는 효과(블러·블룸·엣지·FXAA)가 하나도 없다.

## 목표 구조

언리얼 `Engine/Source/Runtime/Renderer/Private/PostProcess/PostProcessing.cpp:514`의 `enum class EPass`(MotionBlur → PostProcessMaterialBeforeBloom → Tonemap → FXAA/SMAA → PostProcessMaterialAfterTonemapping → 시각화들)와 `PassSequence`를 축소해 따른다.

```
SceneColorHDR
  ├─ [Histogram → EyeAdaptation]    (노출·필터 적용 전 원본 HDR 측광 → 이번 프레임의 노출 배율)
  → [BeforeTonemap 필터들]         (첫 HDR 필터가 노출 적용, 블룸이 켜지면 마지막 점 연산까지 완료)
  ├→ [Bloom 만들기]                (필터 결과에서 추출 → 다운샘플 → 분리형 가우시안 → 업샘플 합)
  └→ Tonemap                       (한 패스: 남은 노출·점 연산 → 블룸 → 비네트 → 대비·채도 → ACES → 점 연산)
  → FXAA                           (엣지 검출 + 엣지 방향 블러)
  → [AfterTonemap 이웃 필터들]      (LDR, 사용자 필터 슬롯 2, 이웃을 보는 필터만 패스)
  ⇒ 마지막으로 켜진 패스가 출력 타깃에 직접 씀(sRGB 인코딩 포함, 별도 Present 패스 없음)
```

- 패스 하나 = 픽셀마다 커널 하나(C13 p.8). 입력·출력은 RDG 텍스처이고, 출력 텍스처가 다음 패스 입력이 된다(C14-2 FBO 체인, 언리얼에서는 RDG 텍스처가 이 역할).
- 중간 텍스처는 RDG 임시 텍스처로 만들고 그래프가 수명·재사용(핑퐁)을 맡는다. 패스 사이 레이아웃 전환은 이미 있는 RDG `Compile()` 배리어 경로(GL no-op, Vulkan sync2)를 그대로 쓴다.
- **패스를 끊는 기준(2026-12-12, 언리얼 구조 확인)**: 자기 픽셀 값만 보는 연산(점 연산)은 Tonemap 패스 하나에 몰아넣고, 다른 픽셀의 *이번 패스 결과*가 필요한 곳에서만 패스를 끊는다. 한 패스 안의 프래그먼트는 동시에 돌아 옆 픽셀의 결과를 읽을 수 없기 때문이다. 끊는 곳: 화면 전체 평균이 필요한 노출(히스토그램), 줄인 텍스처가 필요한 블룸, 톤매핑이 끝난 이웃이 필요한 FXAA, 이웃을 보는 필터, 가우시안의 가로/세로. 언리얼 근거: `PostProcessing.cpp`의 `AddHistogramPass`(1428) → `AddHistogramEyeAdaptationPass`(1473) → `AddGaussianBloomPasses`(1586) → `AddCombineLUTPass`(1111) → `AddTonemapPass`(1651) → `AddFXAAPass`(1670), `AddPostProcessMaterialChain`(963 등). `Shaders/Private/PostProcessTonemap.usf`는 한 패스에서 블룸 텍스처를 더하고(47), 노출값을 읽고(24, `EyeAdaptationCommon.ush`), LUT 컬러 그레이딩·비네트(78)·그레인을 적용한다.
- 꺼진 효과는 **패스를 등록하지 않는다**(언리얼 `PassSequence.SetEnabled`). 기본 설정이면 Tonemap 한 패스만 등록되어 지금(Present 한 패스)과 비용이 같다.
- **Draw에서 조립되는 최상위 그래프에는 단계 하나로 들어간다**(언리얼과 같음). 언리얼 `FDeferredShadingSceneRenderer::Render`(`DeferredShadingRenderer.cpp:1724`)는 `RenderPrePass` → `RenderBasePass` → `RenderShadowDepthMaps` → `RenderLights` … → `AddPostProcessingPasses`(4329)처럼 **함수 하나 = 단계 하나**로 부르고, 각 함수가 안에서 필요한 패스를 여러 개 AddPass한다. 포스트프로세스도 `AddPostProcessingPasses` 한 번이고, 안의 `TOverridePassSequence<EPass> PassSequence(ViewFamilyOutput)`(`PostProcessing.cpp:637`, 출력 454)가 **마지막으로 켜진 패스의 출력을 뷰 패밀리 출력 타깃으로 바꿔 끼운다**. 즉 언리얼에는 따로 Present 패스가 없고 포스트프로세스의 끝이 곧 화면 출력이다.
- 우리도 같게: 지금 `AddPresentPass`(`FSceneRenderer.cpp`)를 **`AddPostProcessingPasses(graph, view, sceneColor, outputTarget)`로 바꾼다**. 디퍼드 그래프는 조명 단계의 끝(지금은 Composite, [계획 10](15-unreal-lighting-order.md) 뒤에는 RenderReflections와 반투명) 다음에, 포워드 그래프는 BasePass 다음에 이 함수 하나만 부르고, 효과별 패스 등록은 함수 안에서 한다. 출력 타깃은 PassSequence식으로 마지막 켜진 패스에 넘긴다(기본 설정이면 Tonemap 한 패스가 노출·ACES·sRGB까지 하고 출력 타깃에 바로 씀 = 지금 Present와 같은 일).

## 설정 (`FPostProcessSettings`, 볼륨이 섞는 값)

05의 1단계 `FPostProcessSettings`에 아래 항목을 둔다. 항목마다 `bOverride_*` 플래그(05의 제 판단)가 붙고, 볼륨 blend는 05 규칙 그대로다.

| 묶음 | 항목 | 기본값 | 쓰는 패스 |
|---|---|---|---|
| 노출 | `ExposureMethod`(Manual / AutoHistogram), `ExposureBiasEV`, `AutoExposureMinEV`·`MaxEV`, `SpeedUp`·`SpeedDown` | Manual, 0, -4, 16, 3, 1 | AutoExposure, Tonemap |
| 블룸 | `BloomIntensity`, `BloomThreshold`, `BloomSize` | 0(끔), 1.0, 1.0 | Bloom |
| 톤매핑 | `Contrast`, `Saturation`, `VignetteIntensity` | 1, 1, 0 | Tonemap |
| AA | `bFXAA` | false | FXAA |
| 필터 | `Filters[]` = `{ Type, Location(BeforeTonemap/AfterTonemap), Weight, Params }` | 비어 있음 | 필터 패스 |

- 지금 `FRenderQuality::exposureEV` CVar는 `ExposureBiasEV`의 프로젝트 기본값으로 옮긴다(Render Settings 슬라이더는 월드 기본 `FPostProcessSettings` 편집으로 바꿈).
- 필터 `Weight`는 볼륨 blend weight와 곱해져 원본과 섞는다: `out = mix(in, filtered, Weight)`. 그래서 볼륨 경계를 지날 때 필터도 부드럽게 들어오고 나간다.

## 필터 (언리얼 Post Process Material 자리)

언리얼은 머티리얼 그래프(`PostProcessMaterial.cpp`, Blendable Location)로 사용자 커널을 끼운다. 우리 엔진에는 머티리얼 그래프가 없으므로 **내장 필터 셰이더 목록**(`EPostProcessFilter`)으로 같은 자리를 채운다.

| Type | 커널 | 종류 | 강의 |
|---|---|---|---|
| `Negative` | `out = 1 - in` | 점 연산 | C13 p.22 |
| `Grayscale` | `out = dot(in, (0.2126, 0.7152, 0.0722))` | 점 연산 | C14 p.8 |
| `Threshold` | `out = luma >= t ? 1 : 0` | 점 연산 | C14 p.9, p.28 |
| `Posterize` | `out = floor(in * n) / n` (툰 느낌) | 점 연산 | C13 p.5 |
| `BoxBlur` | 3×3 `[1 1 1]/9` | 지역 연산(저역) | C13 p.27, C14 p.15 |
| `GaussianBlur` | 분리형 1D 가중치, 반경 `Params.radius` | 지역 연산(저역) | C13 p.23–25 |
| `Median` | 3×3 중앙값 | 지역 연산 | C14 p.16 |
| `Sharpen` | `[-1 -1 -1; -1 9 -1; -1 -1 -1]` | 지역 연산(원본+고역) | C14 p.18 |
| `SobelEdge` | `sqrt(Gx² + Gy²)` | 지역 연산(고역) | C14 p.18, p.31 |
| `Emboss` | 방향 미분 + 0.5 | 지역 연산 | C13 p.24 |

- 이웃 읽기는 `vec2 d = 1.0 / textureSize(...)`로 오프셋을 만든다(C13 p.19–21). `textureOffset`은 상수 오프셋만 되므로(C13 p.18) 반경이 바뀌는 가우시안에는 쓰지 않는다.
- 가우시안은 가로 패스 + 세로 패스 두 번으로 나눈다(N×N 대신 2N 샘플, C13 p.25의 메모리 일관성 질문에 대한 답). 블룸 블러와 같은 셰이더를 쓴다(언리얼 `PostProcessWeightedSampleSum.cpp`).
- **점 연산 필터(Negative·Grayscale·Threshold·Posterize)는 기본적으로 Tonemap 셰이더 안에서 순서대로 적용한다.** 이웃을 보는 필터(Box·Gaussian·Median·Sharpen·Sobel·Emboss)는 자기 패스를 갖는다. 두 종류가 섞인 목록의 실행 순서와 긴 목록의 예외는 아래 P3 구현 결정을 따른다.
- 같은 `Location`의 필터는 배열 순서대로 이어 붙인다. 나중에 머티리얼 그래프가 생기면 이 목록을 "엔진 내장 블렌더블"로 남기고 사용자 머티리얼을 같은 자리에 끼운다.

## 패스별 메모

1. **Bloom**: `BloomThreshold` 이상만 남기는 추출 → 1/2, 1/4, 1/8, 1/16 다운샘플 → 각 단계 분리형 가우시안 → 작은 것부터 업샘플하며 더해 블룸 텍스처를 만든다. SceneColor에 `BloomIntensity`로 **더하는 일은 Tonemap 패스가 한다**(언리얼과 같음, 패스 하나 절약). FFT 블룸(C14 p.23, 언리얼 `PostProcessFFTBloom.cpp`)은 이후 후보로만 둔다.
2. **AutoExposure**: 원본 HDR의 로그 휘도 히스토그램 64칸에서 상하위 10%씩을 빼고 평균을 구한다. 이전 프레임에서 목표 EV까지 `SpeedUp/SpeedDown`으로 선형 이동한 뒤 지수적으로 접근한다. 1×1 노출 텍스처는 06의 외부 리소스 경로(`RegisterExternalTexture`/`QueueTextureExtraction`)로 유지한다. CPU 리드백은 없다.
3. **Tonemap**: 앞선 패스에서 적용하지 않은 노출 → 남은 BeforeTonemap 점 연산 필터 → 블룸 더하기 → 비네트 → AP1 대비·채도 → ACES → AfterTonemap 점 연산 필터. 비네트는 언리얼의 화면비 보정 cos⁴ 법칙을 따르며 `VignetteIntensity`가 세기를 정한다. 기존 월드의 `VignetteRadius`는 호환용으로 보존하되 이 방식에서는 사용하지 않는다. 출력은 LDR 선형이며 sRGB 인코딩은 마지막 패스가 맡는다. `uDepthView` 진단 모드는 Tonemap을 건너뛴다.
4. **FXAA**: FXAA 3.11 콘솔판의 임계값으로 sRGB 휘도 대비를 검사한다. 엣지 방향의 색을 선형 LDR에서 섞는다.
5. **최종 출력**: 별도 패스가 아니다. 마지막으로 켜진 패스(FXAA나 이웃 필터가 꺼져 있으면 Tonemap)가 `linearToSRGB`까지 하고 출력 타깃(백버퍼/뷰포트)에 쓴다(언리얼 `PassSequence.AcceptOverrideIfLastPass`, `PostProcessing.cpp:760`).

## 렌더 스레드·RHI

- 렌더러는 볼륨 액터를 보지 않는다. 게임 스레드가 섞은 `FPostProcessSettings`를 뷰 패키지(`FSceneView`)에 값 복사로 싣는다(05·03 R7.5 규칙).
- 이미지 커널은 **풀스크린 프래그먼트 패스**로 만든다(C13 구조, Vulkan dynamic rendering + GL Deprecated 경로 둘 다 동작). 히스토그램만 컴퓨트이고, 컴퓨트 표면이 Vulkan에만 있으므로(V6) GL에서는 AutoExposure를 등록하지 않고 Manual로 취급한다(진단 경고 1회).
- 셰이더는 `Shaders/Vulkan/PostProcess*.glsl`, GL은 `HybridPresentationShaders.h` 옆에 같은 이름의 문자열. 퍼뮤테이션은 필터 Type별 셰이더 하나(분기 대신), 파라미터는 푸시 상수.
- 패스 이름은 그래프 덤프에 `PostProcess.Bloom.Down2` 식으로 남겨, 언리얼 `VisualizePostProcessStack`처럼 어떤 패스가 켜졌는지 볼 수 있게 한다.

## 언리얼 참고 위치 (UE 5.9 소스, `C:\Users\kk409\Documents\Unreal_SourceCode\UnrealEngine`, UE5.sln 안에서 읽기, 빌드 금지)

| 우리 항목 | 언리얼 코드 | 셰이더 |
|---|---|---|
| 패스 순서·켜고 끄기·마지막 패스 출력 바꿔 끼우기 (`AddPostProcessingPasses`) | `Engine/Source/Runtime/Renderer/Private/PostProcess/PostProcessing.cpp` (`enum class EPass` 514, `PassSequence`) | |
| 풀스크린 패스 도우미 | `Engine/Source/Runtime/Renderer/Public/ScreenPass.h` (`AddDrawScreenPass`, `FScreenPassTexture`) | |
| `FPostProcessSettings` 항목·`bOverride_*` | `Engine/Source/Runtime/Engine/Classes/Engine/Scene.h` 715 (`bOverride_BloomIntensity` 824 등) | |
| 볼륨 액터 | `Engine/Source/Runtime/Engine/Classes/Engine/PostProcessVolume.h` 22 | |
| 볼륨 찾기·우선순위·blend radius | `Engine/Source/Runtime/Engine/Private/World.cpp` 10713 `DoPostProcessVolume` | |
| 설정 섞기 | `Engine/Source/Runtime/Engine/Private/SceneView.cpp` 1676 `OverridePostProcessSettings`, 2087 `StartFinalPostprocessSettings` | |
| Bloom 추출·다운샘플 | `PostProcess/PostProcessBloomSetup.cpp`, `PostProcess/PostProcessDownsample.cpp` | `Shaders/Private/PostProcessBloom.usf`, `PostProcessDownsample.usf` |
| 분리형 가우시안(블룸·필터 공용) | `PostProcess/PostProcessWeightedSampleSum.cpp` | `Shaders/Private/FilterPixelShader.usf` |
| 히스토그램·눈 적응 | `PostProcess/PostProcessHistogram.cpp`, `PostProcess/PostProcessEyeAdaptation.cpp` | `PostProcessHistogram.usf`, `PostProcessHistogramReduce.usf`, `PostProcessEyeAdaptation.usf` |
| 톤매핑(대비·채도·비네트 포함) | `PostProcess/PostProcessTonemap.cpp`, `PostProcess/PostProcessCombineLUTs.cpp` | `PostProcessTonemap.usf`, `PostProcessCombineLUTs.usf` |
| FXAA | `PostProcess/PostProcessAA.cpp` | `FXAAShader.usf`, `Fxaa3_11.ush` |
| 사용자 필터 자리(Blendable Location) | `PostProcess/PostProcessMaterial.cpp` | `PostProcessMaterialShaders.usf` |

- 언리얼 톤매퍼는 대비·채도·화이트밸런스 등을 3D LUT(`CombineLUTs`)로 먼저 굽고 Tonemap에서 LUT를 샘플한다. 우리도 P2에서 이 구조를 따를지(LUT 굽기 패스 추가) 셰이더 안에서 직접 계산할지는 P2 시작 때 언리얼 코드를 읽고 정한다(원칙상 기본은 언리얼 구조).
- 우리 필터 목록의 커널 식(C13·C14)은 언리얼에 1:1 대응이 없으므로 이 문서 표가 기준이다. 넣는 자리와 섞는 방식만 `PostProcessMaterial.cpp`의 Blendable Location·weight를 따른다.

## 단계 (각 단계 따로 빌드·확인)

| 단계 | 내용 | 확인 |
|---|---|---|
| P1 | `AddPresentPass` → `AddPostProcessingPasses` 교체(PassSequence 골격, Tonemap 한 패스가 지금 Present 일을 그대로) | 기본 설정에서 지금과 같은 화면(GL 바이트 동일, Vulkan 기존 비교 기준) |
| P2 | `FPostProcessSettings` 월드 기본값(05 1단계) + `exposureEV` 이전 + Tonemap에 대비·채도·비네트 | 값 바꾸면 화면 반영(스크린샷), 기본값이면 P1과 같음 |
| P3 | 필터 목록(점 연산 4개 → 지역 연산 6개), BeforeTonemap/AfterTonemap 자리 | 필터별 스크린샷, 꺼진 필터는 패스 미등록(그래프 덤프) |
| P4 | Bloom(분리형 가우시안 공유) | 밝은 광원 주변 번짐, `BloomIntensity=0`이면 패스 미등록 |
| P5 | AutoExposure(히스토그램 컴퓨트 + 히스토리) | 어두운 방 ↔ 밝은 밖 이동 시 노출이 Speed대로 따라감, GL은 Manual |
| P6 | FXAA | 사선 엣지 계단 감소 비교 |
| P7 | `APostProcessVolume` + `UPostProcessComponent`(05 2단계), 필터 프리셋은 `Settings`의 블렌더블 배열(언리얼 `WeightedBlendables`, `Scene.h:2579`)로 끼움 | 볼륨 경계에서 blend radius만큼 값·필터 Weight가 부드럽게 바뀜, 겹치면 priority 높은 쪽 |

- 순서 제안: P1·P2는 05 1단계와 함께, P7은 05 2단계와 함께. P3(필터)를 블룸보다 먼저 두는 이유는 C13 숙제 범위(필터 3개 이상)와 바로 이어지기 때문이다.
- 지켜야 할 계약: RT off 계약은 영향 없음(포스트프로세스는 레이 백엔드를 건드리지 않음). 기본 설정의 화면 불변(P1). Developer Settings는 에디터 전용 유지.

## 범위 밖 (이후 후보)

- 머티리얼 그래프 기반 사용자 포스트프로세스 머티리얼
- FFT 블룸, 피사계 심도, 모션 블러, TAA/TSR, 로컬 노출
- `UPostProcessFilter`(CPU 소프트웨어 경로)는 교육용으로 그대로 둔다(제 판단, 지우라고 하면 지움)

### P2 구현에서 정한 것

대비와 채도는 LUT 생성 패스 없이 Tonemap에서 직접 계산한다. 두 값만 사용하므로 LUT 자원과 추가 패스를 피하고, 기본값에서는 색공간 변환을 건너뛰어 기존 출력을 보존한다. Unreal `PostProcessCombineLUTs.usf:97-98,403,412`의 채도와 0.18 기준 대비를 필름 곡선 전에 적용한다. 선형 sRGB와 AP1은 `ACESCommon.ush:31-42,67-80,112-124`의 행렬과 D65/D60 색 적응을 사용해 변환한다. Unreal은 `PostProcessTonemap.usf:190,545`에서 LUT를 샘플한다.

### P3 구현에서 정한 것

- `BeforeTonemap` 필터의 첫 입력은 **노출을 적용한 HDR 장면색**이다. 점 연산과 이웃 연산 모두 이 색에서 시작해 배열 순서대로 직전 필터의 출력을 받는다. 블룸 합성, 비네트, AP1 색 보정과 ACES는 모든 `BeforeTonemap` 필터가 끝난 뒤에 적용한다.
- 노출은 한 번만 적용한다. HDR 필터 패스가 있으면 첫 패스가 입력을 읽을 때 적용하고 Tonemap은 노출 배율을 1로 둔다. 가우시안 세로 패스에서 원본과 섞을 때도 원본에 같은 노출과 선행 점 연산을 적용한다. 별도 HDR 패스가 없으면 Tonemap에서 노출을 적용한 직후 점 연산을 실행한다.
- 이웃 필터 앞의 `BeforeTonemap` 점 연산은 활성 항목이 8개 이하면 이웃 샘플마다 실행한다. 9개 이상이면 `PostProcess.Filter.Points` 패스에서 픽셀당 한 번 계산해 이웃 패스에 넘긴다. `AfterTonemap` 점 연산은 ACES 이후 Tonemap 또는 직전 이웃 패스의 출력에 적용한다.
- 가우시안 반경은 언리얼의 기본 SM5 설정(`r.Filter.LoopMode=0`, 최대 샘플 수 32)에 맞춰 0.00001~31로 제한한다. 근거는 `PostProcessWeightedSampleSum.cpp`의 `GetSampleCountMax`와 `GetClampedKernelRadius`다.

### P4~P6 구현에서 정한 것

- 자동 노출은 필터와 노출을 적용하기 전의 원본 HDR을 측광한다. 첫 HDR 필터에 이번 프레임의 노출 배율이 필요하므로 측광을 먼저 끝낸다. 필터를 바꿔도 측광 입력은 그대로다.
- 블룸은 모든 `BeforeTonemap` 필터를 거친 색에서 추출한다. 블룸이 켜졌을 때 필터 목록 끝에 남은 점 연산은 `PostProcess.Filter.Points`에서 처리한다. 블룸과 Tonemap이 이 결과를 공유하고 노출을 다시 적용하지 않는다. HDR 필터가 없으면 Bloom Setup과 Tonemap이 원본을 읽으며 각각 같은 배율을 한 번씩 적용한다.
- 블룸은 4개 해상도를 쓰고 색 가중치는 언리얼의 전체 단계 수인 6으로 나눈다. Tonemap에서 합성할 때 `BloomIntensity`를 곱한다.
- 자동 노출의 목표 EV만 설정 범위로 제한한다. 현재 EV와 목표 EV의 차이가 1.5스톱을 넘으면 일정한 속도로 이동한다. 그 안에서는 언리얼의 1/60초 기준 기울기 보정을 적용해 지수적으로 접근한다. 범위가 바뀌어도 이전 값에서 이어서 이동한다. 최솟값과 최댓값이 같으면 해당 EV를 즉시 사용한다.
- FXAA는 엣지 판정과 넓은 샘플의 휘도 범위 검사에만 sRGB 값을 사용한다. 중간 결과는 선형으로 유지하며 최종 출력 패스가 sRGB로 변환한다.
