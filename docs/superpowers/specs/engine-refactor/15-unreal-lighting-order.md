# 계획 10: 라이팅을 언리얼 순서로 (Composite 없애고 SceneColor에 바로 쌓기)

상태: **구현 완료(2026-12-12, `refactor/batch2` L1 94d840e·265611a, L2 7543f56, L3 48d025d·d707a51)**. 아래 "구현에서 정한 것" 절이 실제 구조다. 결정 기록은 [00-index.md](00-index.md)의 2026-12-12 "계획 10" 줄. 세부는 계획 9와 같은 원칙으로 **언리얼 코드를 읽고 따른다**(문서에 없는 세부, 문서와 언리얼이 다르면 언리얼).

Current EditorGrid ruling (2026-12-15): keep the separate grid pass before `AddPostProcessingPasses`, as implemented in both renderer branches and specified by plans 10 and 9 for image stability. It writes HDR scene color, which subsequent post effects process. The earlier EditorPrimitive ownership text below is historical.
The pass reads scene depth and blends into `SceneColorHDR`; exposure, tonemapping and enabled filters operate on the combined result.

출처: 고컴그 C13·C14 공부 중 사용자(2026-12-12): "언리얼도 우리처럼 RasterLighting → (RayEffects) → Composite 해서 지연 렌더링하니? 그게 아니면 우리도 RenderLights → (반사·스카이·반투명·포그 …) → AddPostProcessingPasses(그 안에 포스트 프로세스..)로 간소화해놓는게 나을 것 같은데".

## 지금 (`Engine/Render/FSceneRenderer.cpp` `BuildDeferredPhongGraph`)

```
ShadowDepth → DepthPrePass → BasePass(GBuffer 8장)
  → RasterLighting  : LightingAmbient, LightingDirect(그림자 없는 직접광) 를 **따로** 씀
  → RayEffects      : RT 그림자·GI·반사(광학 기여) + 시간 누적·디노이즈
  → Composite       : SceneColorHDR = emissive + optical.a·(ambient 또는 GI + 선택된 direct) + optical.rgb
  → Present
```

Composite가 따로 있는 이유: 조명을 **먼저** 계산하고 RT 그림자를 **나중에** 구하기 때문이다. 그래서 그림자 없는 직접광을 따로 들고 있다가, RT 결과가 나온 뒤 "그림자 적용한 직접광 + 환경광/GI"를 한 번 더 합쳐야 한다. 반사(광학 기여)도 `optical.a`로 곱해서 섞으므로 마지막에 모아서 계산한다(`Engine/Render/Shaders/HybridPresentationShaders.h` Composite 셰이더 40·42줄).

## 언리얼

`FDeferredShadingSceneRenderer::Render`(`Engine/Source/Runtime/Renderer/Private/DeferredShadingRenderer.cpp:1724`)의 단계:

```
RenderPrePass → RenderBasePass → RenderShadowDepthMaps
  → RenderDiffuseIndirectAndAmbientOcclusion   (GI·AO, SceneColor에 더함)
  → RenderLights                                (라이트마다: 그림자 마스크 먼저 → 라이트가 마스크 읽고 SceneColor에 더함)
  → RenderDeferredReflectionsAndSkyLighting     (반사·스카이라이트, SceneColor에 더함)
  → 반투명 · 포그 · 스카이
  → AddPostProcessingPasses
```

- **별도 Composite가 없다.** 단계마다 `SceneTextures.Color`에 가산 블렌드(`TStaticBlendState<CW_RGBA, BO_Add, BF_One, BF_One, ...>`)로 바로 쌓는다. 근거: `LightRendering.cpp` 2654·2660·3000, `IndirectLightRendering.cpp` 1019·1560·1776.
- **그림자는 라이트보다 먼저**: 라이트마다 `ScreenShadowMaskTexture`를 만든다. RT 그림자는 `RenderRayTracingShadows`(`LightRendering.cpp` 2190·2346), 섀도 맵은 `RenderDeferredShadowProjections`(2476·2480). 그다음 `RenderLight`(630, 인자 `ScreenShadowMaskTexture` 636)가 마스크를 읽어 그림자 적용된 빛을 SceneColor에 더한다. 그래서 "그림자 없는 직접광"을 따로 둘 필요가 없다.
- GI가 켜지면 스카이라이트 확산광을 GI가 맡는다(우리 10묶음 GI 이중 합산 수정과 같은 규칙).

## 바꾸는 구조 (확정 2026-12-12: 언리얼대로 4단계, 그림자만 안으로)

사용자 결정: "언리얼대로 4단계 유지(그림자만 안으로)로 가도록 하자". 조명은 최상위 단계 함수 4개로 두고, 그림자 마스크(섀도 맵 투영·RT 그림자)는 `RenderLights` **안의** 패스로 둔다. GI·반사를 `RenderLights` 안에 넣지 않는 이유: `RenderLights`는 라이트마다 도는 루프이고 GI·반사는 라이트 수와 무관하게 화면당 한 번이라서다(언리얼도 별도 단계 함수: `RenderDiffuseIndirectAndAmbientOcclusion`, `RenderDeferredReflectionsAndSkyLighting`). 조명 4단계를 감싸는 `RenderLighting()` 같은 래퍼는 두지 않는다.

### 목표 그래프 (계획 7·9·10 반영, 디퍼드)

최상위 줄 = Draw(`BuildDeferredPhongGraph`)가 부르는 단계 함수, 들여쓴 줄 = 그 함수 안에서 `AddPass`하는 패스.

```
RenderShadowDepthMaps                       // 언리얼 RenderShadowDepthMaps
    ShadowDepth                             // 첫 PointLight 큐브 6면 (RT 그림자 쓰는 라이트는 건너뜀), 계획 7 테셀 변형
RenderPrePass
    DepthPrePass                            // 계획 7 테셀 변형
RenderBasePass
    BasePass                                // GBuffer 8장 + emissive를 SceneColorHDR에 첫 기록(Clear+Store)
RenderDiffuseIndirect                       // 언리얼 RenderDiffuseIndirectAndAmbientOcclusion
    RT off: EnvironmentAmbient              // 환경광 → SceneColor 가산
    RT on : RayGI → GIDenoise → GIApply     // GI가 환경 확산광을 대신(10묶음 규칙)
RenderLights                                // 언리얼 RenderLights
    라이트마다:
      ShadowMask                            // RT off: 섀도 맵 투영 / RT on + RT 그림자: RayShadow → ShadowDenoise / 그림자 없는 라이트: 생략
      LightPass                             // 마스크 읽고 Phong 직접광 → SceneColor 가산(BO_Add, One, One)
RenderReflections                           // 언리얼 RenderDeferredReflectionsAndSkyLighting, RT on일 때만
    RayReflection → ReflectionDenoise → ReflectionApply   // SceneColor = SceneColor·a + rgb
RenderTranslucency                          // 계획 7 ④ 포워드 반투명, 뒤→앞, 깊이 테스트만
AddPostProcessingPasses                     // 계획 9, 지금 Present 자리
    [이웃 필터] · Histogram → EyeAdaptation · Bloom · Tonemap · FXAA · [이웃 필터]
    에디터 그리드·선택 외곽선 등 에디터 프리미티브(언리얼 EPass::EditorPrimitive처럼 PostProcessing 안)
    마지막 켜진 패스가 sRGB까지 하고 출력 타깃에 씀
```

- 없어지는 것: `RasterLighting`의 `LightingDirect`(그림자 없는 직접광) 중간 텍스처, `RayEffects` 한 덩어리 패스, `Composite` 패스·셰이더, 별도 `Present` 패스(계획 9).
- `RayEffects`는 쓰임새별로 나뉜다: RT 그림자는 `RenderLights` 안 `ShadowMask`, GI는 `RenderDiffuseIndirect` 안, 반사는 `RenderReflections` 안. 레이 백엔드·`FRaySceneCache`·시간 누적(`URayEffectsReconstruction`)은 재사용하고 호출 위치만 옮긴다. 장면 업로드(BVH 등)는 첫 레이 패스 앞에서 프레임당 한 번.
- 반사의 `optical.a` 곱(지금 Composite 42줄)은 고정 블렌드로: 셰이더가 `vec4(optical.rgb, optical.a)`를 내고 블렌드 `src=One, dst=SrcAlpha`. 언리얼 반사 합성 식과 다르면 언리얼을 따른다.
- 라이트가 여러 개면 라이트마다 `ShadowMask` + `LightPass`(언리얼과 같음). 지금 그림자는 첫 PointLight 하나뿐이므로(8묶음 판단) 그 라이트만 마스크가 있고 나머지는 마스크 없이 가산.
- 에디터 그리드를 PostProcessing 안으로 옮기는 것은 사용자 확정(2026-12-12 "ㅇㅇ 맞음")이다. 언리얼 구조(EPass의 `EditorPrimitive`·`SelectionOutline`, `PostProcessing.cpp:514` 목록)를 따른 것이다. 지금 위치(조명 뒤·Present 앞)와 결과가 같은지 L1에서 확인한다.
- 포워드 그래프(Flat·Gouraud)는 `RenderShadowDepthMaps → ForwardBasePass → RenderTranslucency → AddPostProcessingPasses`로, 조명 단계 함수가 없다(정점 단계에서 색이 정해짐, RT 못 켬).

## 구현에서 정한 것 (2026-12-12)

언리얼과 구조가 다른 네 곳. 모두 지금 엔진의 레이 백엔드(한 번의 디스패치로 그림자·GI·반사를 함께 구함)를 그대로 쓰기 위해서다.

1. **레이 작업은 프레임 앞에서 한 번.** 언리얼은 RT 그림자를 라이트마다, GI·반사를 각 단계 안에서 따로 쏜다. 우리는 BasePass 뒤 RayEffects 한 패스가 가시성(그림자)·GI·반사를 모두 만들고, 각 단계는 그 결과를 읽기만 한다.
2. **LightPass는 라이트를 한 패스에 모두 그린다.** 언리얼은 라이트마다 ShadowMask → LightPass를 반복한다. 우리 마스크는 RGBA16F/R8 한 장이고, 섀도 맵 모드에서는 uShadowLightIndex 라이트에만, RT 모드에서는 모든 라이트의 직접광 합에 곱한다(RT 가시성은 라이트들의 기여 가중 비율이라 라이트별로 나뉘지 않음). 라이트별 RT 마스크는 라이트마다 디스패치·히스토리가 필요해 하지 않았다.
3. **ShadowDepth는 BasePass 뒤.** RT 실패를 같은 프레임 안에서 섀도 맵으로 대신하려고, ShadowDepth·ShadowProjection을 RT 켬일 때도 항상 기록하고 실행 시점에 레이 마스크가 유효하면 건너뛴다. 대가는 풀에서 큐브·마스크 한 장씩.
4. **Emissive는 RenderDiffuseIndirect에서 쓴다.** 반사 단계는 블렌드 src=One, dst=SrcAlpha로 optical.rgb + optical.a·dst를 만들고, emissive가 optical.a에 곱해지지 않도록 보정해 옛 Composite 식 emissive + optical.a·(indirect + direct) + optical.rgb와 같게 맞췄다. 재구성(디노이즈)만 실패하면 반사는 유지한다.

RT 화면: 디노이즈 대상이 "가시성×빛"에서 "가시성"으로 바뀌어(언리얼 마스크 방식), 계획 전 기준 대비 결정적 RT 장면 12개가 평균 최대 0.15/255, 8 넘는 화소 최대 0.44%로 달라졌다(윤곽·명암 경계). 사용 판단으로 받아들였다. RT off 화면은 기준과 같다.

## 지켜야 할 계약

- **RT off 계약**: RT를 끄면 레이 백엔드를 초기화·할당·업로드·드로우·디스패치·동기화하지 않는다. 단계별로 나눠도 RT off면 그림자 마스크는 섀도 맵, GI 단계는 환경광, 반사 단계는 등록 안 함.
- 포워드(Flat·Gouraud)는 이 계획 대상이 아니다(RT 못 켬, 07 결정).
- RT off 화면은 지금과 같아야 한다(스크린샷 비교). RT on은 Composite 식과 가산 순서가 수학적으로 같은지 먼저 확인하고, 다르면 차이를 측정해 기준을 정한다.

## 단계

| 단계 | 내용 | 확인 |
|---|---|---|
| L1 | RT off 경로: RasterLighting이 섀도 맵을 읽어 그림자 적용 빛을 SceneColor에 바로 가산, 환경광 단계 분리, Composite 제거(RT off일 때) | RT off 화면 동일 |
| L2 | RT 그림자를 라이트 앞 마스크로(`RenderLights` 안), 디노이즈도 마스크 단위 | RT 그림자 화면 비교 |
| L3 | RT GI를 `RenderDiffuseIndirect`로, RT 반사를 `RenderReflections`로, Composite 완전 제거 | RT on 화면 비교, 그래프 덤프에 Composite 없음 |

- 계획 9(포스트프로세스)와 독립이다. 둘 다 끝나면 그래프가 언리얼 단계와 1:1로 읽힌다.
- 언리얼 참고 위치: `DeferredShadingRenderer.cpp`(1724 `Render`, 단계 호출 순서), `LightRendering.cpp`(630 `RenderLight`, 1953~2490 라이트별 그림자 마스크, 2190·2346 RT 그림자), `IndirectLightRendering.cpp`(GI·반사 합성), `ShadowRendering.cpp`(`RenderDeferredShadowProjections`).
