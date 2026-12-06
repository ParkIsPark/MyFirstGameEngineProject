// Build/run from repository root in a VS2022 x86 developer prompt:
// cl /nologo /utf-8 /std:c++17 /EHsc /Iinclude Test\MathUtilityTest.cpp /Fe:MathUtilityTest.exe
// .\MathUtilityTest.exe
#include "../Engine/Math/InterpCurve.h"
#include <cassert>
#include <cmath>
#include <iostream>

int main() {
    assert(FMath::CubicInterp(0.f,1.f,1.f,1.f,0.f)==0.f);
    assert(FMath::CubicInterp(0.f,1.f,1.f,1.f,1.f)==1.f);
    assert(FMath::CubicInterpDerivative(0.f,1.f,1.f,2.f,0.f)==1.f);
    assert(FMath::CubicInterpDerivative(0.f,1.f,1.f,2.f,1.f)==2.f);
    assert(FMath::UnwindDegrees(190.f)==-170.f && FMath::UnwindDegrees(-190.f)==170.f);
    float a=0,b=0; for(int i=0;i<30;++i) a=FMath::FInterpTo(a,1.f,1.f/30,1.f);
    for(int i=0;i<144;++i) b=FMath::FInterpTo(b,1.f,1.f/144,1.f);
    assert(std::abs(a-b)<1.e-2f);
    glm::vec3 p0(0,0,0),p1(1,2,0),p2(2,2,0),p3(3,0,0); std::vector<glm::vec3> samples;
    FMath::EvaluateBezier(p0,p1,p2,p3,11,samples);
    assert(samples.size()==11 && samples.front()==p0 && glm::length(samples.back()-p3)<1.e-4f);
    FInterpCurveFloat curve; curve.AddPoint(2,0); curve.AddPoint(0,0); curve.AddPoint(1,10);
    assert(curve.Points[0].InVal==0 && curve.Points[1].InVal==1 && curve.Points[2].InVal==2);
    assert(curve.Eval(.5f)==5 && curve.Eval(-1)==0 && curve.Eval(3)==0);
    curve.Points[0].InterpMode=CIM_Constant; assert(curve.Eval(.99f)==0);
    curve.Points[1].InterpMode=CIM_CurveBreak; curve.Points[1].ArriveTangent=3; curve.Points[1].LeaveTangent=4;
    int moved=curve.MovePoint(1,3); assert(moved==2 && curve.Points[moved].InterpMode==CIM_CurveBreak && curve.Points[moved].ArriveTangent==3 && curve.Points[moved].LeaveTangent==4);
    FInterpCurveFloat duplicate; duplicate.AddPoint(0,0); duplicate.AddPoint(1,10); duplicate.AddPoint(1,20); duplicate.AddPoint(2,30);
    assert(duplicate.Eval(1)==10); // UE selects the last equal key; insertion puts new equals first.
    FInterpCurveFloat automatic; automatic.AddPoint(0,0); automatic.AddPoint(1,10); automatic.AddPoint(2,0);
    for(auto& p:automatic.Points) p.InterpMode=CIM_CurveAuto;
    automatic.AutoSetTangents(); assert(automatic.Points.front().LeaveTangent==0 && automatic.Points.back().ArriveTangent==0);
    FInterpCurveVector vectorCurve; vectorCurve.AddPoint(0,p0); vectorCurve.AddPoint(1,p1); vectorCurve.AddPoint(2,p2);
    for(auto& p:vectorCurve.Points) p.InterpMode=CIM_CurveAutoClamped;
    vectorCurve.AutoSetTangents(); assert(vectorCurve.Eval(1)==p1);
    std::cout << "math utility: PASS\n";
}
