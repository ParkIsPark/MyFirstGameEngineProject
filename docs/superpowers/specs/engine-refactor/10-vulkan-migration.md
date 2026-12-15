# 계획 2-E. Vulkan 마이그레이션 (GL → Vulkan, 무엇을 어떤 순서로)

Status: **Implemented**. Vulkan is the default backend; OpenGL remains a diagnostic path. The plan below is historical; see [00-index.md](00-index.md) and the audit for current scope and outstanding verification.

결정: 사용자 "Vulkan 마이그레이션 계획도 있어야 하긴 해"(2026-12-04, 고컴그 공부 스레드). 이 문서는 [07-rhi.md](07-rhi.md) ③과 결정 기록에 흩어진 Vulkan 내용을 한곳에 모은 이전 계획이다. **이미 확정된 결정의 원문은 07에 있고, 여기서는 순서와 빈 항목을 채운다.** 표시가 없는 새 항목은 제안이다.

## 전제 (이미 정해진 것)

- 순서: ① R6r 얇은 RHI + GL 구현 → ② R6b 그 RHI 위 RDG(GL로 검증) → ③ Vulkan 구현([07](07-rhi.md) "순서"). 설계 기준은 Vulkan, GL은 임시 백엔드(결정 기록 2026-12-03).
- ③ 안의 확정 결정([07](07-rhi.md) ③ 1~7): Vulkan 1.3 인스턴스·validation 디버그만, 1.3 dynamic rendering·synchronization2, 그래픽+present 큐 하나, frames in flight 2, 슬롯 디스크립터 풀 리셋 → R7 뒤 bindless, 렌더 스레드 독점 제출, 종료 순서, PSO 캐시, 메시 GPU 자원은 에셋 소유.
- ③에 들어가기 전에 R7(draw 명령 캐시·인스턴싱)과 R7.5(렌더 스레드)가 끝나 있다([00](00-index.md) 순서 표). 그래서 Vulkan 구현은 "패스 람다가 RHI 커맨드 리스트로만 그린다"는 상태에서 시작한다.

## 지금 코드에서 Vulkan으로 옮길 것 (2026-12-04 확인)

| 영역 | 지금 | 비고 |
|---|---|---|
| 셰이더 | `Engine/Render/Shaders/*.h` 7개 헤더에 GLSL 문자열로 내장, 런타임 컴파일. 래스터 GLSL 330, 컴퓨트 레이 GLSL 430 | Flat 셰이딩은 지오메트리 셰이더를 씀(`HardwareRasterShaders.h`). Vulkan `geometryShader` 기능 필요 |
| 유니폼 | `glGetUniformLocation` 126곳, 9개 `.cpp` | 이름 기반 개별 유니폼 → 디스크립터·푸시 상수로 바꿔야 함 |
| 투영 | FCG 행렬 + 셰이더 부호 처리 | [07](07-rhi.md) ③-8 |
| 에디터 UI | ImGui 1.91.5, `imgui_impl_opengl3`·`imgui_impl_glfw` | `imgui_impl_vulkan`은 저장소에 없음. `ImTextureID`는 `ImU64`라 32비트에서도 `VkDescriptorSet`(64비트 핸들)을 담을 수 있음 |
| 레이 효과 | `IRayTracingBackend` + `UGL43RayTracingBackend`(컴퓨트, SSBO) / `UGL33RayTracingBackend`(프래그먼트) | RT off 계약 유지 |
| 빌드 | Win32(32비트) 고정, 라이브러리 vendored | Vulkan SDK가 이 PC에 없음(`VULKAN_SDK` 비어 있음). 32비트 `vulkan-1.lib`(SDK `Lib32`)를 vendored로 넣어야 함 |

## ③ 하위 단계

각 단계는 따로 빌드·확인한다. 백엔드 스위치(GL/Vulkan)는 V1부터 있고, 끝날 때까지 GL이 기본값이다.

| 단계 | 내용 | 확인 |
|---|---|---|
| V0 | 준비: Vulkan SDK 32비트 헤더·`vulkan-1.lib`·(V2용) shaderc를 vendored로 추가, 6개 프로젝트 파일 등록, 백엔드 스위치(명령줄 `--rhi=vulkan`, 에디터 Developer Settings) 자리 | 빌드 통과, 스위치 기본 GL에서 화면 동일 |
| V1 | 디바이스·스왑체인·프레임 루프: 07 ③-1·2·5 그대로. 지우기 색만 Present. 창 크기 변경 시 스왑체인 재생성 | validation 경고 0, 크기 바꾸기·최소화·종료에서 크래시 없음 |
| V2 | 셰이더 파이프라인(아래) + 좌표·투영 규약([07](07-rhi.md) ③-8) + PSO 캐시(③-6). 삼각형 하나 → 큐브 하나 | 같은 큐브가 GL과 같은 위치·방향·깊이 |
| V3 | 리소스: 버퍼(스테이징 업로드, ③-7), 텍스처·샘플러(포맷·sRGB 아래 표), 디스크립터(③-3), 메시 에셋 `FMeshRenderData` | 기준 장면 1~3이 GL과 같음 |
| V4 | RDG 배리어·레이아웃 전환(`vkCmdPipelineBarrier2`), 전체 패스(PrePass, BasePass, 라이팅, 섀도, 합성, 후처리) | 기준 장면 전체가 GL과 같음 |
| V5 | ImGui 백엔드 교체(아래). 에디터가 Vulkan으로 뜸 | 에디터 패널·뷰포트·기즈모 동작 |
| V6 | 레이 효과 백엔드 이전(아래) | RT on 장면 비교, RT off 계약 유지 |
| V7 | 리드백(스크린샷, 테스트 이미지) | 테스트의 이미지 비교가 Vulkan에서도 통과 |
| V8 | 기본값을 Vulkan으로. GL 백엔드 제거 시점은 아래 | 아래 "GL 백엔드 제거" |

## 셰이더 파이프라인 (V2)

셰이더 타입의 불리언 퍼뮤테이션 비트 조합마다 빌드 시 SPIR-V를 따로 만든다(예: `glslc -DGI_ON=0/1`). 이는 아래 런타임 컴파일 제안보다 우선하는 결정이다. 각 바이너리의 반사 결과를 해당 퍼뮤테이션과 짝지으며, PSO 캐시 키에도 같은 퍼뮤테이션 번호를 넣는다.

- GLSL → SPIR-V. 후보:
  - (a) 빌드 때 `glslc`로 `.spv`를 만든다. 실행 파일에 컴파일러가 없다.
  - (b) 런타임에 shaderc로 컴파일한다. 지금 "셰이더는 런타임 컴파일"(루트 `CLAUDE.md`) 모델과 같고 셰이더 리로드가 쉽다.
  - 제안: **(b)로 시작**. 지금 셰이더가 C++ 문자열로 내장돼 있어 빌드 단계를 새로 만드는 것보다 바꿀 곳이 적다. 결과 SPIR-V는 디스크 캐시(소스 해시 키)에 둔다. 32비트 shaderc 라이브러리를 구할 수 있는지 V0에서 확인하고, 안 되면 (a)로 간다.
- GLSL 버전은 Vulkan용으로 `#version 450`으로 올린다. GL 백엔드가 남아 있는 동안은 같은 소스를 두 방식으로 컴파일한다: GL은 지금처럼, Vulkan은 `layout(set, binding)`·`layout(push_constant)` 블록을 매크로로 켠다.
- 모든 리소스에 `layout(set = N, binding = M)`을 명시한다. 세트 나누기(제안):

| set | 내용 | 바뀌는 빈도 |
|---|---|---|
| 0 | 뷰: ViewProjection(보정 행렬 포함), 카메라 위치, 시간, 라이트 목록 | 뷰마다 1번 |
| 1 | 재질: 디퓨즈 텍스처·샘플러, UV 타일링, 이미시브·스페큘러·미러 값 | 재질이 바뀔 때 |
| 2 | 패스 입력: G-buffer·섀도 맵·이전 패스 결과 | 패스마다 |
| 푸시 상수 | 드로우별 작은 값(모델 행렬, 노멀 행렬, 인스턴스 시작 번호) | 드로우마다 |

- 지금 개별 유니폼(`uModel`, `uView`, `uProjection` 등)은 위 표의 UBO 필드나 푸시 상수로 옮긴다. R7 인스턴싱 뒤에는 모델 행렬이 인스턴스 버퍼로 가므로 푸시 상수에는 인스턴스 시작 번호만 남는다.
- GL 백엔드에서는 set 0~2를 UBO 바인딩 포인트와 텍스처 유닛으로 대응시켜 같은 셰이더 소스를 쓴다(R6r에서 유니폼 블록으로 먼저 정리하면 V2가 쉬워진다).
- **반사(reflection) 표(결정, 2026-12-04)**: 컴파일 직후 SPIRV-Reflect로 "이름 → (set, binding, 종류)" 표를 만들어 셰이더 객체에 붙이고 SPIR-V 캐시와 함께 저장한다. 디스크립터 세트 레이아웃과 RDG 파라미터 구조체의 이름 → 번호 연결을 이 표로 만든다([06](06-render-graph.md) "파라미터 이름 → 셰이더 슬롯 자동 연결"). V0에서 SPIRV-Reflect를 32비트로 vendored할 수 있는지 함께 확인한다(헤더+C 파일 하나라 빌드는 쉬울 것으로 봄, 미확인).
- **binding 번호는 컴파일러 자동 배정(결정 갱신, 2026-12-04, 사용자 "방법 B")**: 위 "모든 리소스에 `layout(set, binding)` 명시"를 바꿔, 셰이더에는 `set`만 적고 `binding`은 shaderc 자동 배정에 맡긴다. 반사 표가 배정 결과를 읽는다. V0/V2에서 확인할 것: 자동 배정이 직접 적은 `set`을 유지하는지(유지하지 않으면 set별로 리소스를 모으는 대안 필요), 같은 이름이 셰이더마다 다른 번호를 받아도 이름 기반 연결이라 문제없음.
- **단계별 set으로 바꿈(결정, 2026-12-07, 사용자 "언리얼대로 가볼까")**: 위의 빈도별 set 표(0 뷰·1 재질·2 패스)와 "셰이더에는 `set`만 적는다"를 대체한다. 14묶음 탐침에서 glslc 자동 배정이 두 단계가 같이 쓰는 블록에 다른 binding을 줬다. 그래서 언리얼 비-bindless 경로(`ShaderCompilerCommon/Internal/SpirVShaderCompiler.inl:743-786`, `DescSetNumber = UEStage`)처럼 set을 단계별로 나눈다(정점 0, 프래그먼트 1). 소스에는 set도 binding도 적지 않고, 빌드 단계가 단계마다 반사 순서로 0..N을 매겨 SPIR-V를 고쳐 쓴다(`ChangeDescriptorBindingNumbers`). 두 단계가 같은 리소스를 쓰면 각 set에 하나씩 들어간다. 방법 B(번호는 사람이 안 적음)는 유지된다. 종류별 전역 set은 bindless로 갈 때 들인다.
- 셰이더 리로드: 에디터에서 리로드하면 → 다시 컴파일 → 그 셰이더를 쓰는 PSO 캐시 항목 무효화 → 다음 프레임에 다시 생성. 실패하면 이전 PSO를 유지하고 진단을 남긴다.

## 좌표·투영 규약 (V2)

[07](07-rhi.md) ③-8을 따른다. 요약: FCG 투영 행렬은 그대로, 백엔드별 클립 공간 보정 행렬(Vulkan은 깊이 0..1), y는 음수 높이 뷰포트, 렌더 타깃 UV·ImGui UV·리드백 행 순서는 RHI가 주는 값으로 맞춘다, 리버스 Z는 보류.

## 텍스처 포맷·sRGB (V3)

| 지금(GL) | Vulkan | 메모 |
|---|---|---|
| 디퓨즈 텍스처 `GL_SRGB8_ALPHA8`(`UHardwareRasterizer.cpp:639`) | `VK_FORMAT_R8G8B8A8_SRGB` | 지금도 sRGB로 읽으므로 그대로 대응 |
| G-buffer·중간 타깃 `GL_RGBA16F`/`GL_RGBA32F` | `R16G16B16A16_SFLOAT`/`R32G32B32A32_SFLOAT` | 그대로 대응 |
| HDR 환경맵 `GL_RGB16F`(`USkyHDRI.cpp:34`, `URasterLightingPass.cpp:527`), 3채널 32F(교육용 `UHybridPass`) | 4채널로 올림(`R16G16B16A16_SFLOAT`) | 3채널 float는 Vulkan에서 렌더·샘플 지원이 약함 |
| 깊이 `GL_DEPTH_COMPONENT24` | `D32_SFLOAT` | `D24` 계열은 일부 GPU가 지원하지 않음. 스텐실이 필요해지면 `D32_SFLOAT_S8_UINT` |
| 스왑체인 | `B8G8R8A8_SRGB` 우선 | 합성 패스가 감마를 직접 적용하면 `_UNORM`. GL 기본 프레임버퍼와 같은 밝기가 나오는 쪽으로 |

- 포맷 대응은 RHI 포맷 열거형(`ERHIPixelFormat`) 하나에서 두 백엔드로 바꾼다.
- 이미지 상하 반전 규약은 [07](07-rhi.md) ③-8 표의 "텍스처 로드" 줄.

## 리드백 (V7)

- 피킹은 지금 CPU 레이 피킹이라 GPU 리드백이 없다. 유지한다.
- 스크린샷·테스트 이미지: 렌더 타깃 → `vkCmdCopyImageToBuffer` → 호스트에서 보이는 버퍼 → 그 프레임의 펜스를 기다린 뒤 읽음. RHI `FRHIDevice::ReadbackTexture(target, callback)`처럼 비동기로 둔다. 행 순서는 항상 "위에서부터"로 맞춰 돌려준다.
- 루트 `CLAUDE.md` "통계용 리드백 금지"는 유지한다.

## ImGui 백엔드 (V5)

- `imgui_impl_opengl3` → `imgui_impl_vulkan`. 저장소의 ImGui 1.91.5와 같은 판의 `backends/imgui_impl_vulkan.*`를 가져온다(같은 판을 써야 내부 API가 맞음). `imgui_impl_glfw`는 그대로.
- ImGui는 스왑체인 이미지에 그리는 마지막 패스다(그래프 밖 또는 그래프의 마지막 External 출력). dynamic rendering을 쓰도록 초기화한다(1.91 백엔드는 `UseDynamicRendering` 지원).
- 뷰포트 텍스처 넘기기([07](07-rhi.md) "뷰포트"): `viewportTarget_`의 이미지 뷰·샘플러로 `ImGui_ImplVulkan_AddTexture`를 불러 받은 `VkDescriptorSet`을 `ImTextureID`로 넘긴다. RDG가 그 텍스처를 `SHADER_READ_ONLY_OPTIMAL`로 바꿔 둔 뒤 ImGui가 그린다. 뷰포트 크기가 바뀌어 이미지를 다시 만들면 이전 디스크립터 세트는 펜스 지연 삭제로 해제하고 새로 등록한다.
- `ImGui::Image` UV는 RHI가 주는 값으로([07](07-rhi.md) ③-8).
- RHI 모양: `FRHIDevice::GetUITextureHandle(texture) → uint64`. GL은 텍스처 이름, Vulkan은 디스크립터 세트.

## 레이 효과 백엔드 (V6, [07](07-rhi.md) 56행에서 ③으로 미룬 항목)

- 후보:
  - (a) **Vulkan 컴퓨트로 옮기기**: 지금 GLSL 430 컴퓨트(SSBO·이미지)를 SPIR-V로. 지금 BVH 순회 셰이더를 거의 그대로 쓴다.
  - (b) **`VK_KHR_ray_tracing_pipeline`/`ray_query`**: 하드웨어 BLAS/TLAS. 지원 GPU에서만 된다.
- 제안: **(a) 먼저, (b)는 그 뒤 선택 백엔드로**. 이유: (a)는 지금 백엔드와 같은 결과를 내므로 GL과 화면 비교가 된다. (b)는 결과가 달라질 수 있어 비교 기준이 없다. `IRayTracingBackend` 인터페이스와 Auto/Compatible/Compute 선택 규칙, RT off 계약(초기화·할당·업로드·드로우·디스패치·동기화 없음), 카운터 계약은 그대로 둔다.
- `UGL33RayTracingBackend`(프래그먼트 경로)는 Vulkan에서 만들지 않는다. Vulkan 1.3 장치는 컴퓨트를 항상 지원하므로 Compatible 경로가 필요 없다. 그래서 Vulkan에서 "Explicit Compatible"을 고르면 레이 효과를 끄고 이유를 `backendReason`에 남긴다(제 판단).
- BLAS 재사용은 지금처럼 AssetId·GeometryRevision 기준.

## 검증 기준

V2 실측(320×240, NVIDIA/AMD, 렌더 스레드 On/Off): 색상 채널 평균 절대 차이 0, 선형 깊이 RGB 평균 최대 0.02004/255, alpha 0, 8/255 초과 픽셀 0. 여유를 둔 게이트는 채널별 평균 절대 차이 0.05/255 이하 및 8/255 초과 픽셀 0.1% 이하다. 선형 깊이 표시는 100 단위 범위를 쓰고, 단면 음수 스케일 큐브와 별도 양면 물체를 포함한다.

- 백엔드 스위치로 같은 월드·같은 카메라를 GL과 Vulkan에서 그려 스크린샷을 비교한다. 픽셀이 완전히 같을 필요는 없고(래스터 규칙·정밀도 차이), 차이 이미지에서 모양·위치·깊이 순서·밝기가 같아야 한다. 수치 기준(예: 평균 차이, 다른 픽셀 비율 상한)은 V2에서 큐브로 재 보고 정한다.
- 기준 장면 목록(제안):
  1. 큐브 하나(투영·y 방향·깊이).
  2. 겹친 큐브 여러 개(깊이 순서, PrePass EQUAL).
  3. 음수 스케일 액터 + 양면 재질(컬링·감김).
  4. Flat·Gouraud·Phong 각각(셰이딩 단계 유지 계약).
  5. 텍스처·UV 타일링·sRGB(밝기).
  6. 여러 라이트 + 섀도 맵.
  7. HDR 환경맵.
  8. 큐브 1000개 공유 메시(업로드 1회·인스턴싱).
  9. RT on 장면(반사·그림자), RT off 장면에서 레이 백엔드 카운터 0.
  10. 게임 UI(08)와 에디터 ImGui 화면.
- validation layer 경고 0을 각 단계 확인에 넣는다.
- 기존 실제 GL 게이트(README)는 GL 백엔드에서 계속 돈다.

## GL 백엔드 제거 (V8, [00](00-index.md) 열린 질문 4 "GL 3.3 폴백 유지?"와 연결)

- 제안: V8에서 기본값을 Vulkan으로 바꾸고 GL은 **진단용 백엔드로 한동안 남긴다**. 기준 장면 전체가 두 백엔드에서 같고 몇 주 동안 Vulkan으로만 문제없이 쓰면 그때 GL 제거를 사용자에게 묻는다.
- GL 3.3 폴백(지금 계약)은 열린 질문 4의 답을 따른다. "Vulkan 전까지 유지"로 정해지면 V8에서 3.3 폴백도 같이 정리한다.
- 교육용·Deprecated 렌더러(CPU `URasterizer` 등)는 GL을 쓰지 않는 부분은 남고, GL을 쓰는 부분의 처리는 그때 정한다(열린 질문 5와 연결).
