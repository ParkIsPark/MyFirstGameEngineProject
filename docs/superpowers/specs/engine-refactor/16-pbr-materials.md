# 계획 11. PBR 재질

Status: **Implemented**. PBR materials and lighting are implemented; see the renderer guide for limits. The plan below is historical; see [00-index.md](00-index.md) and the audit for current scope and outstanding verification.
출처: 2026-12-08 초안(저장소 밖 `3-2/Advanced_Computer_Graphics/docs/2026-12-08-pbr-material-plan-draft.md`)을 고컴그 C15(Physically based rendering) 공부 중 사용자 결정(2026-12-12)으로 확정해 옮겼다. 사용자 지시: "강의 자료에 맞게 + 우리가 얘기한 내용에 맞게 계획 등록". 강의 식과 언리얼 관례가 다르면 **강의 식**을 따른다.

표기: **확정** = 사용자가 정함. **제 판단** = 제가 정한 기본값(바꾸라고 하면 바꿈). **제안** = 사용자 답을 기다림.

근거:
- 강의 `Course_material/Class 15 Physically based rendering (1).pdf`: Cook-Torrance p.11–22(D p.12–13, G p.15, F p.16–19, `I = F·D·G / 4(n·l)(n·v)` p.21), 재질 p.24–27(Lambert `BaseColor·cosθ/π`·AO p.26, Metallic이 F0를 정함·비금속 0.04 p.27), 텍스처 p.29(Albedo·AO·Micro Occlusion·Metallic·Roughness·Normal), 광원 p.30(점광원·방향광), 환경맵·IBL p.31–33(irradiance map, specular convolution map).
- 노션 영구 노트 "재질은 PBR 속성 한 벌만 저장하고 셰이딩 모드가 그 값을 Phong 인자나 BRDF 인자로 바꿔 쓴다"(2026-12-08).
- 스레드 "PBR 강의자료와 엔진 재질 구조 이해하기"의 결론(언리얼 `ShadingCommon.ush` `ComputeF0`·`ComputeDiffuseAlbedo`, `BRDF.ush` `D_Blinn` 근거).

---

## 1. 확정된 핵심 설계 (사용자)

| 항목 | 내용 | 상태 |
|---|---|---|
| 보류 해제 | PBR을 계획에 넣는다(2026-12-02 "미승인" → 2026-12-08 계획) | 확정 |
| 재질 데이터 | PBR 속성 **한 벌만** 저장, 강의 p.25–29의 재질 속성을 따른다(사용자 확정 2026-12-12): BaseColor(Albedo), Metallic, Roughness, Normal, AO, Micro Occlusion + 기존 Emissive. 여기에 **Specular**(비금속 F0 미세 조정, 강의 p.28 "can be overridden by specularLevel"·"Range in shader 0%~8%")를 더한다(사용자 2026-12-13 "ㅇㅇ 그렇게 바꿔보자") | 확정 |
| 셰이딩 모드 | Flat / Gouraud / Phong(Blinn-Phong 유지) / **PBR** | 확정 |
| Phong 모드 변환 | `kd = BaseColor·(1−M)`, `ks = F0 = lerp(0.08·Specular, BaseColor, M)`(Specular 기본 0.5 → 비금속 0.04, 강의 p.27·p.28), `shininess = 2/r² − 2`(r = Roughness 그대로, 강의 p.12), `ka × AO`. Normal·Emissive는 그대로 | 확정 |
| PBR 모드 | Lambert diffuse + Cook-Torrance specular(F·D·G)에 같은 값을 그대로 넣음 | 확정 |
| 모드 선택 방식 | 셰이더 퍼뮤테이션(이미 Composite `GI_ON`에 쓴 방식)과 맞춘다 | 확정 |
| 식 | 강의 식 그대로: D = GGX(p.13), G = Cook-Torrance V자 홈(p.15), F = Schlick(p.19), 합성 `F·D·G / 4(n·l)(n·v)`(p.21), r = Roughness 그대로(α = R² 관례 안 씀). 언리얼 Smith·α=R²는 쓰지 않는다(사용자 "우리는 강의자료에 나온 식대로 가자", 2026-12-12) | 확정 |
| Phong 모드의 범위 | Phong은 기본 Phong 그대로 두고 **스페큘러 식만** 강의 p.12 정규화 `D_blinn`으로 바꾼다. 디퓨즈·미러·환경광의 PBR식 변화는 PBR 모드에만(사용자 2026-12-12) | 확정 |
| 셰이더 구조 | 언리얼처럼 두 층: `Shaders/Vulkan/Include/BRDF.glsl`(강의 항) + `Include/ShadingModels.glsl`(모델별 BxDF와 선택). 같은 Blinn-Phong 줄이 6곳에 복사된 것을 한곳으로 모음(§3.2) | 확정(2026-12-12 등록 지시) |
| GL | Deprecated(`ENGINE_WITH_GL`)인 GL 셰이더는 새 식을 받지 않고 지금 식으로 얼린다. GL은 C++ 변환값(kd·ks·shininess)만 받는다 | 확정(2026-12-12 등록 지시) |
| 분업 | Opus 지휘, Codex terra 구현, Gemini Neon 검수(한도면 Sol), Fable 조언 | 확정 |

## 2. 지금 엔진에서 닿는 곳 (2026-12-08 main `31208e1` 기준, 구현 계획에서 다시 확인)

- 재질: `Engine/Mesh/Material.h:18-47` — `ka, kd, ks, shininess, km, emissive` + 디퓨즈 텍스처·UV·반투명·굴절 필드. 직렬화 `Material.cpp` (`kd, ks, ka, shininess, km, emissive, diffuseTex, ...`).
- 셰이딩 모드: `Engine/Render/FRenderOutputs.h:14` `ERenderShadingModel {Flat, Gouraud, Phong}`, `EShadingModel.h:3`. 에디터 툴바 `FEditorPanels.cpp:277-285`에 "PBR" 버튼이 이미 있고 비활성("Not implemented yet").
- 모드는 지금 **퍼뮤테이션이 아니라 런타임 값**이다: `HardwareRaster.frag`의 `fsParams.uShadingModel`이 G-buffer `ShadingNormalModel.w`에 들어가고 `RasterLighting.frag`가 픽셀마다 분기한다. 다만 R6c 뒤 Flat·Gouraud는 포워드 그래프(`HardwareForward`)로 갔으므로 지연 경로의 `RasterLighting`에 실제로 오는 모델은 Phong뿐이다.
- 퍼뮤테이션 틀: `FShaderType.h:6` `TShaderPermutationDomain<T>`, `FShaderType.h:109-111` Composite의 `GI_ON`, `FGlobalShaderMap.cpp:20-83` 주입·컴파일, `Shaders/Vulkan/manifest.json`의 `permutations`.
- G-buffer: `UHardwareGBuffer.h` 8장 꽉 참(PositionCoverage, GeometricNormal(+ka.r), ShadingNormalModel, AlbedoShininess, SpecularMirror, Identity, PrecomputedLighting(+ka.g), Emissive(+ka.b)).
- 재질 값 전달: 인스턴스 정점 속성 `HardwareRaster.vert.glsl` location 11~14(`aAlbedoShininess, aAmbientMirror, aSpecularTilingX, aEmissiveTilingY`), 0~14 사용 중.
- 같은 스페큘러 줄 `specularColor·incident·pow(max(dot(N,H),0), max(shininess,1))`이 6곳에 복사돼 있다: Vulkan `Shaders/Vulkan/RasterLighting.frag.glsl:69`, `HardwareForward.geom.glsl:39`, `HardwareRaster.geom.glsl:39`, `RayEffects.comp.glsl:57`, GL `Engine/Render/Shaders/SharedLightingShaderSource.h:60`, `Engine/RayTracing/RTShading.h:168`(2026-12-12 확인).
- 조명식: `RasterLighting.frag` `evaluatePointLight` — `diffuse = albedo·incident·NdotL`(`/π` 없음, 광원 세기에 π가 들어간 단위), `specular = ks·incident·(N·H)^max(p,1)`(정규화 없음). Flat·Gouraud는 같은 계산을 GS에서(`HardwareForward.geom`, `HardwareRaster.geom`).
- 레이 백엔드: `Shaders/Vulkan/RayEffects.comp.glsl`이 히트 지점을 같은 Blinn-Phong(`shininess`, `specularColor`)으로 평가. `Engine/Render`에서 kd/ks/shininess를 쓰는 파일이 32개(GL 교육용·Deprecated 포함).
- 정점: `Engine/Mesh/Vertex.h` — position, normal, uv. **tangent 없음.**
- 광원: `PointLightComponent`, `EnvironmentLightComponent`만. **방향광 없음**(2026-12-07 섀도 결정에서 이미 확인).
- 하늘: `USkyHDRI`(등장방형 HDR 텍스처, 사전 필터·밉 없음)와 그라디언트 하늘. 노출은 `FRenderQuality::exposureEV`(Present).
- 임포터: `UObjImporter.cpp:96-98`(MTL Kd/Ks/Ns), `UFbxImporter.cpp:21-24`(Assimp diffuse/specular/shininess) — 둘 다 Phong 값을 낸다.

## 3. 설계

### 3.1 재질 데이터 (`Material`)

| 필드 | 형 | 기본값 | 비고 |
|---|---|---|---|
| `baseColor` | vec3 (선형) | 0.8 | 기존 `kd` 자리. 디퓨즈 텍스처는 BaseColor 텍스처가 됨(sRGB→선형) |
| `metallic` | float 0..1 | 0 | |
| `roughness` | float 0..1 | 0.5 | 셰이딩 때 하한 0.045로 자름(제 판단, `RGBA16F`인 RasterLighting 출력(`FShaderType.cpp:40`)에서 D가 넘치지 않게. G-buffer 칸 0~4는 `RGBA32F`라 문제없음) |
| `specular` | float 0..1 | 0.5 | 비금속 F0 = 0.08·Specular(0~8%, 기본 4%, 강의 p.28 막대). 금속(Metallic=1)에는 영향 없음 |
| `ao` | float 0..1 | 1 | 텍스처 없을 때 상수 |
| `microOcclusion` | float 0..1 | 1 | 강의 p.29. 작은 틈에서 반사광까지 가리는 값, 스페큘러에 곱함(디퓨즈 AO와 구분). 텍스처 없을 때 상수 |
| `emissive` | vec3 | 0 | 그대로 |
| 텍스처 경로 | string | 빈 값 | BaseColor, Normal, ORM(AO·Roughness·Metallic을 R·G·B에 묶음, glTF·언리얼 관례), Emissive. 단계는 §4 |

- `ka, kd, ks, shininess, km`는 **필드에서 지운다**. 이 값들은 렌더 때 변환 함수가 만든다(확정 설계의 "저장은 한 벌").
- 반투명·굴절·투과·`twoSided`·`castRayTracedShadows`·UV 타일링·랩 모드는 그대로 둔다(PBR 속성과 직교).
- `km`(Legacy Mirror) 대체: §3.3 표. 에디터의 "Legacy Mirror" 슬라이더는 지운다(이미 "future PBR migration uses Metallic/Roughness"라고 써 둠).

### 3.2 변환 함수와 셰이더 두 층 (확정)

- C++: `Engine/Mesh/MaterialShading.h` — `ToPhong(const Material&) → {kd, ks, shininess, ka, km}`. CPU 교육용 렌더러, Deprecated GL 경로, 레이 장면 패킹, 인스턴스 속성 패킹이 쓴다.
- GLSL(Vulkan): 언리얼 `BRDF.ush`/`ShadingModels.ush`처럼 두 층으로 나눈다. `glslc -I`와 `GL_GOOGLE_include_directive`로 include한다(`Scripts/CompileVulkanShaders.ps1:39,52`에 `-I` 추가).
  - `Shaders/Vulkan/Include/BRDF.glsl`: 강의 항만. `D_Blinn(NoH, r) = NoH^(2/r²−2) / (π r²)`(p.12), `D_GGX(NoH, r) = r² / (π (NoH²(r²−1)+1)²)`(p.13), `G_CookTorrance(NoH, NoV, NoL, VoH) = min(1, 2·NoH·NoV/VoH, 2·NoH·NoL/VoH)`(p.15), `F_Schlick(F0, VoH) = F0 + (1−F0)(1−VoH)^5`(p.19). 언리얼 대응 `BRDF.ush:296 D_Blinn`, `:311 D_GGX`, `F_Schlick`.
  - `Shaders/Vulkan/Include/ShadingModels.glsl`: 모델별 함수 `PhongBxDF`(§3.3), `CookTorranceBxDF`(§3.4), `pbrToPhong`, 그리고 `SHADING_PBR`로 고르는 진입 함수. 언리얼 대응 `ShadingModels.ush:212 DefaultLitBxDF`, `:1139 IntegrateBxDF`.
  - 라이팅을 하는 셰이더(지금 `RasterLighting.frag`·`HardwareForward.geom`·`HardwareRaster.geom`·`RayEffects.comp`, 계획 10 뒤에는 `LightPass`·`EnvironmentAmbient`·레이 히트 셰이딩)는 `ShadingModels.glsl`만 include한다.
- GL(Deprecated): 셰이더 문자열의 식은 지금 그대로 얼린다. 예외(2026-12-12 P0 검수): GL과 Vulkan의 디퓨즈가 같게 남도록 레이·GI 히트 지점 환경광(ka 한 번만), `sky()` 0 나누기 방지, 포워드 환경광의 BaseColor 텍스처는 GL에도 고쳤다. 스페큘러 식은 얼린 그대로다. 재질 값은 C++ `ToPhong`이 만든 kd·ks·shininess를 받는다. 그래서 Phong 하이라이트는 GL과 Vulkan이 달라지고, GL 픽셀 일치 기준은 이 단계부터 Phong 하이라이트에 쓰지 않는다(GL은 PBR 모드도 없음, §3.7).
- 확인: C++ `ToPhong`과 GLSL `pbrToPhong` 결과가 같은지 작은 표로 검사(Roughness 0.045/0.3/0.5/1.0 × Metallic 0/1) — 두 구현이 어긋나는 실제 위험이 있어 넣는다.

### 3.3 Phong 모드 변환

| Phong 인자 | 식 | 상태 |
|---|---|---|
| kd | `BaseColor·(1−M)` | 확정 |
| ks | `F0 = lerp(0.08·Specular, BaseColor, M)` | 확정(강의 p.27·p.28, 2026-12-13) |
| shininess | `2/r² − 2`, r = Roughness 그대로(강의 p.12), 결과를 [1, 8192]로 자름 | 확정(사용자 2026-12-12 "강의자료 식대로", 자르기는 제 판단) |
| ka | `ka = kd × AO` (강의 p.26 AO. 지금은 재질마다 상수 0.2이고 albedo와 무관) | 제 판단(2026-12-12 등록 지시로 추천안 채택) |
| km (RT 반사 가중) | `km = F0 × (1−Roughness)²` (매끈한 금속이 거울, 강의 p.27·p.33. 거친 면은 0) | 제 판단(2026-12-12 등록 지시로 추천안 채택) |
| MicroOcclusion | 스페큘러에 곱함(강의 p.29) | 제 판단 |
| 하이라이트 정규화 | 강의 p.12 `D_blinn = (N·H)^n/(πr²)`, n = 2/r²−2를 함수로 두고 `spec = ks·π·D_blinn/4` = `ks·(n+2)/8·(N·H)^n` (π는 광원 단위에 들어 있어 상쇄, /4는 Cook-Torrance 분모의 4). 기존 Phong 셰이딩도 이 식으로 고친다 | 확정(사용자, 2026-12-12) |

정규화가 필요한 이유: 비금속은 `ks = 0.04`라 정규화 없는 Blinn-Phong에서는 하이라이트가 거의 안 보인다(지금 재질은 ks 0.5 정도를 눈으로 맞춰 쓰고 있었다). 강의 `D_blinn`은 반구 적분이 1이 되도록 πr²(= 2π/(n+2))로 나눈 식이라, 이걸 쓰면 Phong 모드 하이라이트 밝기가 거칠기와 상관없이 에너지가 맞고 PBR 모드와 비슷해진다. Phong 화면은 지금과 달라진다(§4 비교 기준 다시 찍기).

### 3.4 PBR 모드 (Cook-Torrance)

- diffuse: `BaseColor·(1−M)·E·(N·L)·AO` — 엔진 광원 단위에 π가 이미 들어 있으므로 Lambert의 `/π`는 단위가 흡수(언리얼 `ComputeDiffuseAlbedo`와 같은 꼴). Phong의 diffuse와 정확히 같다.
- specular: `π · D·G·F / (4(N·L)(N·V)) · E·(N·L)` — 같은 단위에서 diffuse와 맞추려고 π를 곱한다(제 판단, π 규약은 구현 때 `SharedLightingShaderSource.h`에서 다시 확인).
- PBR 모드의 diffuse는 `(1−F)`를 곱하지 않고 `(1−M)`만 쓴다(강의 p.26 Lambert, 제 판단). 강의 식을 그대로 쓴다(사용자 확정 2026-12-12): D = GGX(p.13), G = Cook-Torrance V자 홈 `min(1, 2(n·h)(n·v)/(v·h), 2(n·h)(n·l)/(v·h))`(p.15), F = Schlick(p.19), 합성 `F·D·G / (4(n·l)(n·v))`(p.21). 언리얼의 Smith(`Vis_SmithJointApprox`)는 쓰지 않는다.
- r = Roughness 그대로(강의 식의 r). 언리얼·Disney의 α = Roughness² 관례는 쓰지 않는다. Phong 변환도 같은 r.
- Emissive는 마지막에 더함. AO는 간접광(환경·IBL)에만 곱하고 직접광에는 곱하지 않는다(언리얼과 같음, 제 판단). 단 Phong 모드는 확정 식대로 ka에만 곱한다.

### 3.5 모드 선택 = 퍼뮤테이션

- `ERenderShadingModel`에 `Pbr = 3` 추가, 에디터 툴바 PBR 버튼 활성. 셰이딩 선택은 10묶음 결정대로 에디터 뷰포트 설정(로컬) + 월드 선택적 덮어쓰기.
- Phong·PBR은 **패스를 따로 두지 않는다**(addPass를 모드마다 나누지 않음). 그래프 모양은 같고, 라이팅을 하는 셰이더에 퍼뮤테이션 차원 `SHADING_PBR`(0/1)을 둔다. Composite `GI_ON`과 같은 틀이다: manifest `permutations`에 두 벌을 적어 빌드 때 SPIR-V 두 개(`*.p0`, `*.p1`)를 만들고, `FGlobalShaderMap::Init`이 둘 다 파이프라인으로 올리고, 패스는 뷰의 셰이딩 모드로 id만 고른다(`TShaderRef<T>(*map, pbr ? 1u : 0u)`, 지금 예: `UHybridPresentationPass.cpp:142`). 모드를 바꿔도 재컴파일이 없다.
- 어느 셰이더에 다는가: 계획 10(15)이 먼저 들어가면 `RenderLights`의 `LightPass`, `RenderDiffuseIndirect`의 `EnvironmentAmbient`, 레이 GI·반사의 히트 지점 셰이딩. 계획 10 전에 들어가면 `RasterLighting`과 `RayEffects`. 순서는 실행 때 정한다(제안: 계획 10 L 단계 뒤에 P1).
- 언리얼은 재질마다 셰이딩 모델이 달라 G-buffer에 ShadingModelID를 쓰고 `IntegrateBxDF`가 픽셀마다 switch한다. 우리는 뷰 전체의 모드를 고르는 것이라 퍼뮤테이션이 더 단순하다. 재질별 모델이 필요해지면 그때 ID 채널을 넣는다(제 판단).
- BasePass(`HardwareRaster`)는 퍼뮤테이션이 필요 없다. G-buffer에는 모드와 상관없이 **PBR 속성을 그대로** 쓰고, 변환은 라이팅에서 한다(저장 한 벌 원칙을 G-buffer까지 유지).
- G-buffer의 모델 채널(`ShadingNormalModel.w`)과 픽셀별 모델 분기는 지운다(지연 경로에는 Phong·PBR만 오고 그건 퍼뮤테이션이 고름). 06의 "Phong/PBR은 재질의 셰이딩 모델 분기" 문장은 이것으로 대체. 이 자리가 PBR 값에 쓰인다. 지울 곳: `RasterLighting.frag.glsl:169-177`의 Flat·Gouraud(모델 0·1) 잔재 분기, `RayEffects.comp.glsl:65-66`의 `model==2` 섀도 출력 분기(지연 경로면 항상 참이므로 조건 제거), GL 문자열 쪽 같은 분기.
- PBR 모드의 환경광(P3 IBL 전): 필터 없는 하늘 조회로 임시 근사한다. diffuse `sky(N)·diffuseColor·AO·(지금 ambient 세기)`, specular `sky(R)·F_Schlick(N·V, F0)·(1−Roughness)²`. 금속이 하이라이트 밖에서 검게 보이는 것을 막는다. P3에서 사전 필터 IBL로 바뀐다(제 판단).
- 포워드 경로(Flat·Gouraud)는 GS에서 `pbrToPhong`으로 변환한 뒤 지금 계산 그대로. 하이라이트도 정규화하지 않은 옛 식을 유지한다(정규화 `D_blinn`은 Phong 모드에만, 2026-12-12 구현에서 확인). PBR 모드에서 포워드는 쓰지 않는다.
- 2026-12-07 "포워드에서는 RT를 켤 수 없다"는 그대로. PBR 모드는 지연 경로라 RT를 켤 수 있다(Phong과 같음, `FSceneRenderer.cpp:176,756`의 `== Phong` 조건을 "지연 모드"로 넓힘).

### 3.6 G-buffer 재배치 (8장 유지)

| 칸 | 지금 | 새로 |
|---|---|---|
| 0 | PositionCoverage | 그대로 |
| 1 | GeometricNormal.xyz + ka.r | GeometricNormal.xyz + **AO** |
| 2 | ShadingNormal.xyz + 모델 | ShadingNormal.xyz(노멀맵 적용 뒤) + **MicroOcclusion** |
| 3 | Albedo.rgb + shininess | **BaseColor.rgb + Roughness** |
| 4 | Specular.rgb + mirror | **Metallic + Specular** + (빈 칸 2: 반투명 등 이후용) |
| 5 | Identity | 그대로 |
| 6 | PrecomputedLighting + ka.g | 그대로(포워드 잔재가 남아 있으면 구현 계획에서 정리), ka.g 제거 |
| 7 | Emissive.rgb + ka.b | Emissive.rgb + 빈 칸 |

형식(RGBA16F/8 UNORM 등)과 레이 백엔드가 읽는 칸 이름은 구현 계획에서 실제 `PooledColorDesc`를 보고 정한다(제 판단). `FLogicalGBufferSample`(`FRenderOutputs.h`)도 같은 어휘로 바꾼다.

### 3.7 인스턴스 속성과 레이 백엔드

- 인스턴스 속성 location 11~14의 vec4 4개를 `{BaseColor, Roughness}`, `{Metallic, MicroOcclusion, AO, opacity?}`, `{Emissive, TilingX}`, `{TilingY, Specular, …}`로 다시 채운다. 지금 16 float → PBR 13 float로 오히려 준다. location 15는 노멀맵 단계의 tangent 정점 속성 자리로 남긴다(정점 속성 16개 한도 안).
- 레이 백엔드(`FRaySceneCache` 패킹, `RayEffects.comp`): 재질 패킹을 PBR 속성으로 바꾸고, 히트 지점 셰이딩은 `SHADING_PBR` 퍼뮤테이션으로 래스터와 같은 식을 쓴다. 이유: 2026-12-07 점광원 섀도 결정과 같은 논리로, 레이와 래스터가 다른 식을 쓰면 GI·반사가 화면과 어긋난다(제 판단).
- RT 반사: PBR 모드에서 반사 가중치 = `F_Schlick(N·V, F0)·(1−Roughness)²`, 반사 방향은 지금처럼 거울 방향 하나(거친 면 글로시 샘플링은 이후). Phong 모드는 §3.3의 km.
- GL 레이 백엔드(Deprecated, `Engine/Render/OpenGL/`)는 PBR 모드를 지원하지 않는다. GL에서 PBR을 고르면 경고 후 Phong으로 보인다(제 판단: GL은 진단용 비교 기준이라 새 기능을 넣지 않음). Phong 변환은 GL에도 넣는다(§3.2).

### 3.8 저장·임포트

- `.material`·월드 재질 블록은 새 키(`baseColor, metallic, roughness, specular, ao, microOcclusion, emissive`, 텍스처 경로들)로 저장한다. 2026-12-02 "예전 형식 호환은 챙기지 않는다"를 따르되, 9묶음 `.mesh v1` 때처럼 **사용자 Content 보호용으로 읽기만** 예전 키를 받는다(제 판단): `kd/ks/shininess`가 있고 새 키가 없으면 아래 역변환을 한 번 적용. 저장은 항상 새 키.
- 역변환(Phong → PBR, 임포터와 예전 키 읽기에 같은 함수, 제 판단): `Roughness = sqrt(2/(Ns+2))`(shininess 식 2/r²−2의 역). 금속 추정: ks에 색이 있고(채널 차 > 0.1) `lum(ks) > 0.25`면(구현 2026-12-12: "또는"이면 어두운 색 스페큘러도 금속이 돼서 "그리고"로 정함) `Metallic = 1, BaseColor = ks`, 아니면 `Metallic = 0, BaseColor = kd, Specular = clamp(lum(ks)/0.08, 0, 1)`. 거울 추정: `km > 0`이면 `Roughness = min(Roughness, 0.25·(1−lum(km)))`, 그리고 `lum(km) > 0.5`면 `Metallic = 1, BaseColor = km`. `ka`는 버림. 금속·거울은 대략 살지만, 비금속은 F0가 0.04 고정이라 예전 ks 0.5 같은 값이 표현되지 않는다 → **Phong 화면이 지금과 달라진다.**
- 코드에 박힌 예시 재질(`EditorEngine.cpp:297` ks 0.4, `:1076` ks 0.3 등)은 PBR 값으로 직접 고쳐 쓴다(역변환에 맡기지 않음).
- 교육용 CPU 렌더러(`URasterizer`·`UMeshRayTracer`·`UHybridPass`, Deprecated 회귀용)도 같은 `ToPhong` 변환값을 쓴다. 예전 Phong 값을 그대로 쓰는 예외 경로는 만들지 않는다.
- MTL(`Kd/Ks/Ns`, `map_Kd`)과 FBX(Assimp diffuse/specular/shininess)는 이 역변환을 쓴다. Assimp가 PBR 키(`AI_MATKEY_BASE_COLOR`, `METALLIC_FACTOR`, `ROUGHNESS_FACTOR`, glTF)를 주면 그것을 먼저 쓴다(제 판단).
- 저장소 안 월드·`.material`·테스트 픽스처는 새 형식으로 다시 저장한다.

### 3.9 에디터

- Details 재질 섹션: BaseColor(색), Metallic·Roughness·Specular·AO·MicroOcclusion(0..1 슬라이더), Emissive(색 + 세기), 텍스처 슬롯(BaseColor부터, 나머지는 단계별). ka·kd·ks·shininess·Legacy Mirror 슬라이더는 지운다.
- 툴바 PBR 버튼 활성(§3.5). 셰이딩 모드에 따라 Details에서 쓰이지 않는 값은 회색으로(언리얼이 셰이딩 모델에 안 쓰는 입력을 끄는 것과 같음, 예: Flat·Gouraud에서 Normal 맵).
- Figma 시안(11 문서)의 Details 섹션 규칙을 따른다.

### 3.10 반투명·유리도 PBR로 (판단, 사용자 승인 2026-12-13)

C15 공부 중 사용자 "ㅇㅇ 그렇게 하자"로 넣는다. 강의는 불투명 BRDF까지라(p.24는 BTDF·BSSRDF 그림만) 아래는 강의 밖, 언리얼·일반 관례를 따른 판단이다.

- **알파 반투명(래스터, 계획 7 T4 패스):** 반투명 FS도 `ShadingModels.glsl`과 `SHADING_PBR` 퍼뮤테이션을 그대로 쓴다. 디퓨즈에만 opacity를 곱하고 스페큘러는 깎지 않는다(언리얼 Thin Translucent 셰이딩 모델 방식(`BasePassPixelShader.usf` AccumulateThinTranslucentModel, dual-source 블렌딩)을 dual-source 없이 premultiplied alpha로 근사, 블렌드 src = One, dst = OneMinusSrcAlpha. 언리얼 기본 Translucent는 SrcAlpha라 스페큘러도 깎인다). 비스듬할수록 진하게 `opacity' = mix(opacity, 1, F)`, F는 Schlick(F0). Phong 모드도 같은 규칙(디퓨즈만 opacity, 하이라이트는 그대로).
- **RT 유리:** 입력은 지금처럼 굴절률 η(`refraction`, 기본 1.52)이고 `F0 = ((η−1)/(η+1))²`(p.19)로 표면 Schlick과 굴절 Fresnel이 같은 값을 쓴다. 유리는 Metallic 0 고정, 색은 `transmittanceColor`(Beer 흡수) 그대로.
- **유리 기본값:** `specular` 키가 없는 기존 RT 유리를 불러오거나 Details에서 Ray Traced Glass를 켜면 Roughness를 0.045로 설정한다. 실행 취소 시 이전 값으로 돌아간다.
- **간유리(frosted glass):** 굴절 광선을 보낼 때 그 방향을 GGX 분포 D(p.13)로 샘플링한다. 구현은 Roughness로 GGX 미세면 법선 m을 중요도 샘플링하고 m 기준으로 `refract`(반사도 같은 m 기준). Roughness가 하한(0.045) 근처면 지금의 매끈한 유리와 같다.
- **유리 표면 직접광 하이라이트:** 점광원·방향광 하이라이트도 불투명과 같은 `CookTorranceBxDF`로 계산한다.
- 바이트 비교: 기본값(η 1.52, Roughness 최소)의 RT 유리 기준 이미지는 F0 계산이 바뀌므로 다시 찍을 수 있다. 바뀐 경우 차이를 보고하고, 알파 반투명이 없는 장면은 그대로여야 한다.

### 3.11 RT GI 여러 번 튕김 (판단, 사용자 승인 2026-12-13)

C15 공부 중 사용자 승인. 강의 밖 판단이다. 지금의 레이 백엔드(레이 효과 패스)를 그대로 쓰고, Surface Cache·SDF·Screen Probe(루멘식)는 하지 않는다. 분산 기반 필터(SVGF식)는 승인 범위가 아니다(후순위 참고).

- **재투영 누적(전제):** `RayAccumulate`에 이전 프레임 재투영을 넣는다. `prevViewProj`로 현재 픽셀의 월드 위치를 이전 화면 좌표 `prevUV`로 옮기고, 이전 깊이·법선·물체 ID와 비교해 하나라도 어긋나면(가려짐 해제·다른 표면) 이력을 버린다. 카메라가 움직여도 누적이 이어진다. `RayFilter`(À-Trous)는 그대로 둔다.
- **여러 번 튕김:** GI 광선이 맞은 표면의 직접광은 지금처럼 `hitLighting`으로 계산한다. 그 표면의 간접 항은 IBL 대신 **이전 프레임의 누적·필터된 GI 결과**를 맞은 점의 화면 좌표로 재투영해 읽는다. 화면 밖이거나 가려졌으면(깊이·법선 불일치) IBL로 대신한다. 프레임마다 한 번씩 튕김이 쌓여 여러 번 튕긴 빛이 된다.
- 확인: 정지 카메라에서 닫힌 방(Cornell 상자 류)의 간접광이 1회 튕김보다 밝아지고 수렴한다. 카메라를 움직일 때 이력 버림으로 번짐(ghosting)이 없다. RT off 계약 그대로. 기존 RT 기준 이미지는 바뀔 수 있으며 바뀐 만큼 보고한다.

## 4. 단계

각 단계는 따로 빌드·확인한다. 이번 일은 "렌더 결과 불변"이 아니다: P0에서 Phong 화면이 바뀌므로 GL/Vulkan 비교 게이트의 기준을 P0 끝에 다시 찍는다(GL·Vulkan이 서로 같은지는 계속 확인).

| 단계 | 내용 | 의존 | 포함 |
|---|---|---|---|
| **P0** 재질 데이터 | `Material` PBR 필드, 변환 함수(C++·GLSL), 인스턴스 속성·G-buffer 재배치, Phong·Flat·Gouraud가 변환값으로 그림, 레이 패킹, 직렬화·역변환·임포터, Details | 없음 | 포함 |
| **P1** PBR 모드 | `RasterLighting`·`RayEffects` `SHADING_PBR` 퍼뮤테이션, Cook-Torrance, 툴바 PBR 활성, RT 반사 가중 | P0 | 포함 |
| **P2** 텍스처 맵 | ORM·Emissive 텍스처, **노멀맵**(아래 4.1) | P0 | 포함 |
| **P3** IBL | HDRI에서 irradiance + specular 사전 필터(split-sum) + BRDF LUT(아래 4.2) | P1 | 포함 |
| **P4** 방향광(태양) | `UDirectionalLightComponent`, 래스터·레이 동시, 방향광 섀도(아래 4.3) | P1 | 포함 |
| **P6** Specular·반투명·유리 PBR | Specular 속성(§3.1, 2026-12-13), 반투명·RT 유리 PBR(§3.10) | P1·계획 7 T4 | 포함 |
| **P7** RT GI 여러 번 튕김 | 재투영 누적 + 이전 프레임 GI로 간접 항(§3.11) | P3·P6 | 포함 |
| **P5** 대기 하늘 | 태양 방향과 이어진 해석적 하늘(아래 4.4) | P4(+P3) | 후보(강의 범위 밖) |

범위: 강의에 나오는 것(텍스처 p.29, 광원 p.30, 환경맵·IBL p.31–33)은 넣고, 강의 밖인 대기 하늘만 후보로 둔다(2026-12-12 등록 지시로 추천안 채택).

묶음 나누기(2~4묶음)와 병렬 몫은 승인 뒤 `plans/`의 구현 계획에서 정한다.

### 4.1 노멀맵 (P2)

- tangent를 **정점 속성**으로 넣는다(제 판단): `Vertex`에 `tangent`(vec4, w = 손잡이 부호), `.mesh` 판 올림(v4, P0a가 PBR 재질용으로 v3를 씀), BasicShapes 다시 굽기, 임포터는 Assimp `aiProcess_CalcTangentSpace` 또는 MikkTSpace식 계산, v1/v2 `.mesh`는 읽을 때 tangent를 계산. 인스턴스 속성과 겹치지 않게 location 15.
- 대안(화면 미분으로 FS에서 TBN 만들기)은 형식 변경이 없지만 UV 이음매에서 틀어지고 GS·포워드·레이 히트 지점에 쓸 수 없어 고르지 않는다.
- 노멀맵은 모든 셰이딩 모드에서 쓴다(확정 설계 "Normal은 그대로"). 단 Flat은 면 법선을 쓰는 모드라 노멀맵을 무시한다(제 판단, Details에서 회색).
- 레이 히트 지점도 노멀맵을 샘플(`textureLod`, CLAUDE.md의 분기 루프 규칙).

### 4.2 IBL (P3)

- HDRI 로드 때(프레임마다가 아님) 컴퓨트로 ① diffuse irradiance(작은 큐브맵 또는 SH9) ② specular 사전 필터 큐브맵(roughness별 밉, GGX 중요도 샘플링) ③ BRDF LUT(2D, 한 번만)를 만든다. 그라디언트 하늘도 같은 경로로 굽는다.
- PBR 모드의 환경광 = `irradiance·diffuseColor·AO + prefiltered(R, roughness)·(F0·A + B)`.
- 10묶음 규칙("GI가 켜져 있으면 Composite가 환경 ambient를 더하지 않음")을 IBL diffuse에도 적용. RT 반사가 켜져 있으면 specular IBL 대신 RT 반사(매끈한 면), 꺼져 있으면 specular IBL.
- Phong 모드의 ambient는 지금처럼 `ka·sky(N)`(사전 필터 안 함, Phong 모드 유지).
- 강의 p.32–33(irradiance map, convolution map)이 그대로 대응.

### 4.3 방향광 (P4)

- `UDirectionalLightComponent`(방향·색·세기), 직렬화 타입 이름 `DirectionalLight`. 래스터 라이팅·레이 백엔드에 같이 넣는다(2026-12-07 결정에서 "방향광은 레이 백엔드와 함께"로 미뤄 둔 것).
- 섀도: 방향광 정사영 섀도 맵 1장으로 시작, CSM은 이후. 점광원 큐브 섀도는 유지.
- 노출: 해가 들어오면 장면 밝기 차가 커지므로 기존 `exposureEV`로 맞춘다. 물리 광원 단위(lux)는 넣지 않는다(제 판단).

### 4.4 대기 하늘 (P5)

- HDRI가 없을 때의 하늘을 태양 방향에 따라 바뀌는 해석적 하늘(Preetham 또는 Hosek-Wilkie)로. 결과를 P3 IBL의 입력으로 굽는다(해가 움직이면 다시 굽기).
- 언리얼 Sky Atmosphere 같은 물리 기반 LUT 산란은 범위 밖(제 판단). 강의 범위 밖이라 우선순위가 가장 낮다.

## 5. 지켜야 할 기존 계약

- RT off면 레이 백엔드 초기화·할당·업로드·드로우·디스패치·동기화 없음(퍼뮤테이션도 RT off에서 레이 셰이더를 컴파일·로드하지 않음).
- Flat·Gouraud·Phong은 서로 다른 셰이딩 단계를 유지(PBR이 넷째).
- 메시 공유 1회 업로드·인스턴스 드로우, `AssetId` 불변(tangent 추가는 `.mesh` 판 올림과 다시 굽기로).
- 새 헤더·소스는 6개 프로젝트/필터 파일에 등록.
- 분기 루프 안에서는 `textureLod`.

## 6. 확인 (최소)

- 변환 함수 C++·GLSL 일치 표(§3.2).
- 같은 장면 스크린샷: Phong(P0 전후, 달라진 모습 확인용), PBR(금속/비금속 × 거칠기 0.1/0.5/0.9 구 격자), GL·Vulkan 비교 게이트 새 기준.
- RT on/off에서 PBR 모드 GI·반사가 래스터와 같은 재질로 보이는지(스크린샷).
- 화면 판정은 실제 캡처를 직접 보고 한다.

## 7. 남은 질문

없음. 2026-12-08 초안의 질문 1(범위)·3(ka·km)은 2026-12-12 "강의 자료에 맞게 등록" 지시로 추천안을 채택했고, 질문 2(Phong 하이라이트)는 사용자가 강의 `D_blinn` 식으로 답했다. 실행 순서(계획 10과의 앞뒤)는 실행 때 정한다.
