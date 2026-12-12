# 계획 10: 라이팅을 언리얼 순서로 (Composite 없애고 SceneColor에 바로 쌓기)

상태: **계획만**. 사용자가 "시작"이라고 하기 전에는 구현하지 않는다. 결정 기록은 [00-index.md](00-index.md)의 2026-12-12 "계획 10" 줄. 세부는 계획 9와 같은 원칙으로 **언리얼 코드를 읽고 따른다**(문서에 없는 세부, 문서와 언리얼이 다르면 언리얼).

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

## 바꾸는 구조

```
Draw → BuildDeferredPhongGraph
  ShadowDepth → DepthPrePass → BasePass
  → RenderDiffuseIndirect   : 환경광 또는 RT GI(+디노이즈) → SceneColorHDR에 씀(첫 기록이라 Clear+Store, 이후 단계는 Load+가산)
  → RenderLights            : 라이트마다 [그림자 마스크: 섀도 맵 투영 또는 RT 그림자(+디노이즈)] → 라이트 패스가 마스크 읽고 SceneColorHDR에 가산
  → RenderReflections       : RT 반사(광학 기여, +디노이즈) → SceneColorHDR에 블렌드
  → Emissive                : BasePass에서 SceneColor에 바로 쓰는 것으로 옮김(언리얼 BasePass가 emissive·정적 조명을 SceneColor에 씀) 또는 RenderLights 앞 가산
  → AddPostProcessingPasses : 계획 9
```

- `RasterLighting`의 `LightingDirect`(그림자 없는 직접광) 중간 텍스처와 `Composite` 패스·셰이더가 없어진다.
- `RayEffects` 한 덩어리는 쓰임새별로 나뉜다: 그림자 마스크는 `RenderLights` 안, GI는 `RenderDiffuseIndirect` 안, 반사는 `RenderReflections` 안. 레이 백엔드·`FRaySceneCache`·시간 누적(`URayEffectsReconstruction`)은 재사용하고, 호출 위치만 단계별로 옮긴다.
- 반사의 `optical.a` 곱(지금 Composite 42줄)은 고정 블렌드로 바꾼다: `SceneColor = SceneColor * a + rgb` → 블렌드 `src=One, dst=SrcAlpha`(셰이더가 `vec4(optical.rgb, optical.a)` 출력). 언리얼 반사 합성 식과 다르면 언리얼을 따른다.
- 라이트가 여러 개면 라이트마다 마스크 + 라이트 패스(언리얼과 같음). 지금 그림자는 첫 PointLight 하나뿐이므로(8묶음 판단) 그 라이트만 마스크가 있고 나머지는 마스크 없이 가산.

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
