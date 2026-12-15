# 계획 8: B-스플라인 높이 곡면 랜드스케이프 (`ULandscapeComponent`)

Status: **Implemented**. B-spline landscapes and editing are implemented; landscape collision remains future work. The plan below is historical; see [00-index.md](00-index.md) and the audit for current scope and outstanding verification.

출처: 고컴그 C11 공부 중 사용자 아이디어(2026-12-12): "랜드스케이프 기능을 넣어서, 베지어 커브 만드는 함수를 이용해서 컴포넌트에서 그 값들을 조정해서 랜드스케이프를 만든다". 이어서 "B-spline 높이 곡면"으로 넣기로 함(사용자 "ㅇㅇ 그렇게 넣고"). 강의 근거: `ACG_C11_Surfaces (1).pdf` p.4–5(텐서곱 패치), p.6(패치 연속성), p.10–11(텐서곱 B-spline 곡면).

## 무엇을 만드나

컴포넌트가 **높이 제어점 격자**를 들고 있고, 값을 바꾸면 그 격자로 정의한 텐서곱 B-스플라인 곡면을 샘플링해 지형 메시를 다시 만든다.

- 지형은 X·Z 격자가 고정이고 높이(Y, 엔진 up 축)만 바뀐다. 그래서 제어점은 3D 점이 아니라 **높이 숫자 하나**다.
- Bézier 패치가 아니라 B-스플라인을 쓰는 이유:
  - Bézier는 한 제어점이 패치 전체를 움직이고, 패치를 여러 개 붙이면 이음새의 기울기 연속을 따로 맞춰야 한다(C11 p.6).
  - 3차 B-스플라인은 제어점 하나가 주변 4×4 구간에만 영향을 주고(국소 제어), 격자가 아무리 넓어도 이음새가 C²로 매끄럽다.
- 언리얼 대응: Landscape는 높이맵 기반이다. 이 계획은 높이맵 샘플을 B-스플라인 제어점으로 보는 축소판이다. 도로처럼 곡선으로 지형을 깎는 Landscape Spline은 범위 밖이다.

## 데이터 (컴포넌트 속성, 직렬화 대상)

| 속성 | 타입 | 기본값 | 뜻 |
|---|---|---|---|
| `NumX`, `NumZ` | int | 8, 8 | 제어점 격자 크기(각 4 이상) |
| `Heights` | `std::vector<float>` | 전부 0 | 제어점 높이, `NumX * NumZ`개, 행 우선 `Heights[z * NumX + x]` |
| `Spacing` | float | 1.0 | 제어점 사이 월드 거리(X·Z 공통) |
| `SamplesPerSpan` | int | 8 | 구간 하나를 몇 칸으로 쪼갤지 |
| `HeightScale` | float | 1.0 | 높이 배율 |

## 곡면 식

양 끝을 고정한 3차 open uniform knot(`[0,0,0,0,1,2,…,K,K,K,K]`)을 X·Z 양쪽에 쓴다. 그래서 곡면 모서리가 격자의 모서리 제어점을 지난다.

```
y(u, w) = HeightScale * Σa Σb  N_a(u) * N_b(w) * Heights[b][a]
```

- `N_a`는 3차 B-스플라인 기저. [09-math-utility.md](09-math-utility.md)의 `ComputeBasis(Knots, Span, U, Degree=3, OutBasis)`를 그대로 쓴다. 한 점에서 0이 아닌 기저는 4개라서 실제 계산은 4×4 = 16항이다.
- 법선은 기저의 1차 도함수로 구한다. `dy/dx = Σ N'_a(u) N_b(w) H`, `dy/dz = Σ N_a(u) N'_b(w) H`, `n = normalize(-dy/dx, 1, -dy/dz)`. 도함수 기저도 `ComputeBasis`와 같은 길에서 나온다(구현 때 `ComputeBasisDerivs`로 둘지 정한다).
- UV는 격자 전체를 [0,1]로.

```cpp
// 메시 다시 만들기 (CPU)
for (int sz = 0; sz <= SpansZ * SamplesPerSpan; ++sz)
for (int sx = 0; sx <= SpansX * SamplesPerSpan; ++sx)
{
    float u = sx / float(SamplesPerSpan);    // knot 공간
    float w = sz / float(SamplesPerSpan);
    Vertex v;
    v.position = { x(u), Evaluate(u, w), z(w) };
    v.normal   = EvaluateNormal(u, w);
    v.uv       = { u / SpansX, w / SpansZ };
    mesh->vertices.push_back(v);
}
// 격자 사각형마다 삼각형 2개 → mesh->indices
mesh->FinalizeGeometry();
```

## 엔진에 붙이는 자리

- `ULandscapeComponent : UMeshComponent`. `mesh`는 `UMesh::Resolve` 공유 캐시가 아니라 **이 액터 전용 메시**를 직접 만들어 들고 있는다([04-lecture-roadmap.md](04-lecture-roadmap.md) "곡선을 고치는 동안에는 그 액터 전용 임시 메시"와 같은 규칙).
- 속성이 바뀌면 메시를 다시 만들고 `FinalizeGeometry()`(GPU 업로드·BVH 갱신이 기존 경로를 탄다) → `MarkRenderStateDirty()`.
- 직렬화는 `Serialize(FArchive&)`에 위 속성 표를 추가한다.
- "Bake to Mesh": 04의 곡선·곡면 도구와 같은 출구로 `.mesh`를 굽는다.

## 에디터

1. 인스펙터: 격자 크기·간격·샘플 수·배율. 격자 크기를 바꾸면 기존 높이를 가능한 범위에서 보존한다.
2. 제어점 편집(첫 단계): 선택한 액터의 제어점을 뷰포트에 점으로 그리고, 점 하나를 골라 위아래로 드래그하거나 인스펙터에서 숫자로 고친다.
3. 브러시(다음 단계): 반경 안 제어점 높이를 올리기·내리기·평탄화. 언리얼 Sculpt 모드의 축소판.

## 검증

- 높이가 전부 0이면 결과가 평면이고 모든 법선이 +Y.
- 국소 제어: 안쪽 제어점 하나만 올리면, 그 점 주변 4×4 구간 밖의 정점은 높이가 정확히 그대로다.
- 모서리: 네 모서리 정점 높이 = 네 모서리 제어점 높이(open uniform knot).
- C²: 구간 경계 양쪽에서 유한 차분으로 구한 2차 도함수 차이가 허용 오차 안.
- 렌더: 언덕 하나를 올린 장면을 Vulkan으로 캡처해 눈으로 확인한다.

## 이후 (이 계획 밖)

- 계획 7(하드웨어 테셀레이션)과 합치기: 제어점 높이를 텍스처로 올리고, TES에서 같은 식으로 계산해 화면 크기에 맞춰 쪼갠다. 그러면 CPU 메시는 RT BVH·충돌용 구운 메시만 남는다.
- 높이맵 이미지 가져오기, 충돌(물리) 연결, 여러 컴포넌트를 타일로 잇기.

## 순서와 의존

- `TBSpline`의 `ComputeBasis`(09, 계획 6 다음 단계) 뒤에 둔다.
- 계획 1의 `.mesh` 굽기 경로가 있어야 Bake to Mesh가 된다.

## 사용자 답 (2026-12-12)

1. 제어점 편집은 뷰포트 드래그부터 한다(사용자 "드래그 ㄱㄱ").
2. 격자 최대 크기는 제어점 64×64(사용자 "격자 최대 크기는 그거 ㅇㅇ").
3. 충돌은 이 계획에 넣지 않고 물리를 넣을 때 같이 한다(사용자 "ㅇㅇ 그렇게 하자").
