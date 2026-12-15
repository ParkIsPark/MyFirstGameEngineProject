# 계획 2-D. RHI 층 (R6r, 그리고 Vulkan 백엔드)

Status: **Implemented**. The RHI and Vulkan backend are implemented; additional resource management and shader reload remain future work. The plan below is historical; see [00-index.md](00-index.md) and the audit for current scope and outstanding verification.

결정: 사용자가 RHI 층을 계획에 넣기로 했다(2026-12-03, 고컴그 공부 스레드에서 "넘겨.").

## 원칙

- RDG·패스·패스 람다는 `vk*`/`gl*`를 직접 부르지 않는다. RHI 인터페이스만 안다.
- 언리얼 대응: `FDynamicRHI`(`Engine/Source/Runtime/RHI/Public/DynamicRHI.h:199`) ↔ VulkanRHI 구현(`FVulkanDynamicRHI`, `FVulkanDevice`, `FVulkanViewport` + 스왑체인, `FVulkanCommandListContext`).
- **범위는 최소로**: RDG와 지금 패스들이 실제로 부르는 함수만으로 시작한다. 쓰는 곳이 없는 함수는 만들지 않는다(과설계 금지).
- 선례: 레이 백엔드가 이미 인터페이스 + 구현 구조다(`Engine/Render/IRayTracingBackend.h:61` `IRayTracingBackend`, 팩토리 `IRayTracingBackendFactory`, GL 4.3 구현 `UGL43RayTracingBackend`). RHI도 같은 모양으로 만든다.

## 구성 (제안)

```
Engine/RHI/            인터페이스
  FRHIDevice           리소스(텍스처·버퍼·뷰)·셰이더·파이프라인 생성, 큐 제출
  FRHICommandList      Draw/DrawIndexed/Dispatch, 바인딩, Transition(배리어),
                       BeginRenderPass/EndRenderPass 기록
  FRHIViewport         OS 창 하나 + 스왑체인. AcquireNextImage / Present
Engine/RHI/OpenGL/     지금 GL 코드를 감싼 구현
Engine/RHI/Vulkan/     Vulkan 구현 (③단계)
```

- 플랫폼 층(창·입력 추상화)은 지금 만들지 않는다. Windows + GLFW 고정.
- 새 파일은 6개 프로젝트/필터 파일 모두에 등록한다(CLAUDE.md 계약).

## RDG와의 연결

| RDG 쪽 | RHI 쪽 |
|---|---|
| `Execute` 컴파일 단계의 실제 할당(풀) | `FRHIDevice`의 생성 함수 |
| 자동 배리어 | `FRHICommandList::Transition` (GL: `glMemoryBarrier`·FBO 전환, Vulkan: `vkCmdPipelineBarrier2` 레이아웃 전환) |
| 래스터 패스의 어태치먼트 선언(load/store op) | `BeginRenderPass/EndRenderPass` (Vulkan: `vkCmdBeginRendering` dynamic rendering) |
| 패스 람다 | 시그니처 `(FRHICommandList& RHICmdList)`, 캡처는 `P`·셰이더 핸들(`VS`·`PS`) 등 필요한 것 전부 값으로(예: `[P, VS, PS]`, [06](06-render-graph.md)). 람다는 이 커맨드 리스트로만 그린다 |
| 프레임 제출 | `FRHIDevice` 큐 제출 |
| Present | **그래프 밖**에서 `FRHIViewport::Present` |

## 뷰포트

- `FRHIViewport`는 OS 창 하나당 하나다.
- 에디터: 3D 화면은 `viewportTarget_` 텍스처다. 매 프레임 그래프에 External로 등록 → 그래프 출력으로 씀 → 셰이더 읽기 상태로 전환 → ImGui가 그 텍스처를 그림. 창의 스왑체인 이미지는 ImGui가 그린다.
- 게임: 스왑체인 이미지를 External로 등록해 Composite 패스의 출력으로 씀 → 그래프 끝에서 `PRESENT_SRC` 레이아웃으로 전환 → 그래프 밖에서 `vkQueuePresentKHR`(GL은 `SwapBuffers`).
- 이 구조는 R6의 `FViewportClient`(에디터 RT → ImGui / 게임 백버퍼)와 맞물린다.

## 순서

| 단계 | 내용 | 확인 |
|---|---|---|
| ① R6r | 얇은 RHI 인터페이스 + GL 구현. R6a에서 나눈 패스들이 GL을 직접 부르던 곳을 RHI 호출로 바꾼다. **메시 GPU 자원은 에셋이 소유**: `UMesh`가 `FMeshRenderData`(정점·인덱스 RHI 버퍼, 정점 레이아웃)를 소유하고 생성·갱신·삭제를 렌더 명령으로 한다. `UGPUMeshCache`/`FGPUMeshResource`(`Engine/Render/FGPUMeshResource.h:9`, `UGPUMeshCache.h:9`)는 없애거나 조회 수준으로 줄인다(결정, 아래 7번) | 화면 동일(스크린샷), RT off 계약 유지 |
| ② R6b | 그 RHI 위에 RDG를 올린다. GL 구현으로 검증 | [06-render-graph.md](06-render-graph.md)의 R6b 확인 기준 |
| ③ Vulkan | `Engine/RHI/Vulkan/` 구현. 백엔드 스위치(GL/Vulkan)로 같은 장면을 비교 | 두 백엔드 스크린샷 비교 |

- 그래서 R6r은 R6a 다음, R6b 앞에 둔다. 패스가 먼저 나뉘어 있어야 "패스가 부르는 GL 함수 목록"이 확정되고, 그 목록이 RHI의 최소 범위가 된다.
- 레이 효과 백엔드(`IRayTracingBackend`)를 RHI 위로 옮기는 일은 ③에서 정한다. ①에서는 기존 인터페이스를 그대로 두고, RT off 계약만 지킨다.

## ③ Vulkan 구현 결정 (사용자 결정, 2026-12-03 "ㅇㅇ 그렇게 결정으로 적도록 넘겨")

언리얼 근거 경로는 `Engine/Source/Runtime/VulkanRHI/Private/` 기준(UE 5.9).

### 1) 초기화 (`FRHIDevice` 생성 팩토리 안에 숨김)

- Vulkan 1.3 인스턴스. validation layer는 디버그 빌드에서만 켠다.
- 물리 디바이스: 1.3 dynamic rendering, synchronization2, 스왑체인/present 지원 장치 중 외장 GPU 우선.
- 큐: 그래픽 + present 겸용 큐 하나로 시작. async compute는 나중.
- 언리얼 참고: `FVulkanDynamicRHI::Init`(`VulkanRHI.cpp:484`) → `CreateInstance`(608) → `SelectDevice`(783) → `FVulkanDevice::CreateDevice`(`VulkanDevice.cpp:306`).

### 2) Frames in flight = 2

- 프레임 슬롯마다 커맨드 풀(+버퍼), 펜스, image-acquired 세마포어 하나씩.
- render-done 세마포어는 슬롯이 아니라 **스왑체인 이미지마다** 하나씩(언리얼 `VulkanViewport.h:121` `RenderingDoneSemaphores`).
- 프레임 시작 때 그 슬롯의 펜스를 기다린 뒤 커맨드 풀을 리셋한다.
- 게임 스레드는 렌더 스레드보다 최대 1프레임, 렌더 스레드는 GPU보다 최대 2프레임 앞선다.
- 지연 삭제(R7.5 (1))는 그 리소스를 마지막으로 쓴 프레임의 펜스가 끝난 뒤 실제로 지운다.

### 3) 디스크립터

- 시작: 슬롯마다 디스크립터 풀 1개, 드로우마다 세트 할당, 펜스가 끝나면 풀을 통째로 리셋. 상수(유니폼)는 슬롯마다 링 버퍼.
- 나중: R7 인스턴싱 이후 bindless로 바꾼다(언리얼 `FVulkanBindlessDescriptorManager`). `FRHICommandList` 인터페이스는 그대로 둔다.

### 4) 스레드

- 렌더 스레드가 리소스 생성, `vkQueueSubmit`, Present를 독점한다.
- 워커는 기록만 한다. (스레드 × 슬롯)마다 커맨드 풀 하나, 패스별 커맨드 버퍼에 기록(R7.5 (3)).
- 렌더 스레드가 RDG 순서대로 모아서 제출한다.

### 5) 종료와 WaitIdle

- 종료: `FlushRenderingCommands()` → 렌더 스레드 join → `FRHIDevice::WaitIdle()`(`vkDeviceWaitIdle`, 언리얼 `FVulkanDevice::WaitUntilIdle` `VulkanDevice.cpp:1611`, `PrepareForDestroy` 1517) → 리소스 파괴 → 디바이스·인스턴스 파괴.
- `WaitIdle`은 종료와 스왑체인 재생성 때만 쓴다. 평소 프레임 동기화는 펜스로 한다.

### 6) 파이프라인(PSO) 캐시 (결정, 2026-12-03 "ㅇㅇ 그렇게 해야지")

- Vulkan 파이프라인은 만들 때 셰이더 컴파일이 들어가 비싸다(수 ms~수십 ms). 그래서 한 번 만들어 공유한다.
- 캐시 키: (셰이더, 정점 레이아웃, cull/블렌드/깊이 상태, 어태치먼트 포맷). GL에서 VAO가 하던 정점 레이아웃 역할이 Vulkan에서는 파이프라인 안으로 들어가므로 키에 넣는다.
- `VkPipelineCache`를 디스크에 저장해 다음 실행의 생성 비용을 줄인다.
- 셰이더 퍼뮤테이션 번호도 PSO 캐시 키에 포함한다. Vulkan V2에서는 각 불리언 조합마다 `glslc -DGI_ON=0/1`처럼 정의를 적용해 SPIR-V를 각각 빌드하고, 해당 번호의 반사 정보와 파이프라인을 함께 연결한다.
- cull 모드는 동적 상태(`vkCmdSetCullMode`, 아래 참고 메모)로 두어 키에서 빼면 양면 재질 때문에 파이프라인 수가 늘지 않는다(R6c (1)과 연결).
- RHI 모양: `FRHIDevice::GetOrCreatePipeline(desc)`. GL 구현은 프로그램 + 상태 묶음을 같은 키로 캐시한다.

### 7) 메시 GPU 자원은 에셋이 소유 (결정, 2026-12-04, 사용자 "ㅇㅇ 그렇게 하자". 2026-12-03 "메시 캐시를 RHI 위로"를 이 구조로 바꿈)

언리얼 `UStaticMesh` 방식이다. 근거 경로는 `Engine/Source/Runtime/` 기준.

- `UMesh`가 `FMeshRenderData`(정점·인덱스 RHI 버퍼, 정점 레이아웃)를 **소유**한다. 언리얼: `UStaticMesh::FinishPostLoadInternal`(`Engine/Private/StaticMesh.cpp:9164`) → `InitResources()`(9174) → `UStaticMesh::InitResources`(5339) → `FStaticMeshRenderData::InitResources`(3204) → `FStaticMeshLODResources::InitResources`(1873).
- 생성·갱신·삭제는 모두 **렌더 명령**으로 한다.
  - Init: 로드나 `FinalizeGeometry` 때. CPU 배열을 초기 데이터로 넘긴다(언리얼 `BeginInitResource`, `RenderCore/Private/RenderResource.cpp:298`, 정점 버퍼는 `PositionVertexBuffer.cpp:234` 부근).
  - Update: `GeometryRevision`이 바뀌면.
  - Release: 에셋이 파괴되면. 펜스 기반 지연 삭제(2번, R7.5 (1)).
- 업로드가 끝난 CPU 사본은 필요 없으면 버린다. CPU 피킹·레이 BLAS·충돌처럼 CPU 데이터가 필요한 경로는 사본을 유지한다(제 판단: 기본은 유지, "버림" 플래그는 필요한 에셋에만).
- 공유는 기존 `UMesh::Resolve`로 유지한다(계획 1). 같은 ref → 같은 `UMesh` → 같은 `FMeshRenderData`. 바깥 계약("AssetId 하나에 버퍼 한 벌, 큐브 100개 → 업로드 1회")은 그대로다.
- `UGPUMeshCache`는 없애거나 `AssetId → FMeshRenderData*` 조회 수준으로 줄인다. 레이 백엔드의 BLAS 재사용(AssetId·revision 기준) 계약은 유지한다.
- Vulkan 구현 참고:
  - VAO는 없애고 정점 레이아웃은 PSO(6번)로 옮긴다.
  - 업로드: 스테이징 버퍼 → `vkCmdCopyBuffer` → `DEVICE_LOCAL` 버퍼. 스테이징 버퍼는 그 복사를 담은 프레임의 펜스가 끝난 뒤 해제한다.
  - 메모리는 큰 블록에서 서브할당한다(VMA 등).

### 8) 투영·좌표 규약 (2026-12-04, 사용자 "ㅇㅇ" — 07에 넣기로 함. 세부 방식은 아래 표시대로 제 판단·제안)

전체 이전 순서는 [10-vulkan-migration.md](10-vulkan-migration.md) V2.

**지금 코드 (2026-12-04 확인)**

- 투영 행렬은 `glm::perspective`가 아니라 코스 FCG 규약 `FTransform::MakeProjFCG`(`Engine/Rasterizer/FTransform.cpp:25`)로 만든다. n/f가 음수 z이고 맨 아래 행이 `[0 0 1 0]`이라 ndc.z는 가까운 면 +1, 먼 면 −1이다. 루트 `CLAUDE.md`가 이 규약을 함부로 바꾸지 말라고 한다.
- 하드웨어 래스터 정점 셰이더가 GL 클립 공간으로 바꾼다: `clip = -uProjection * uView * world; clip.z = -clip.z;`(`Engine/Render/Shaders/HardwareRasterShaders.h:20-21`). 그래서 GL 깊이는 −1..1, 가까울수록 작고 `glDepthFunc(GL_LESS)`(`UHardwareRasterizer.cpp:774`)다.
- 투영 생성은 `UHardwareRasterizer.cpp:811`(near = −`nearDistance`, far = −1000 고정)과 CPU `URenderer.cpp:33` 두 곳이다.
- 그래서 `GLM_FORCE_DEPTH_ZERO_TO_ONE`·`glm::perspectiveRH_ZO`는 이 엔진에 효과가 없다. 둘 다 glm의 투영 생성 함수에만 작용한다.
- `glClipControl`은 GL 4.5(또는 `ARB_clip_control`)이고 엔진은 4.3 → 3.3 순으로 컨텍스트를 잡는다(`Engine::Init`). 그래서 "GL도 0..1로 맞추기"는 지원 컨텍스트에서 보장되지 않는다.

**규약 (제 판단)**

- **FCG 행렬은 그대로 둔다.** 그 뒤에 백엔드별 "클립 공간 보정 행렬"을 한 번 곱한다. `FRHIDevice::ClipSpaceCorrection()`이 돌려주고, 카메라 투영을 만드는 한 함수(`FSceneView`의 ViewProjection 계산)만 이것을 쓴다.
  - GL: 지금 셰이더의 부호 처리(`-P`, `z = -z`)를 이 행렬로 옮긴다. 셰이더에는 부호 처리를 남기지 않는다. 그래서 셰이더 코드가 두 백엔드에서 같아진다.
  - Vulkan: GL 클립에 `z' = (z + w) / 2`(깊이 −1..1 → 0..1)를 더한 행렬.
  - 언리얼도 같은 생각이다: 투영 행렬은 API와 무관하게 만들고 RHI 쪽에서 클립 공간 차이를 맞춘다.
- **y 방향은 음수 높이 뷰포트**(Vulkan 1.1 코어, `VK_KHR_maintenance1`)로 뒤집는다(제안). 이유: 행렬 [1][1]에 −1을 곱하면 감김 순서 판정이 반대가 되어 [06](06-render-graph.md) R6c (1) "행렬식이 음수면 front face 뒤집기" 규칙에 백엔드별 예외가 생긴다. 음수 높이 뷰포트는 GL과 같은 감김 판정을 유지하므로 그 규칙을 그대로 쓴다.
- 깊이 비교는 지금처럼 가까울수록 작음(`LESS`, 지우기 값 1.0). **리버스 Z는 보류**(제 판단): Vulkan 전환과 동시에 바꾸면 화면 비교로 원인을 가르기 어렵다. 전환이 끝난 뒤 따로 정한다.

**같이 정리할 것**

| 항목 | GL | Vulkan | 처리 (제안) |
|---|---|---|---|
| 렌더 타깃 샘플링 UV 원점 | 첫 행 = 화면 아래 | 음수 뷰포트면 첫 행 = 화면 위 | 화면 공간 패스(라이팅, 합성, 후처리)가 NDC나 `gl_FragCoord`로 UV를 만들 때 RHI가 주는 `bFlipRenderTargetUV` 상수 하나로 v를 뒤집는다 |
| ImGui에 뷰포트 텍스처 표시 | `ImGui::Image(..., ImVec2(0,1), ImVec2(1,0))`(`EditorEngine.cpp:1904`) | `(0,0)-(1,1)` | UV를 RHI 뷰포트에서 받는다 |
| 스크린샷·리드백 | 행이 아래부터라 저장할 때 상하 반전 | 반전 없음 | 리드백 함수가 "위에서부터" 행 순서로 맞춰 돌려준다. 피킹은 지금 CPU 레이 피킹이라 GPU 리드백이 없다 |
| 텍스처 로드 | `stbi_set_flip_vertically_on_load`가 곳마다 다름(`URasterLightingPass.cpp:496`은 1, `UMaterial.cpp:60`은 0) | 같음 | 이미지 → 텍스처 업로드 규약을 RHI 하나로 정한다. 이전 때 이 두 곳을 같이 확인 |

- `FMath`([09](09-math-utility.md))는 glm을 그대로 감싼다. glm은 그래픽 API와 무관한 CPU 수학 라이브러리라 Vulkan에서도 유지한다. 보정 행렬도 glm으로 만든다.
- 확인: 같은 장면을 GL·Vulkan으로 그려 스크린샷이 위아래·깊이 순서·컬링까지 같음. 음수 스케일 액터와 양면 재질을 포함한 기준 장면으로 본다.

## 참고 (추천, 미확정)

- 양면 재질의 cullMode는 Vulkan 1.3 동적 상태 `vkCmdSetCullMode`로 시작하면 cull 모드마다 파이프라인을 따로 만들 필요가 없어 파이프라인 수가 줄어든다(R6c (1)과 연결). RHI에서는 `FRHICommandList::SetCullMode`로 둔다. PSO 캐시(③-6)의 키에서 cull 모드를 빼는 근거다.
