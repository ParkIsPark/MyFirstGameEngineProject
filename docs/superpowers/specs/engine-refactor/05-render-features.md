# 계획 4. 렌더 패스 구조와 기능 후보

상태: 재료 정리만. 결정 기록은 [00-index.md](00-index.md).

### 지금 렌더 순서 (`Engine/Render/UWorldRenderer.cpp:58-173`, 언리얼 디퍼드 순서와 같음)
| 순서 | 단계 | 코드 |
|---|---|---|
| 1 | `FRenderScene` 추출 | `ExtractRenderScene` (`UWorldRenderer.cpp:338`) |
| 2 | 공유 VBO 준비(AssetId별) | `meshCache_.BeginFrame` |
| 3 | G-buffer 채우기(MRT, 최대 8 attachment) | `rasterizer_.RenderGeometry` → `UHardwareGBuffer` (`UHardwareGBuffer.cpp:12-19`) |
| 4 | 라이트별 셰이딩 | `URasterLightingPass` (`unshadowedDirect` 출력, `Shaders/RasterLightingShaders.h:18`) |
| 5 | RT 그림자·GI·반사(켰을 때만) | `rayEffects_` |
| 6 | 시간 누적·디노이즈 | `reconstruction_` |
| 7 | 합성·톤매핑·출력 | `presentation_` |

조명 모델은 Blinn-Phong(`Engine/Mesh/Material.h:16`: `L = ka*Ia + km*L_refl + Σ[kd(N·L) + ks(N·H)^p]*shadow`). RT를 끄면 그림자 항이 없다(라이팅은 그림자 없는 직접광만 내고, 그림자는 RT 단계가 곱한다).

### Vulkan 대응 (패스 구조 설계의 출발점)
| 지금(GL) | Vulkan |
|---|---|
| G-buffer MRT | 렌더 패스(또는 dynamic rendering)의 color attachment 여러 개 + depth |
| 라이팅 패스 | G-buffer를 input attachment(같은 렌더 패스의 subpass) 또는 샘플링 텍스처로 읽는 패스 |
| RT 효과 | 컴퓨트 셰이더 + ray query(`VK_KHR_ray_query`) 또는 RT 파이프라인, BLAS/TLAS |
| 재구성·합성 | 컴퓨트 또는 풀스크린 패스, 이전 프레임 히스토리 이미지 |
계획 2 R6a의 패스 목록을 이 표의 단위로 나눈다([06-render-graph.md](06-render-graph.md)). 패스 사이 이미지 레이아웃 전환(barrier)이 GL의 암묵적 동기화를 대신한다.

### 기능 후보
1. **섀도 맵 (결정, 2026-12-03 → 계획 2 R6c)**: G-buffer와 라이팅 사이에 라이트 시점 깊이 패스를 넣고, 라이팅 셰이더에서 비교한다(방향광은 정사영 1장 → 이후 CSM, 점광원은 큐브맵). RT를 켜면 RT 그림자를 고급 옵션으로 쓸 수 있게 남긴다(제 판단, 사용자가 빼라고 하면 제거). RT off 계약(ray 백엔드 초기화·할당 금지)은 그대로 지킨다.
2. **오프라인 "Build Lighting" 라이트맵 (미승인)**: 기존 RT 백엔드로 정적 메시의 간접광을 구워 라이트맵 텍스처로 저장하고, G-buffer 패스에서 샘플링한다. Tick에서는 절대 굽지 않는다(에디터 메뉴 명령). 라이트맵 UV(두 번째 UV 채널)와 `.mesh` 형식 확장이 필요하다(호환 없이 `.mesh` 형식을 바꾸고 BasicShapes를 다시 굽는다).
3. **PBR (초안, 저장소 밖 `3-2/Advanced_Computer_Graphics/docs/2026-12-08-pbr-material-plan-draft.md`)**: 강의(ACG C15) 식대로 Cook-Torrance BRDF(D = GGX, G = 강의 p.15 Cook-Torrance 식, F = Schlick, r = Roughness 그대로). 재질은 강의 p.25–29의 BaseColor·Metallic·Roughness·Normal·AO·Micro Occlusion·Emissive이고 언리얼식 Specular 속성은 없다(비금속 F0 = 0.04 고정). G-buffer는 8장을 유지하고 PBR 속성을 그대로 담도록 칸을 다시 배치한다(Phong 전용 칸과 모델 채널 자리에 Metallic·Roughness·MicroOcclusion, 배치는 초안 3.6). Phong/PBR 전환은 패스를 따로 두지 않고 RasterLighting 셰이더 퍼뮤테이션(`SHADING_PBR` 0/1). Sky HDRI로 IBL(계획 3 표와 같음). 머티리얼 직렬화·`.material` 형식과 교육용 Phong/Gouraud/Flat 경로 유지 여부를 함께 정한다.

### 포스트프로세스 볼륨 (결정, 2026-12-03)

- **1단계**: `FPostProcessSettings`(노출, 블룸 세기, 톤매핑 등)를 월드 기본값으로 둔다. PostProcess 패스([06-render-graph.md](06-render-graph.md) R6a의 PostProcess/Composite)가 이 값을 읽는다.
- **2단계**: 언리얼과 같게 둘 다 만든다. ① `APostProcessVolume` 액터가 `FPostProcessSettings Settings`를 직접 들고(언리얼 `PostProcessVolume.h:22`) ② 아무 액터에나 붙이는 `UPostProcessComponent`(`Settings`·`Priority`·`BlendRadius`·`BlendWeight`·`bUnbound`, 부모 셰이프를 범위로 씀, 언리얼 `Components/PostProcessComponent.h:23`). 둘 다 같은 볼륨 인터페이스(`IInterface_PostProcessVolume`식)로 월드에 등록된다. 에디터 Details에서 값을 편집한다. (2026-12-12 언리얼 기준으로 수정: 예전 문구는 "볼륨 액터 안의 설정 컴포넌트")
  - 카메라가 볼륨 안에 있으면 볼륨 우선순위(priority)와 blend radius·blend weight로 설정을 섞는다. 밖이면 월드 기본값을 쓴다(언리얼 Unbound 볼륨 역할).
  - 항목마다 "덮어쓰기" 플래그를 두어 켠 항목만 섞는다(언리얼 `bOverride_*`와 같은 방식, 제 판단).
- **렌더 스레드로 넘기는 법**: 섞인 최종 설정은 뷰 단위 값(`FSceneView`의 후처리 설정 복사본)으로 렌더 스레드에 넘긴다. 렌더러는 게임 스레드의 볼륨 액터·컴포넌트를 직접 참조하지 않는다(R7.5 (1) 규칙과 같음).
- 볼륨과 설정은 월드에 직렬화한다(예전 월드 호환 없음).
- 강의 연결: [04-lecture-roadmap.md](04-lecture-roadmap.md) C13~C14 영상 처리(블러, 경계 검출, 히스토그램 자동 노출)의 값들이 이 설정 항목으로 들어온다.
- **GPU 패스 체인(계획 9)**: 이 설정값을 실제로 쓰는 포스트프로세스 패스(Bloom·AutoExposure·Tonemap·FXAA·필터)와 설정 항목 표는 [14-postprocess-chain.md](14-postprocess-chain.md).
- 확인: 1단계는 기본값 변경이 화면에 반영(스크린샷). 2단계는 카메라가 볼륨 경계를 지날 때 blend radius만큼 부드럽게 바뀌고, 두 볼륨이 겹치면 우선순위가 높은 쪽이 이김.

