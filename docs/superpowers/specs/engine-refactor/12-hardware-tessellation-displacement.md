# 계획 7. 하드웨어 테셀레이션·displacement, BVH 교체, GPU 클릭 선택, 포워드 반투명, 컬링

Status: **Implemented**. Vulkan tessellation, displacement, picking and translucency are implemented; see the audit for remaining checks. The plan below is historical; see [00-index.md](00-index.md) and the audit for current scope and outstanding verification.

결론: 이 엔진에는 Nanite식 구조가 필요 없다. 테셀레이션은 displacement 맵까지만 구현한다.

## 철회한 것 (2026-12-11 판 → 2026-12-12)

- 컴퓨트 테셀레이션, 저장된 분할 버퍼, VisBuffer + 컴퓨트 래스터(B안), 분할 버퍼에서 BVH 재구성, GL 백엔드 제거.
- 그래서 엔진 `CLAUDE.md`와 rendering 문서의 렌더러 규칙 문구(하드웨어 래스터 기본 경로, BasePass equal depth)는 바꿀 필요가 없다.

## 1. 하드웨어 테셀레이션 + displacement (결정)

- [계획 10](15-unreal-lighting-order.md)의 패스 순서를 유지한다. 지연 렌더링에서는 DepthPrePass와 BasePass 뒤에 조명 단계에서 그림자 깊이를 기록한다. 포워드 렌더링에서는 조명에 필요한 그림자 깊이를 BasePass 전에 기록한다.
- ShadowDepth·DepthPrePass·BasePass 파이프라인에 **테셀 변형**을 더한다(`UHardwareRasterizer.cpp:282-294`). 드로우 명령에 테셀 플래그(`FMeshDrawCommand.h:27-36`).
- 세 패스는 **같은 TCS/TES**를 쓰고 `gl_Position`을 `invariant`로 둔다. 그래야 PrePass 깊이와 BasePass equal depth가 어긋나지 않는다.
- **레벨**: 모서리 두 끝점을 화면에 투영한 길이 ÷ 목표 픽셀(8px). 같은 모서리는 이웃 패치에서도 같은 값이 나와 균열이 안 생긴다. inner = 바깥 레벨의 최댓값. 최대 변위를 고려한 뒤에도 화면 밖이거나 뒷면인 패치는 0으로 둔다. `fractional_even_spacing`을 쓴다.
- **displacement**: TES에서 `textureLod`로 높이맵을 읽어 법선 방향으로 (h − Center)·Magnitude만큼 민다. TES에는 픽셀 미분이 없으므로 밉 레벨은 쪼갠 삼각형의 화면 크기에서 직접 정한다. 높이맵은 TES에 바인딩한다.
- **패스별 레벨**: PrePass와 BasePass는 반드시 같은 레벨(같은 입력·같은 코드)이어야 equal depth가 맞는다. 그림자 깊이에도 같은 테셀레이션 변형을 쓴다.
- **머티리얼**: displacement 텍스처, `Magnitude`/`Center`(기본 4.0 / 0.5), 테셀레이션 켬 플래그.
- **RHI**: 파이프라인에 tesc/tese 단계와 패치 정점 수, `VK_PRIMITIVE_TOPOLOGY_PATCH_LIST`, `tessellationShader` 장치 기능(`RHIResources.h:88-105`, `FVulkanDevice.cpp:732` 근처). GL은 `GL_PATCHES`. 셰이더 바인딩 스크립트(`Scripts/CompileVulkanShaders.ps1`·`RemapVulkanBindings.cpp`)가 tesc/tese 단계를 다루게 한다.

**구현에서 정한 것**

점광원 여섯 면과 태양의 그림자 패스는 카메라의 투영과 내부 해상도로 모서리 레벨과 높이맵 밉을 정한다. 광원 뷰는 컬링과 깊이 기록에 쓴다. 카메라 근평면 안쪽의 모서리는 카메라까지의 거리로 투영 크기를 추정하며, 양 끝이 카메라 뒤에 있으면 최대 8단계, 그 밖에는 최대 16단계로 제한한다.

변위 방향은 같은 위치의 법선을 평균해 정규화한다. 꼭짓점 높이는 해당 위치의 첫 UV에서 읽고, 공유 모서리 위에서는 그 모서리를 처음 사용한 삼각형의 UV 두 개를 한 쌍으로 보간한다. 면 내부와 셰이딩에는 원래 UV를 쓴다. RT용 메시를 구울 때도 같은 규칙을 쓴다. Vulkan G-buffer 위치의 알파는 배경 0, 일반 표면 1, 변위 표면 `1 + |Magnitude|`로 기록해 그림자 바이어스의 상한을 정한다.

## 2. RT BVH 교체 (결정)

- `UVulkanRayTracingBackend.cpp:77-106`의 땜빵 BVH 구성을 제대로 된 구현으로 바꾼다.
- **테셀레이션 메시의 RT 처리는 구운 메시로 한다**(결정, 2026-12-12, 사용자 "② displacement를 구운 메시 … ㅇㅇ"). 화면 모양은 래스터 TES가 정한다. BVH에는 머티리얼이나 메시가 바뀔 때 한 번, 정해진 레벨로 쪼개고 displacement로 밀어 구운 메시를 넣는다. 그래서 RT 그림자·반사·GI도 솟은 모양을 기준으로 한다. 메모리와 BVH 빌드 비용이 늘어나는 것은 감수한다.
- 굽는 쪽은 TES와 **같은 변위 공식**((h − Center)·Magnitude)과 **같은 높이맵 샘플링**을 공유해 래스터와 RT의 모양을 최대한 맞춘다.
- 기각: (1) RT에서 displacement를 무시하고 원래 메시를 쓰기, (3) 레이가 높이맵을 직접 따라가기.

**구현에서 정한 것**

Vulkan에서 테셀레이션을 지원하고 RT를 켰을 때 `FRaySceneCache::Prepare`가 CPU에서 굽는다. 구운 BLAS마다 균일한 정수 레벨 N을 쓴다. 패치 모서리가 지나는 높이맵 텍셀 수의 최댓값을 올림하고 1~64로 제한한다. BLAS 하나에 삼각형 262,144개, 전체 524,288개까지 허용한다. 상한에 걸리면 먼저 나온 인스턴스부터 남은 예산에 맞게 N을 낮추고 경고한다. 원본 삼각형 수를 유지하는 레벨 1은 항상 허용하고 총량에서 뺀다. 메모리 검사의 단위는 MiB(1,048,576바이트)다. 상한 검증 장면의 패킹된 BLAS는 100 MiB 이하여야 한다. 실제 크기는 노드 수에 따라 달라진다.

메시의 AssetId와 GeometryRevision, 변위 텍스처와 높이 데이터 리비전, Magnitude, Center, 감싸기 방식, UV 타일링, 모델 변환의 스케일과 전단 성분을 기준으로 구운 메시를 재사용한다. 이동과 회전은 BLAS를 유지한다. 값을 끌어 바꾸는 동안 레벨 1로 미리 보고 값이 멈춘 다음 프레임에 원래 레벨로 굽는다. 소프트웨어 BVH는 기존 SSBO 배치를 유지하며 구간별 SAH로 만든다. 인스턴스 해시나 BLAS 구성이 바뀌면 TLAS 전체를 다시 만든다.

## 3. GPU 클릭 선택 (결정)

- G-buffer Identity 장(`UHardwareGBuffer.h:17`)에서 클릭한 1픽셀 영역을 리드백해 인스턴스 ID로 액터를 고른다. CPU `EditorEngine::PickActor`(`EditorEngine.cpp:1479-1501`)를 대체한다.
- 지금 `ReadbackTexture`(`FVulkanDevice.cpp:314`)는 텍스처를 통째로 복사한다. 영역 버전을 더한다.
- 결과는 렌더 스레드 콜백에서 게임 스레드로 넘겨 선택을 바꾼다.
- 좌표 뒤집기(`EditorEngine.cpp:1486`)가 리드백 행 순서와 맞는지 확인한다.
- **빈 곳을 클릭하면 선택을 해제한다**(사용자 확정). 지금은 빈 곳을 눌러도 선택이 유지된다.

## 4. 포워드 반투명 패스 (결정)

- 불투명 조명이 끝난 HDR SceneColor 위, EditorGrid·포스트프로세스 앞에 둔다. 지금 그래프에서는 Composite 뒤, [계획 10](15-unreal-lighting-order.md) 뒤에는 RenderReflections 뒤(언리얼처럼 반사 다음 반투명). 뒤→앞 정렬(지금 정렬 위치 `UHardwareRasterizer.cpp:109-110`), FS에서 Phong을 직접 계산하고 알파 블렌드, 깊이는 테스트만 하고 쓰지 않는다.
- RT clear glass 머티리얼은 기존 G-buffer 경로를 유지한다.
- `docs/rendering/hardware-raster-ray-effects.md:169-170`의 "Masked/general alpha blending … out of scope" 문장을 갱신한다.

## 5. 컬링 (결정)

- **거리 컬링**: `FRenderScene.cpp:176` 자리, `MaxDrawDistance`(0 = 무제한).
- **그림자 컬링**: 광원 반경 밖, 큐브 면별 절두체 밖, "그림자 안 드리움" 플래그인 것은 섀도 패스에서 뺀다.
- displacement 메시는 바운드를 `Magnitude`만큼 넓혀 컬링한다.

**구현에서 정한 것**

점광원의 `AttenuationRadius` 기본값 0은 무한 범위다. 양수 반경에서는 기존 역제곱 감쇠에 `saturate(1 − (d/r)^4)^2`를 곱하고 그림자 컬링에도 같은 반경을 쓴다.

거리 컬링된 프리미티브는 래스터 그림자도 드리우지 않는다. RT 인스턴스 집합은 전체 장면을 유지한다.

## 6. 나중 단계 (기록만)

- GPU-driven 컬링 + HZB 가림 컬링.
- Nanite식 클러스터 LOD. 고폴리 자산이 생기면 검토한다.

## 진행 순서 (제안)

1 → 3 → 4 → 5 → 2. 테셀레이션이 먼저 있어야 2에서 구울 레벨을 실제 화면과 비교해 정할 수 있다.

## 확인

- 이웃 패치 레벨이 달라도 공유 모서리에 틈이 없다.
- 테셀레이션 켠 메시에서 PrePass와 BasePass 깊이가 어긋나 생기는 구멍(z-fighting·빈 픽셀)이 없다.
- 테셀레이션 끈 머티리얼은 지금 화면과 같다.
- 클릭 선택이 지금 CPU 피킹과 같은 액터를 고르고, 빈 곳을 누르면 선택이 풀린다.
- 반투명 물체 여러 개가 카메라 거리대로 섞이고, clear glass 화면은 지금과 같다.
- displacement 메시의 RT 그림자·반사가 솟은 모양을 따른다.
- displacement로 바운드 밖까지 튀어나온 부분이 거리·절두체 컬링으로 잘리지 않는다.
