# 계획 1. 기본 도형을 구운 `.mesh` 공유 에셋으로

Status: **Implemented**. Shared basic-shape assets and mesh resolution are implemented. The plan below is historical; see [00-index.md](00-index.md) and the audit for current scope and outstanding verification.

### 의도
언리얼 `/Engine/BasicShapes/*.uasset`처럼 기본 도형을 파일 에셋 하나로 두고, 스폰은 그 공유 에셋을 컴포넌트에 꽂기만 한다. 생성·임포트·월드 로드가 모두 "ref → 공유 에셋 → 컴포넌트" 한 경로를 탄다.

### 지금 문제 (코드 근거)
- `Engine/Editor/EditorEngine.cpp:244-247`: Add/Cube·Sphere·Plane이 매번 `UMesh::Generate*`로 새 메시를 만들고 `meshAssets_`에 넣는다. `UMesh` 생성자마다 새 `AssetId`가 붙으므로 `UGPUMeshCache`(AssetId 키) 항목·VBO가 인스턴스마다 생긴다. 같은 ref 문자열(`"Cube 1 1 1"`)을 쓰는데도 `UMesh::Resolve` 캐시를 거치지 않는다.
- `Engine/Editor/EditorEngine.cpp:385-414` `LoadMeshFile`: 임포트한 .obj/.fbx/.mesh는 `meshAssets_` 소유 인스턴스, 같은 파일을 월드 로드로 열면 `UMesh::Resolve` 캐시 인스턴스가 된다(`Engine/Mesh/UMeshComponent.cpp:33`). 같은 파일이 두 에셋이 된다.
- `Engine/Mesh/UMesh.cpp:326-333`, `EditorEngine.cpp:396-402`: FBX는 첫 파트만 남기고 나머지를 버린다.

### 사용자가 정한 것
- 기본 도형은 `.mesh`로 구워 BasicShapes에 둔다(2026-12-02, 고컴그 스레드에서 확정).

### 설계
1. **굽기**: `GenerateCube(vec3(1))`, `GeneratePlane(vec2(5))`, `GenerateSphere(1, 28, 14)`(지금 스폰 값 그대로) → `SaveBinary`로 `Engine/Content/BasicShapes/{Cube,Plane,Sphere}.mesh`를 만든다. 한 번 실행하는 굽기 도구(독립 실행 recipe, Test.vcxproj 밖)로 만들고 결과 `.mesh`를 커밋한다. `GenerateSphere` 정점 순서는 건드리지 않는다.
2. **ref와 경로 해석**: 가상 경로 `/Engine/BasicShapes/Cube.mesh`. `/Engine/` 접두사는 한 함수(예: `FEnginePaths::ResolveEngineContent`)에서 실제 파일로 푼다. 찾는 순서: cwd의 `Engine/Content` → exe 폴더 기준 상위의 `Engine/Content` → 빌드 때 `EngineRootDir`에서 박은 매크로 경로. 엔진 저장소(Test), 연결 프로젝트(cwd에 Engine 없음 → 매크로), 패키지(`Package.ps1`이 `Engine` 폴더를 통째로 복사 → cwd) 세 경우를 모두 덮는다.
3. **한 경로**: 스폰·임포트·월드 로드가 모두 `UMesh::Resolve(ref)`를 쓴다. `LoadMeshFile`은 `Resolve`로 바꾸고 `meshAssets_`와 `EditorEngine.cpp:105` delete는 없앤다. 메시 소유자는 Resolve 캐시 하나(프로세스 수명)다.
4. **FBX 여러 파트 (결정: 합치기, 2026-12-02)**: `Resolve`의 .fbx 분기(와 임포트)에서 `MergeWithSlots`로 모든 파트를 메시 에셋 하나로 묶는다. 정점·인덱스는 VBO·IBO 한 벌에 이어 붙이고, 파트마다 섹션(시작 인덱스, 인덱스 수, 머티리얼 슬롯)으로 구분한다(언리얼 스태틱 메시의 섹션, 예: 의자의 좌판 섹션·다리 섹션). `MergeWithSlots`는 이미 파트를 순서대로 이어 붙이므로 파트 하나가 곧 연속 인덱스 범위다. 섹션 표 자체(`.mesh` v2 포함)는 계획 2 R6.5에서 만들고, 그 전까지는 기존 `triMaterial` 경로로 그린다(GPU 캐시가 연속 머티리얼 드로우를 지원). (예전 월드 호환은 챙기지 않는다.)
5. **descriptor ref**: `Sphere r w h`, `Cube hx hy hz`, `Plane sx sy` 문자열 descriptor는 슬라이더(6번)와 테스트(`Resolve("Cube")` 등)가 쓰므로 계속 절차 생성으로 풀린다. **예전 월드·저장 형식 호환은 챙기지 않는다**(사용자, 2026-12-02): 이전·버전 분기 코드를 넣지 않고, 저장소 안 월드 파일과 테스트 픽스처만 새 형식에 맞춰 다시 만든다.
6. **도형 파라미터 슬라이더 (결정: A, 2026-12-02)**: 구·큐브·평면 모두 같은 방식이다. 구운 에셋(`/Engine/BasicShapes/*.mesh`)을 쓰는 액터에서도 Details에 생성 파라미터 슬라이더를 띄운다(지금은 `EditorEngine.cpp:1565-1581`에서 ref가 `Sphere …`일 때 구만 뜬다).
   - 슬라이더를 움직이면 그 액터만 그 값의 절차 생성 ref(`Sphere r w h`, `Cube hx hy hz`, `Plane sx sy`)로 바뀐다. 같은 값을 쓰는 액터끼리는 Resolve 캐시로 메시 하나를 공유한다.
   - 값을 기본값(Sphere 1·28·14, Cube 1·1·1, Plane 5·5)으로 돌리면 구운 에셋 ref로 되돌린다.
   - 드래그 중 매 프레임 새 값이 캐시에 쌓이는 것은 빌더가 처리한다(예: 드래그 중엔 미리보기용 한 개를 고쳐 쓰고 놓을 때 Resolve).
   - 버린 대안: B(놓을 때 값마다 .mesh로 구워 저장: 파일이 쌓이고 저장 위치 문제), C(대표 분할값 몇 개만 구워 고르기: 세밀한 조절 불가).
   - **파라미터 vs 트랜스폼 구분**: 트랜스폼(Scale)으로 큐브를 직사각형으로 늘리면 model 행렬만 바뀌고 VBO·AssetId는 그대로다(공유 유지, 업로드 없음). 생성 파라미터를 바꿀 때만 새 메시(새 AssetId·VBO)가 생긴다. Details UI에서 두 영역을 나눠 표시하고 툴팁으로 "공유 메시를 바꿈 / 이 액터의 배치만 바꿈"을 알린다. 큐브·평면은 크기 파라미터가 스케일과 결과가 비슷하지만, UV가 크기에 맞춰 다시 펴지는지(타일링)와 공유 여부가 다르다.
7. **원본 FBX 보관**: 제안은 두지 않음. 도형의 원본은 생성 코드이고 굽기 도구로 다시 만들 수 있다.
8. **파일이 없을 때**: `UMesh::Resolve` 안에서 경고를 남기고 같은 값의 절차 생성으로 대신한다(월드 로드 때도 빈 액터가 생기지 않게). 확인 기준 4번은 폴백 경고가 없고 실제 파일을 찾았는지까지 본다.
9. **문서**: 루트 `CLAUDE.md`의 "Add / Cube calls `EditorEngine::AddActor`, builds a `UMesh::GenerateCube` component" 문장과 README의 같은 설명을 새 경로(`/Engine/BasicShapes/Cube.mesh` 공유 에셋)로 고친다.

### 확인 기준
- 큐브 100개 스폰 → `UGPUMeshCache` geometry 업로드 1회(Stats). (R6r 뒤에는 GPU 버퍼를 `UMesh`가 소유한 `FMeshRenderData`가 갖는다([07-rhi.md](07-rhi.md) ③-7). 공유 단위는 그대로 `Resolve`가 준 `UMesh` 하나다.)
- 세 도형이 바꾸기 전과 같게 보이는 스크린샷(에디터 뷰포트).
- 저장 → 다시 열기 → 같은 공유 에셋으로 풀림.
- 패키지·연결 프로젝트에서 BasicShapes 경로가 풀림.

### 상태
- 설계 확정(1~9) + 검토 보강(1-a~1-e). 구현은 사용자가 시작하라고 할 때.

### Neon 검토 반영 (2026-12-02, 계획 1 보강)
- **1-a 캐시 키 정규화(차단)**: `CopyEditorAssetToContent`는 절대 경로(`fs::absolute`, `Engine/Editor/FEditorAssetWorkflow.cpp:275`)를 돌려주고 기존 월드는 `Content/...` 상대 경로를 쓴다. `Resolve`는 원시 문자열을 키로 쓰므로(`Engine/Mesh/UMesh.cpp:290`) 같은 파일이 두 에셋이 된다. 파일 ref는 조회 전에 정규화한다: `/Engine/...` 가상 경로 또는 프로젝트 기준 상대 경로(`generic_string`, `/` 구분), 키는 소문자. 임포트가 저장하는 `meshRef`도 `Content/...` 상대 경로로 맞춘다.
- **1-b FBX 노드 변환(차단)**: `UFbxImporter::Load`(`Engine/Import/UFbxImporter.cpp:76-94`)는 `mRootNode`를 순회하지 않고 노드 변환을 적용하지 않는다. 파트를 합치기 전에 `aiProcess_PreTransformVertices`(또는 노드 순회로 변환 굽기)를 넣는다. `Test/main.cpp:309-338`의 `box.fbx` 게이트 결과를 확인한다. `Resolve`의 .fbx 분기는 병합 후 `parts`를 모두 해제한다(`MergeWithSlots`는 입력을 지우지 않음).
- **1-c 슬롯 텍스처 리로드(차단)**: `LoadBinary`·`MergeWithSlots`는 `materials` 슬롯을 채우고, 렌더러는 슬롯이 있으면 `materials[i]`만 읽는다(`Engine/Render/FRenderScene.cpp:118-134`). 그런데 `EditorEngine::LoadWorld`는 `mesh->material`만 텍스처를 다시 읽는다(`Engine/Editor/EditorEngine.cpp:212-215`). 텍스처 로드를 `Resolve` 시점(메시 로드 직후, 모든 슬롯)으로 옮겨 한 곳에서 한다.
- **1-d 엔진 루트 매크로(차단)**: `$(EngineRootDir)`는 끝이 `\`라 `ENGINE_ROOT_DIR="$(EngineRootDir)"`가 따옴표를 깨뜨린다. `$(EngineRootDir.TrimEnd('\').Replace('\','/'))`처럼 정리한 값을 넣는다.
- **1-e 굽기 도구·새 파일 위치(차단)**: 굽기 도구는 `Test/` 밖(`Tools/BakeBasicShapes`)에 둔다. `Test/RunStandaloneTests.ps1:48-51`은 `Test/*.cpp`의 `main`을 자동 실행하므로 그 안에 두면 매번 `.mesh`를 덮어쓴다. `FEnginePaths`는 `Engine/Core`에 두고 6개 프로젝트/필터 파일에 등록한다(Editor에 두면 GameEngine·단독 테스트가 깨진다).
- **폴백(권고)**: 파일이 없을 때의 절차 생성 폴백은 `Resolve` 안에 둔다. 확인 기준 4번은 폴백 경고가 없고 `FEnginePaths`가 실제 파일을 찾았는지까지 본다. 패키지 Game exe를 더블클릭하면 cwd가 `bin/`이라 "exe 상위의 `Engine/Content`" 단계에서 풀린다.
- **슬라이더 기본값(권고)**: `EditorEngine.cpp:1568`의 기본 `sw=32, sh=16`을 구운 값 `28, 14`로 맞추고, 1584-1585의 Cube 안내 문구를 새 슬라이더로 바꾼다.
- **nullptr 캐시(권고)**: `Resolve`는 실패(nullptr)도 영구 캐시한다(`UMesh.cpp:338`). nullptr는 캐시하지 않고, 같은 경로 재임포트(덮어쓰기) 때는 그 키를 무효화해 새 에셋으로 다시 읽는다.
- **`.mesh` 분류(권고)**: Content Browser `Classify`(`Engine/Editor/FEditorAssetWorkflow.cpp:126`)에 `.mesh`를 Mesh로 추가.
- 검토가 확인한 안전 영역: 컴포넌트의 `mesh`는 비소유 포인터라 `meshAssets_` 제거 후에도 Undo/PIE/클립보드에서 dangling이 없다. `UGPUMeshCache`는 렌더러 소유이고 `Shutdown`에서 비운다. 단일 머티리얼 `.mesh`는 `triMaterial`이 비어 1드로우 계약을 지킨다. 기존 descriptor 테스트·월드는 그대로 풀린다.
