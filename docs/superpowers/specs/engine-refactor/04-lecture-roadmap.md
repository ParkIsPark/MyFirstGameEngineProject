# 계획 3. 강의 기반 기능 로드맵 (고컴그 목차 → 엔진 기능)

상태: 재료 정리만(구현 보류). 결정 기록은 [00-index.md](00-index.md). 고컴그 스레드에서 나온 매핑(2026-12-02)을 옮겨 둔다. 각 항목은 시작할 때 따로 설계한다. 강의 번호는 `3-2/Advanced_Computer_Graphics/Course_material/`의 ACG_Cxx 목차다(쪽 범위는 각 항목 설계 때 PDF로 확인).

### C03 파이프라인 개념의 Vulkan 대응
| C03 (OpenGL) | Vulkan |
|---|---|
| VBO, `glVertexAttribPointer` | `VkBuffer` + `VkVertexInputAttributeDescription` |
| uniform | Uniform Buffer + 디스크립터 셋, 작은 값은 push constant |
| 런타임 GLSL 문자열 컴파일 | GLSL을 미리 SPIR-V로 컴파일 |
| 상태 머신(`glEnable` 등) | 파이프라인 객체(`VkPipeline`)에 미리 굽기 |

C12(GLSL)는 Vulkan 셰이더도 GLSL로 쓰므로 그대로 쓴다. 실습 Vulkan 01~03이 Vulkan 백엔드의 뼈대다.

### 목차별 엔진 기능
| 강의 | 엔진 기능 | 이어지는 곳 |
|---|---|---|
| C02 조명·투영 | 라이팅 패스(Phong/Lambert)·카메라 행렬 | Vulkan 첫 목표 "삼각형 → 메시 → 라이팅"의 검증 기준 |
| C05~C09 곡선(Hermite, Bézier, B-spline, NURBS) | `USplineComponent`(De Casteljau / De Boor), 카메라 레일·경로 배치, 에디터 제어점 드래그. 게임 UI: C05 SDF 원·고리·원형 게이지, C06~07 커브로 UI 이징([08](08-game-ui.md)) | C15~16 호 길이 재매개변수화(일정 속도 이동) |
| C11 곡면·세분 곡면 | 메시 도구: 곡면 패치 → 메시, Subdivision. B-스플라인 높이 곡면 랜드스케이프([13](13-bspline-landscape.md), 계획 8) | 결과는 계획 1의 `.mesh`로 굽기 |
| C08 지오메트리 셰이더 | 법선 시각화 디버그 뷰 | |
| C10 테셀레이션 | 하드웨어 TCS/TES + displacement 맵(화면 길이 기준 모서리 레벨, 세 깊이 패스가 같은 TCS/TES). 함께: RT BVH 교체, G-buffer Identity 기반 GPU 클릭 선택, 포워드 반투명, 거리·그림자 컬링(결정, 2026-12-12) → [12](12-hardware-tessellation-displacement.md) | 계획 7 |
| C13~C14 영상 처리 | 포스트 프로세스 패스(블러, 경계 검출, 히스토그램 자동 노출). 설정값은 포스트프로세스 볼륨으로([05](05-render-features.md), 결정), 패스 체인은 계획 9([14](14-postprocess-chain.md)), 게임 UI 배경 블러([08](08-game-ui.md)) | 컴퓨트 셰이더, 기존 `UPostProcessFilter` |
| C14-2 FBO | 기존 G-buffer / `FRenderTarget`, 월드 공간 UI([08](08-game-ui.md)) | Vulkan 오프스크린 렌더 패스 + 프레임버퍼, 계획 2 R6 |
| C15~C16 보간·쿼터니언 | Transform 회전을 쿼터니언 + Slerp로 | 스플라인 이동 |
| C17~C18 키프레임·FFD·모핑 | 타임라인/시퀀서(키프레임 트랙), FFD 변형기, 모프 타깃 | |
| C19~C20 계층·FK·IK | 스켈레톤 + 본 계층, FK 포즈, IK 솔버(CCD, Jacobian) | |
| C21~C22 리타기팅·블렌딩 | 애니메이션 블렌드(걷기↔달리기), 리타기팅 | |
| C23~C24 사람 | 스키닝(본 행렬 SSBO, 정점 셰이더 가중합), 얼굴 블렌드 셰이프 | 계획 2 R7 인스턴스/SSBO 구조 |
| C25 동역학 | `UPhysicsWorld` 강체 확장(관성 텐서, 충돌 응답, 스프링-댐퍼, 파티클), 고정 틱은 검토 후 보류, 가변 스텝으로 결정(계획 2 R1·R3, [02](02-loop-tick-components.md)) | 계획 2 R3 Pre/Post Physics 그룹 |
| C26 유체 | 컴퓨트 기반 SPH 또는 격자 유체(선택) | |
| Class 15 PBR | 라이팅을 Cook-Torrance BRDF로, Sky HDRI로 IBL | 기존 `USkyHDRI` |
| C27~C29 레이 트레이싱·BVH | 기존 `RayTracing/`, `Acceleration/`; BVH는 피킹·충돌에도 | Vulkan RT 확장의 BLAS/TLAS |

### 후보: 곡선 기반 오브젝트 생성과 기본 도형 늘리기 (사용자 아이디어, 2026-12-02)
- **곡선 → 메시 생성기**: C05~C09 곡선(`USplineComponent`)을 입력으로 메시를 만든다. 후보: 회전체(Lathe, 프로파일 곡선을 축으로 회전), 스윕(Sweep/Extrude along path, 단면을 경로 곡선을 따라 이동), 로프트(Loft, 단면 곡선 여러 개 사이를 잇기), 튜브(경로 + 반지름).
- **기본 도형 늘리기**: 블렌더 Add Mesh처럼 원기둥(Cylinder), 원뿔(Cone), 토러스(Torus), 캡슐(Capsule), 아이코스피어(Icosphere) 등. 에디터 Add 메뉴에 같은 방식으로 붙인다.
- **계획 1 경로와 맞물리는 방식**: 모두 "생성 파라미터 → descriptor ref → `UMesh::Resolve` 공유 캐시"를 탄다. 기본 도형은 `Cylinder r h seg`처럼 descriptor를 추가하고, 기본값은 `/Engine/BasicShapes/*.mesh`로 굽는다(계획 1의 굽기 도구에 한 줄씩 추가). Details 슬라이더는 계획 1-6(A)과 같다: 값을 바꾸면 그 액터만 descriptor ref로, 같은 값끼리 공유, 기본값이면 구운 에셋.
- **곡선 기반은 입력이 숫자 몇 개가 아니라 제어점 목록**이라 descriptor 문자열에 담기 어렵다. 제안: 생성 결과를 `.mesh`로 구워(에디터 "Bake to Mesh") 프로젝트 `Content/`에 저장하고 그 경로를 ref로 쓴다. 곡선을 고치는 동안에는 그 액터 전용 임시 메시(공유 안 함)를 다시 만들고, 굽기를 누르면 공유 에셋이 된다. 언리얼 Procedural Mesh → Static Mesh 변환과 같은 흐름이다.
- C11 곡면·세분 곡면 메시 도구도 같은 "Bake to Mesh" 출구를 쓴다.

### 우선순위 제안 (Vulkan 리팩토링 관점)
1. Vulkan 01~03 + C03: 메시, 유니폼, 텍스처, 깊이
2. C14-2: 오프스크린, G-buffer
3. C02 + PBR: 라이팅
4. C13~14: 포스트 프로세스
5. C25 + 계획 2 Tick 구조: 물리
6. 애니메이션(스키닝)과 곡선 도구

계획 2(R0~R8)는 이 순서의 1번보다 앞에 둔다. 루프·틱·FScene 구조가 먼저 잡혀야 Vulkan 백엔드가 렌더러 층에만 붙는다.
