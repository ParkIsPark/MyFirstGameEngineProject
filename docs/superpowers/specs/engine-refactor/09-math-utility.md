# 계획 6. 수학 유틸리티 `FMath`

Status: **Implemented**. Basic math utilities are implemented; curve editing and general splines remain future work. The plan below is historical; see [00-index.md](00-index.md) and the audit for current scope and outstanding verification.

결정: 사용자 "우리도 매스 유틸리티 만드는게 낫겠다. UMathUtility 이렇게 해서."(2026-12-04, 고컴그 공부 스레드).

## 이름 (결정, 2026-12-04, 사용자 "FMath가 나을듯?")

- `FMath`로 한다. 처음 사용자가 말한 이름은 `UMathUtility`였지만, 이 계획의 관례(정적 헬퍼는 `F` 접두)와 언리얼을 따라 `FMath`로 정했다.
- 언리얼 근거: `Source/Runtime/Core/Public/Math/UnrealMathUtility.h:269` `struct FMath : public FPlatformMath`.

## 배경

- 지금 엔진에는 공용 수학 유틸리티가 없다. `Engine/` 아래 `.cpp` 36개 파일, 564줄(735곳)에서 `glm::`을 직접 부른다(2026-12-04 grep).
- 보간·감쇠·각도 정규화 같은 식이 필요한 곳마다 따로 쓰이면, 스플라인·커브·시퀀서·UI 애니메이션이 서로 다른 식을 갖게 된다.

## 구조

- 정적 함수만 모은 struct(인스턴스 없음). 안에서는 glm을 감싼다.
- 스칼라와 `glm::vec2/3/4`에 같은 이름으로 쓴다(템플릿, 언리얼처럼).

## 1차 함수

| 함수 | 내용 | 언리얼 근거(`UnrealMathUtility.h`, 직접 확인) |
|---|---|---|
| `Lerp(A, B, Alpha)` | 선형 보간 | `FMath::Lerp` |
| `Clamp(X, Min, Max)` | 범위 자르기 | `FMath::Clamp` |
| `CubicInterp(P0, T0, P1, T1, A)` | Hermite 보간. (2A³−3A²+1)P0 + (A³−2A²+A)T0 + (A³−A²)T1 + (−2A³+3A²)P1 | 1219 (식 1224) |
| `CubicInterpDerivative(P0, T0, P1, T1, A)` | 위 식의 A에 대한 미분(접선) | 1248 |
| `SmoothStep(A, B, X)` | 0~1로 정규화한 뒤 3x²−2x³ | 2362 |
| `FInterpTo` / `VInterpTo(Current, Target, DeltaTime, InterpSpeed)` | 프레임 독립 감쇠 보간 | 1509 / 1473 |
| 각도 정규화 | −180~180도로 접기(이 엔진 회전은 도 단위) | 951 `UnwindDegrees` |
| `IsNearlyEqual(A, B, Tolerance)` | 오차 허용 비교 | 388 |

- 3차 Bézier (결정, 2026-12-04, 사용자 "우리도 FMath에 EvaluateBezier 하나 만들자"; 두 함수 분리는 사용자 "ㅇㅇ ok"로 확정):
  - `Bezier(P0, P1, P2, P3, A)`: 점 하나. (1−A)³P0 + 3A(1−A)²P1 + 3A²(1−A)P2 + A³P3 = [A³ A² A 1]·M·[P0..P3], M 행 [−1 3 −3 1], [3 −6 3 0], [−3 3 0 0], [1 0 0 0] (ACG_C07 p.7). `CubicInterp`와 같은 꼴, 곡선 위 이동·애니메이션용.
  - `EvaluateBezier(P0, P1, P2, P3, NumPoints, OutPoints) -> 길이`: A = i/(NumPoints−1), i = 0…NumPoints−1 균일 샘플을 `OutPoints`에 추가(NumPoints = numTess + 1, 끝점 포함). 그리기용. 계수 a=P0, b=3(P1−P0), c=3(P2−2P1+P0), d=P3−3P2+3P1−P0를 한 번 구하고 전진 차분으로 덧셈만(UE `TVector::EvaluateBezier`, `Vector.h:2193-2242`). 출력은 매 프레임 버퍼 재사용을 위해 반환값이 아닌 출력 인자, 반환값은 꺾은선 길이(UE와 같음).
  - `EvaluateBezierDeCasteljau(const T* Points, int NumControlPoints, int NumTess, OutPoints)` (결정, 2026-12-04, 사용자 "ㅇㅇ 그렇게 하고"): 임의 차수 Bézier. u = i/NumTess (i = 0…NumTess, 출력 NumTess+1개)마다 제어점을 임시 배열에 복사하고, r = 1…n 단계마다 k = 0…n−r에 대해 `tmp[k] = FMath::Lerp(tmp[k], tmp[k+1], u)`(k 오름차순이라 덮어써도 됨), 남은 `tmp[0]`을 출력. 3차는 `EvaluateBezier`(전진 차분)가 더 빠르고, 이 함수는 아무 차수·수치 안정이 목적(ACG_C07 p.21–23, UE `deCasteljauSplit` `ElementBatcher.cpp:2008`).
- B-스플라인은 아래 "다음 단계: B-스플라인 `TBSpline<T, Degree>`"(2026-12-11).

## 쓰는 곳

- 스플라인 컴포넌트, 커브 에셋, 시퀀서 채널, UI 애니메이션 이징([08-game-ui.md](08-game-ui.md))의 공통 기반이다. 곡선을 화면에 그리는 방식은 아래 "곡선 그리기".

## 다음 단계: 다중 구간 곡선 `FInterpCurve<T>` (결정, 2026-12-04, 사용자 "FInterpCurveVector도 만들고 … EInterpCurveMode … 비슷하게 c0, c1(자동), c1(정할 수 있음), CIM_CurveBreak … 를 정할 수 있게 하자")

`FMath`(위) 다음에 만든다. `FMath::Lerp`·`CubicInterp` 위에 키 여러 개짜리 곡선을 올린다. 언리얼 `FInterpCurve`와 같은 구조다.

### 구성

- `FInterpCurvePoint<T>`: 키 하나. `InVal`(시간), `OutVal`(값), `ArriveTangent`, `LeaveTangent`, `InterpMode`.
- `FInterpCurve<T>`: `std::vector<FInterpCurvePoint<T>> Points`, `bIsLooped`, `AddPoint`, `MovePoint`, `Reset`, `Eval(t)`, `AutoSetTangents(Tension, bStationaryEndpoints)`.

### 키 편집 (결정, 2026-12-04)

- 곡선은 키를 하나씩 `AddPoint`해서 만든다. 다만 **끝에 붙이는 것이 아니라 `InVal`(시간) 순서 자리에 끼워 넣는다**. 그래서 어떤 순서로 추가해도 `Points`는 항상 시간순이고, 돌려주는 값은 들어간 자리 인덱스다. 같은 시간 키가 이미 있으면 그 앞에 들어간다(언리얼 `InterpCurve.h:200-206`, `Points[i].InVal < InVal`인 동안 전진).
- `MovePoint(PointIndex, NewInVal)`: 그 키를 빼고 새 시간으로 다시 정렬 삽입한다. 값·모드·접선은 보존하고 새 인덱스를 돌려준다(`:210-228`).
- `Reset()`: 키를 모두 지운다(`:232`).
- 키를 추가·이동·삭제한 뒤에는 `AutoSetTangents`를 불러 `CurveAuto`·`CurveAutoClamped` 키의 접선만 다시 계산한다. `CurveUser`·`CurveBreak` 키의 접선은 건드리지 않는다.
- 커브 에디터·스플라인 편집은 모두 이 API로 키를 바꾼다.
- 별칭: `FInterpCurveFloat`, `FInterpCurveVector`(`glm::vec3`), `FInterpCurveVector2D`(`glm::vec2`). 회전용(쿼터니언)은 쓰는 곳이 생길 때 정한다.

### 구현 기준: 언리얼 5.9 동작을 그대로 (결정, 2026-12-04, 사용자 "언리얼에 있는 대로 그 모드들에 따른 연산이나 addpoint, movepoint를 한다")

`FInterpCurvePoint`·`FInterpCurve`는 언리얼 `Source/Runtime/Core/Public/Math/InterpCurvePoint.h`·`InterpCurve.h`의 동작을 그대로 옮긴다. 아래 세부는 모두 직접 확인한 줄이다.

- **키 필드**(`InterpCurvePoint.h:58-72`):
  - `InVal`(float): 입력값, 보통 시간.
  - `OutVal`(T): 그 입력에서의 값.
  - `ArriveTangent`(T): 이 키로 들어오는 접선 = 앞 구간 곡선의 x'(1).
  - `LeaveTangent`(T): 이 키에서 나가는 접선 = 뒤 구간 곡선의 x'(0).
  - `InterpMode`: 이 키와 **다음 키 사이** 구간의 모드.
- **Eval 분기**(`InterpCurve.h:331-380`): 구간 찾기(`GetPointIndexForInputValue`) → 첫 키 앞이면 첫 값, 마지막 키 이후면(루프 아니면) 마지막 값 → `Diff` = 다음 `InVal` − 이 `InVal` → `Diff > 0 && 모드 != Constant`면 Linear는 `Lerp`, 나머지는 `CubicInterp(P0, Leave·Diff, P1, Arrive·Diff, Alpha)` → 그 밖에는 앞 키 `OutVal` 그대로. 이 마지막 경로가 Constant이고, 같은 시간 키 두 개(Diff = 0)일 때 순간 점프가 되는 경로다.
- **`AutoSetTangents` 모드별 규칙**(`InterpCurve.h:692-740`):
  - `CurveAuto`·`CurveAutoClamped`: `bStationaryEndpoints`이고 양 끝 키(루프면 마지막 키 제외)면 접선 0. 앞 키가 곡선 키면 `ComputeCurveTangent`(AutoClamped면 클램프)로 접선 하나를 구해 Arrive = Leave. 앞 키가 Linear·Constant면 앞 키의 접선을 그대로 복사(끊김 방지).
  - `Linear`: Leave = 다음 `OutVal` − 이 `OutVal`. Arrive는 앞 키가 곡선 키면 Leave와 같게, 아니면 이 `OutVal` − 앞 `OutVal`.
  - `Constant`: 접선 0.
  - `CurveUser`·`CurveBreak`: 건드리지 않는다.
- **연속성**: 이웃한 두 구간이 키의 `OutVal` 하나를 같이 쓰므로 C⁰는 구조상 항상 성립한다. 값이 끊기는 곳은 `Constant` 키나 같은 시간 키 두 개로 표현한다(언리얼과 같음). C¹는 Arrive = Leave일 때 성립한다.
- **넣지 않는 것**: G 연속성 모드(언리얼에도 없음), 에디터 연속성 검사 기능(사용자 기각).

**기각된 제안 (2026-12-04, 사용자 기각)**: 접선 설정 API(`SetTangent`/`SetTangents`)로 "`CurveUser`인데 꺾인" 상태를 막는 방식은 쓰지 않는다. 언리얼처럼 `ArriveTangent`/`LeaveTangent` 필드를 그대로 두고, 두 값을 맞추는 일은 쓰는 쪽(커브 에디터 등)이 한다. 에디터 연속성 검사(키별 C¹/G¹ 표시)도 넣지 않는다. ImGui가 그리는 곡선이고 여기 곡선은 로직상의 곡선이라 쓸 곳이 없다.

### 보간 모드 `EInterpCurveMode`

| 모드 | 연속성 | 동작 | 상태 |
|---|---|---|---|
| `Linear` | C⁰ | 두 키 사이 직선. 키에서 꺾임 | 확정 |
| `CurveAuto` | C¹ | Hermite. 접선을 이웃 키로 자동 계산(Catmull-Rom 계열, `AutoSetTangents`). 키를 옮기면 다시 계산 | 확정 |
| `CurveUser` | C¹ | Hermite. 접선을 사람이 정한다. `ArriveTangent = LeaveTangent`로 묶여 매끄럽다 | 확정 |
| `CurveBreak` | C⁰ | Hermite. `ArriveTangent ≠ LeaveTangent`를 허용해 그 키에 모서리(corner)를 만든다. 값은 이어지지만 기울기가 끊긴다 | 확정 |
| `Constant` | 불연속 | 다음 키까지 값을 유지하다 그 키에서 점프. 켜짐/꺼짐·이벤트처럼 계단식 값 | 확정(2026-12-04 "ㅇㅇ 그렇게 하고") |
| `CurveAutoClamped` | C¹ | `CurveAuto`와 같되 자동 접선을 눌러 곡선이 키 값을 넘치지(overshoot) 않음. 애니메이션에서 자주 씀 | 확정(같음) |

- `CurveBreak` 뜻: 한 키로 들어오는 접선(arrive)과 나가는 접선(leave)을 따로 정할 수 있어서, 곡선이 그 키에서 끊기지는 않지만 뾰족하게 방향을 바꾼다. 카메라 경로를 한 지점에서 급히 꺾을 때 쓴다.
- 커브 에디터(아래 "곡선 그리기")의 접선 핸들 드래그는 모드에 따라 다르다: `CurveUser`는 한쪽 핸들을 움직이면 반대쪽도 같이 움직이고, `CurveBreak`는 따로 움직인다. `CurveAuto`에서 핸들을 잡으면 `CurveUser`로 바뀐다(언리얼 커브 에디터 동작과 같게, 제 판단).

### `Eval(t)` 규칙 (언리얼과 같음)

1. 키가 없으면 기본값, 하나면 그 값.
2. 이진 탐색으로 t가 들어 있는 구간 [k, k+1]을 찾는다. 범위 밖이면 끝 키 값(루프면 감아서).
3. Δt = t_{k+1} − t_k, u = (t − t_k) / Δt.
4. **구간 앞쪽 키(k)의 모드**로 분기한다.
   - `Linear`: `FMath::Lerp(P_k, P_{k+1}, u)`.
   - Curve 계열: `FMath::CubicInterp(P_k, LeaveTangent_k · Δt, P_{k+1}, ArriveTangent_{k+1} · Δt, u)`. 접선은 "시간당 값" 단위라서 0..1로 정규화된 u에 맞추려고 Δt를 곱한다.
   - `Constant`: 보간 없이 `P_k`(언리얼은 `Diff > 0 && InterpMode != CIM_Constant` 조건 밖에서 앞 키 값을 돌려줌, `InterpCurve.h:363`).
- 미분(속도)이 필요하면 같은 분기로 `FMath::CubicInterpDerivative`를 쓰고 Δt로 나눈다(스플라인 이동 방향, 카메라 진행 방향).

### 언리얼 근거 (직접 확인, `Source/Runtime/Core/Public/Math/`)

- `InterpCurvePoint.h:16-36` `EInterpCurveMode`(주석 포함: `CIM_CurveBreak` "arrive and leave tangents are not forced to be the same, so you can create a 'corner' at this key", `CIM_CurveAutoClamped` :36 "Tangents are clamped"), `:201` `AutoCalcTangent`, `:241` `ComputeClampableFloatVectorCurveTangent`(클램프 접선).
- `InterpCurve.h`: `:30` `Points`, `:33` `bIsLooped`, `:57` `AddPoint`, `:83` `Eval`, `:138` `AutoSetTangents`, `:200-206` `AddPoint` 본문, `:210-228` `MovePoint`, `:232` `Reset`, Eval 본문 `:363` Constant 조건, `:361` `Diff`, `:365` `Alpha`, `:370` `FMath::Lerp`, `:374` `FMath::CubicInterp(PrevPoint.OutVal, PrevPoint.LeaveTangent * Diff, NextPoint.OutVal, NextPoint.ArriveTangent * Diff, Alpha)`.

### 용도

- 스플라인 컴포넌트(위치·회전·스케일 곡선), 커브 에셋, 시퀀서 채널, Timeline처럼 Tick에서 시간으로 평가하는 것, 카메라 경로.

### 확인

- 키 위에서 `Eval`이 그 키 값과 같다.
- `CurveUser`는 키 양쪽 기울기가 같고, `CurveBreak`는 다르게 줄 수 있다(커브 에디터 스크린샷).
- `CurveAuto` 곡선이 키를 모두 지나고 키에서 꺾이지 않는다.
- 키 간격이 다른 곡선(Δt가 구간마다 다름)에서도 접선 크기가 시간 단위대로 유지된다.

## 다음 단계: B-스플라인 `TBSpline<T, Degree>` (결정, 2026-12-11, 사용자 "그 쪽에 적어두고 … 계획으로 추가하라고", C09 공부 중)

`FMath`·`FInterpCurve` 다음에 둔다. 제어점이 곡선을 지나지 않는 대신, 제어점 하나가 Degree+1칸에만 영향을 주고(local control) 이음매가 자동으로 매끄러운(큐빅이면 C²) 곡선이다. `FInterpCurve`(Hermite, C¹, 키를 지남)를 대신하지 않고 옆에 둔다. 언리얼 5.7 실험 기능 `TBSpline<ValueType, Degree>`(`Source/Runtime/GeometryCore/Public/Splines/BSpline.h`)와 같은 구조다.

### 사용자 초안과 정리한 점

- 사용자 초안: 템플릿으로 ValueType·degree를 받고, d와 제어점 벡터를 입력으로 받아 만들고, 균일/비균일을 정하게 하고, 큐빅 균일은 [u³ u² u 1]·M·G_B, 비균일은 de Boor로 내부 평가 함수를 나눠 탄다. 사용자가 스스로 "만들기와 평가가 섞인 것 같다"고 짚음.
- 정리(제 판단, 언리얼과 같음): **만들기(데이터 저장)와 평가(계산)를 나누고, 평가는 de Boor 하나로 통일**한다. 종류(균일·양 끝 고정·비균일·NURBS)는 knot 벡터와 가중치만 다르고 평가 함수는 갈라지지 않는다. de Boor는 균일 knot에서도 행렬식과 같은 답을 준다(검산: knot 0~7, Degree 3, u = 3 → (p₀ + 4p₁ + p₂)/6). 균일 큐빅 행렬식은 나중에 최적화가 필요할 때만 붙인다(YAGNI).

### 이름 규약

- 템플릿 인자 `Degree`는 **차수 p**(언리얼과 같음). 강의(ACG_C09)의 d는 계수(order) = Degree + 1. 한쪽으로만 쓴다. 섞으면 knot 개수가 1씩 틀린다.
- knot 개수 = 제어점 수 + Degree + 1(언리얼 `GetExpectedNumKnots`). 곡선이 정의되는 범위는 `Knots[Degree]` ~ `Knots[제어점 수]`(언리얼 `FirstValidKnot`).

### 인터페이스 (제 판단)

```cpp
template <typename T, int Degree>
class TBSpline
{
public:
    void SetPoints(const std::vector<T>& InPoints);
    void MakeUniformKnots(bool bClamped);              // 균일 / 양 끝 Degree+1번 겹쳐 첫·끝 점을 지남
    bool SetKnots(const std::vector<float>& InKnots);  // 비균일. 개수·비감소 검사, 틀리면 false
    T Evaluate(float U) const;                         // U는 [Knots[Degree], Knots[점 수]]로 클램프
    float GetMinParam() const;
    float GetMaxParam() const;
    // 그리기용(EvaluateBezier와 같은 꼴): 균일 샘플을 OutPoints에, 반환값은 꺾은선 길이
    float Sample(int NumPoints, std::vector<T>& OutPoints) const;

private:
    int FindSpan(float U) const; // Knots[k] <= U < Knots[k+1], Degree <= k < 점 수, 이진 탐색. U = 끝값이면 k = 점 수 − 1
    std::vector<T> Points;
    std::vector<float> Knots;
};
```

- knot 만드는 방법은 세 가지: `MakeUniformKnots(false)`(0, 1, 2, …), `MakeUniformKnots(true)`(양 끝 고정, ACG_C09 p.14, `[0,0,0,0,1,1,1,1]`이면 3차 Bézier와 같음), `SetKnots`(비균일 직접 지정). 언리얼 대응: `SetKnotVector`, `SetClampedEnds`, `EParameterizationPolicy`.
- 같은 knot 값을 k번 겹치면 그 점에서 연속성이 C^(Degree−k)로 떨어진다(ACG_C09 p.13–14). 모서리를 일부러 만들 때 쓴다.

### `Evaluate(U)` — de Boor (ACG_C09 p.15–18)

```cpp
const int k = FindSpan(U);
T D[Degree + 1];
for (int j = 0; j <= Degree; ++j) D[j] = Points[k - Degree + j];   // 이 구간의 제어점 Degree+1개
for (int r = 1; r <= Degree; ++r)                                  // 층마다 점이 하나씩 줄어듦
    for (int j = Degree; j >= r; --j)
    {
        const int i = k - Degree + j;
        const float Den = Knots[i + Degree - r + 1] - Knots[i];    // 경사 구간, 층마다 짧아짐
        const float A = (Den == 0.f) ? 0.f : (U - Knots[i]) / Den; // 겹친 knot이면 0(언리얼과 같음)
        D[j] = FMath::Lerp(D[j - 1], D[j], A);
    }
return D[Degree];
```

- 안쪽 lerp는 `FMath::Lerp`(확정)를 쓴다. Bézier의 `EvaluateBezierDeCasteljau`와 같은 "lerp 반복"을 knot 간격으로 넓힌 것이다.
- 언리얼은 같은 계산을 기저함수 값(`Math::ComputeBSplineBasisFunctions`, `SplineMath.h:391`)을 먼저 구해 가중합하는 방식으로 한다. 결과는 같다.

### `ComputeBasis` — 가중치 길 (결정, 2026-12-11, 사용자 "ㅇㅇ. 그렇게 넘겨보자")

Evaluate(de Boor, 점 길) 옆에 가중치 길 함수를 같이 둔다. u 한 점에서 0이 아닌 기저함수 값 Degree+1개를 한 번에 구한다(p_{k−Degree}~p_k에 곱할 비율). 두 길은 같은 경사를 가중치에 곱하느냐 점에 곱하느냐의 차이라 결과가 같다.

```cpp
// OutBasis[0..Degree] = B_{Span-Degree}(U) ... B_{Span}(U). Span은 FindSpan 결과.
static void ComputeBasis(const std::vector<float>& Knots, int Span, float U, int Degree, std::vector<float>& OutBasis)
{
    OutBasis.assign(Degree + 1, 0.f);
    std::vector<float> Left(Degree + 1), Right(Degree + 1);
    OutBasis[0] = 1.f;
    for (int j = 1; j <= Degree; ++j)
    {
        Left[j]  = U - Knots[Span + 1 - j];
        Right[j] = Knots[Span + j] - U;
        float Saved = 0.f;
        for (int r = 0; r < j; ++r)
        {
            const float Den  = Right[r + 1] + Left[j - r];
            const float Temp = FMath::IsNearlyEqual(Den, 0.f) ? 0.f : OutBasis[r] / Den;
            OutBasis[r] = Saved + Right[r + 1] * Temp;
            Saved       = Left[j - r] * Temp;
        }
        OutBasis[j] = Saved;
    }
}
```

- 근거: UE `Math::ComputeBSplineBasisFunctions`(`GeometryCore/Public/Splines/SplineMath.h:391`, NURBS Book A2.2 BasisFuns). UE는 위치도 이 길로 구한다(`BSpline.h:1308` InterpolateWindow). 이 엔진은 위치를 `Evaluate`(de Boor)로 구하고 이 함수는 아래 용도로 쓴다.
- 위치: `TBSpline` 정적 함수 또는 `FMath::BSplineBasis`, 구현 때 정한다.
- 용도: ① 1차 미분(제어점 차이에 Degree−1 가중치, 이 함수를 Degree−1로 다시 부름, UE `SplineMath.h:644`). 카메라 진행 방향에 쓴다. ② 에디터 언덕 그래프 디버그. ③ 테스트에서 `Evaluate(U)`와 Σ OutBasis[j]·p_{Span−Degree+j} 검산.
- 확인: knot 0~7, Degree 3, Span 3, U = 3 → [1] → [1, 0] → [½, ½, 0] → [1/6, 4/6, 1/6, 0]. 모든 U에서 합 1.

### NURBS (rational, ACG_C09 p.22–23)

- 별도 알고리즘이 아니다. 가중치 배열 `Weights`를 두고, 각 점을 (w·p, w)로 바꿔 **같은 de Boor**를 돌린 뒤 앞부분을 w로 나눈다. P(u) = Σ wₖ pₖ Bₖ(u) / Σ wₖ Bₖ(u).
- 모든 w = 1이면 일반 B-스플라인. 원·타원 같은 원뿔 곡선을 정확히 표현한다(예: 2차, 3점, w₁ = √2/2 → 사분원).
- 넣는 시점은 쓸 곳(CAD 가져오기, 정확한 원호)이 생길 때. 지금은 자리만(제 판단).

### 넣지 않는 것 (제 판단)

- 균일 큐빅 전용 행렬식 분기(de Boor로 충분, 최적화가 필요할 때만).
- 보간(점을 지나는 B-스플라인, ACG_C09 p.21: 1·4·1 삼중대각 연립 + 양 끝 조건 2개). 점을 지나는 곡선은 지금 `FInterpCurve`가 맡는다. 필요해지면 "점 목록 → 제어점" 함수 하나로 더한다.
- 스플라인 컴포넌트를 B-스플라인으로 바꾸는 것. 컴포넌트는 언리얼처럼 `FInterpCurve` 기반을 유지한다.

### 확인

- knot 0~7, Degree 3, 점 4개에서 u = 3(시작)은 (p₀ + 4p₁ + p₂)/6, u = 4(끝)는 (p₁ + 4p₂ + p₃)/6. 끝값에서 범위 밖을 읽지 않는다.
- 점 수가 Degree + 1보다 적거나 knot이 없으면 `Evaluate`가 터지지 않는다(점이 없으면 기본값, 아니면 첫 점).
- 양 끝 고정 `[0,0,0,0,1,1,1,1]`의 결과가 `FMath::Bezier`와 같다.
- 모든 가중치 1인 NURBS가 일반 B-스플라인과 같다.
- 제어점 하나를 옮기면 Degree+1칸 밖의 샘플은 바뀌지 않는다.

## 곡선 그리기 (결정, 2026-12-04, 사용자 "GPU로 계산까지 하는건 아니고 CPU로 점 계산해서 정점을 버퍼에 모아서 드로우콜 보내는 … 구조")

- 곡선은 **CPU에서 점을 계산**하고, 정점을 버퍼 하나에 모아 드로우 콜로 보낸다.
- GPU 평가(정점 셰이더에서 `gl_VertexIndex`로 Bézier 평가 + 인스턴싱, 테셀레이션 isoline)는 넣지 않는다. 사용자 판단: 곡선 문제에는 YAGNI.
- `FMath::CubicInterp`의 용도는 애니메이션 값 평가다: 스플라인 이동, 카메라 경로, 커브 에셋, 시퀀서 키, UI 애니메이션, 커브 에디터 히트 테스트.
- **3D 뷰포트 스플라인 표시**: CPU에서 `FMath::CubicInterp`를 A = 0 → 1로 샘플링해 디버그 선 배치로 그린다.
- **에디터 커브 편집(ImGui)**:
  - 그리기는 `ImDrawList::AddBezierCubic`(`Engine/Editor/External/imgui/imgui.h:3102`). 안에서 적응형 de Casteljau로 나눈다(`imgui_draw.cpp:1300` `PathBezierCubicCurveToCasteljau`, 허용 오차 `ImGuiStyle::CurveTessellationTol` `imgui.h:2166`).
  - Hermite 키는 Bézier 제어점으로 바꿔 그린다: P1 = P0 + T0·Δt/3, P2 = P3 − T1·Δt/3(Δt는 두 키 사이 시간). 언리얼 `FRichCurve`와 같다(`Source/Runtime/Engine/Private/Curves/RichCurve.cpp:1356-1360`, `OneThird`·`LeaveTangent`·`ArriveTangent`).
  - 접선 핸들 드래그는 즉시 모드로: 매 프레임 핸들 위치에 `InvisibleButton` → `IsItemActive`면 마우스 이동만큼 P1/P2 이동 → 다시 그림. 언리얼 대응은 `Source/Editor/CurveEditor/`(`Private/Views/SInteractiveCurveEditorView.cpp:853` 접선 그리기, `CurveEditorDragOperation_Tangent`).
- **게임 UI에는 곡선 위젯을 만들지 않는다**: [08-game-ui.md](08-game-ui.md) "곡선 위젯은 만들지 않음" 참고.
- 언리얼 근거(직접 확인): RichCurve.cpp 1356-1360, imgui.h 3102·2166, imgui_draw.cpp 1300. `CurveEditorDragOperation_Tangent` 줄은 전달받은 내용.

## 기존 코드와의 관계

- 기존 `glm::` 호출을 한꺼번에 바꾸지 않는다. 새 코드부터 쓰고, 고치는 김에 닿는 곳만 옮긴다.
- 새 헤더·소스는 루트 `CLAUDE.md` 규칙대로 프로젝트·필터 파일 6개에 모두 등록한다.

## 확인

- `CubicInterp`가 A=0에서 P0, A=1에서 P1을 돌려주고, 끝점 접선이 T0·T1과 같다.
- `FInterpTo`가 30fps와 144fps에서 같은 시간 뒤 거의 같은 값에 닿는다.
- 각도 정규화가 190도 → −170도, −190도 → 170도를 돌려준다.

## 위치

- 다른 단계에 의존하지 않는다. 커브·스플라인·UI 애니메이션 단계보다 먼저 둔다(제안). 단계 번호는 [00-index.md](00-index.md)의 순서 표.
