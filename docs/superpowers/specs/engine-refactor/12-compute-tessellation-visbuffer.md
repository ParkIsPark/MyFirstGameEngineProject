# 계획 7. 컴퓨트 테셀레이션·컴퓨트 래스터(VisBuffer)·RT BVH 재구성

상태: **계획만**. 사용자가 "시작"이라고 하기 전에는 구현하지 않는다. 결정 기록은 [00-index.md](00-index.md). 고컴그 C10(테셀레이션) 공부 중 사용자가 정한 방향(2026-12-11)을 옮겨 둔다. 강의 매핑은 [04-lecture-roadmap.md](04-lecture-roadmap.md)의 C10 줄.

## 사용자 결정 (확정, 2026-12-11)

1. **테셀레이션은 GPU 컴퓨트로 한다.** 하드웨어 TCS/TES 단계는 쓰지 않는다(Nanite와 같은 방향). 래스터도 컴퓨트 래스터(visibility buffer, B안)로 간다.
2. **Vulkan 전용으로 간다.** GL 백엔드는 뺀다. `VK_EXT_shader_image_atomic_int64`가 필요하고, 이 PC의 RTX 5060 Ti와 RTX 2060이 지원한다.
3. **RT BVH를 같이 리팩토링한다.** 지금 BVH는 임시로 땜질한 구현이다. 테셀레이션 결과가 레이에도 반영되도록 GPU 버퍼(분할된 삼각형 목록)에서 다시 만든다.
4. **에디터 클릭 선택은 VisBuffer 기반 GPU picking으로 바꾼다.** 클릭한 픽셀 하나를 읽어 와 인스턴스 ID로 액터를 고르고, CPU 쪽 `EditorEngine::PickActor`를 대체한다.

## 프레임 순서

지금(`FSceneRenderer.cpp:325-339`): ShadowDepth → DepthPrePass → BasePass → RasterLighting → RayEffects → Composite → EditorGrid → Present.

바꾼 뒤:

| 순서 | 패스 | 내용 |
|---|---|---|
| 0 (새로) | 컴퓨트 Cull+Tessellate | 컬링 → 모서리 두 끝점만으로 화면 길이 기준 분할 레벨을 정함(이웃 삼각형이 같은 모서리에서 같은 레벨을 얻어 균열이 안 생김) → 분할 → displacement 적용 → 삼각형 목록 버퍼와 indirect 인자로 내보냄 |
| 1 | ShadowDepth | 컴퓨트 깊이 전용 래스터(점광원 큐브 6면). 참고: UE `VirtualShadowMapArray.cpp:4679` DepthOnly |
| 2+3 | VisRaster + MaterialResolve | DepthPrePass·불투명 BasePass를 대체. VisRaster는 64비트 값(깊이 32비트 + ID 32비트)을 `atomicMax`로 씀. 큰 삼각형은 하드웨어 래스터로 보냄(기준값은 UE `r.Nanite.MinPixelsPerEdgeHW=32` 참고). MaterialResolve는 무게중심과 UV 미분을 직접 계산하고 Flat/Gouraud를 재현해서 기존 G-buffer 8장(`UHardwareGBuffer.h:10-21`)에 씀 |
| 그대로 | 반투명 BasePass, RasterLighting, RayEffects, Composite, EditorGrid, Present | 바꾸지 않음 |

## 데이터·RHI에 더하는 것

- **머티리얼**: displacement 텍스처, `Magnitude`/`Center`(기본 4.0 / 0.5), 테셀레이션 켬 플래그.
- **RHI**: indirect dispatch·indirect draw, 64비트 image atomic 확장(`VK_EXT_shader_image_atomic_int64`) 확인과 활성화. GL RHI는 제거한다(결정 2).
- **RT**: BVH를 분할된 삼각형 버퍼에서 GPU로 다시 만든다(결정 3). 바뀐 지오메트리만 다시 만드는 규칙(지금 BLAS 재사용 = 지오메트리 정체성·리비전)을 테셀레이션 결과에 맞게 다시 정한다.
- **에디터**: VisBuffer 픽셀 하나 리드백(기존 비동기 `ReadbackTexture` 경로) → 인스턴스 ID → 액터. `EditorEngine::PickActor`(CPU 메시 교차)를 대체한다.

## 규칙 문서 변경 필요 (사용자 승인 사항)

아래 문구는 이 계획과 맞지 않는다. 구현 전에 사용자 승인을 받아 고친다. 이 계획 문서에서는 "변경 필요"로만 적는다.

- 엔진 `CLAUDE.md`와 `docs/rendering/hardware-raster-ray-effects.md`의 "하드웨어 래스터가 유일한 기본 경로(hardware raster primary visibility … mandatory)" 문구.
- 같은 두 문서의 "opaque BasePass uses equal depth without depth writes" 문구.
- 출처: 설계 2026-09-13 문서 14·56행, 커밋 `a68655d`.
- `EngineWithGL` 스위치, GL 게이트·GL 비교 스크립트, Test의 GL 기준 하네스도 결정 2에 따라 정리 대상이다.

## 진행 순서 (제안, 사용자 미확정)

C10 공부 스레드의 제안이다.

1. **A안**: 컴퓨트로 분할한 삼각형을 기존 하드웨어 래스터로 그린다. 분할·displacement·균열 방지·BVH 재구성을 먼저 확인하고 성능을 잰다.
2. **B안**: 그다음 VisRaster + MaterialResolve로 바꾸고, 같은 장면을 A안과 비교한다. GPU picking은 B안의 VisBuffer가 생긴 뒤에 붙인다.

## 확인

- 이웃 삼각형이 분할 레벨이 달라도 공유 모서리에 틈이 없다.
- 테셀레이션 끈 머티리얼은 지금 화면과 같다.
- B안의 G-buffer 8장이 A안(하드웨어 래스터)의 것과 같다(Flat/Gouraud 포함).
- displacement가 레이 그림자·반사에도 보인다(BVH가 분할 결과로 만들어짐).
- 클릭 선택이 지금 CPU 피킹과 같은 액터를 고른다. 빈 곳을 누르면 선택이 풀린다.
