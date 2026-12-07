#pragma once
#include "FMath.h"
#include <algorithm>
#include <cmath>
#include <vector>

enum EInterpCurveMode { CIM_Linear, CIM_CurveAuto, CIM_Constant, CIM_CurveUser, CIM_CurveBreak, CIM_CurveAutoClamped };
template<class T> struct FInterpCurvePoint {
    float InVal=0; T OutVal=T(0), ArriveTangent=T(0), LeaveTangent=T(0); EInterpCurveMode InterpMode=CIM_Linear;
    FInterpCurvePoint()=default;
    FInterpCurvePoint(float in,const T& out):InVal(in),OutVal(out) {}
    bool IsCurveKey() const { return InterpMode==CIM_CurveAuto || InterpMode==CIM_CurveAutoClamped || InterpMode==CIM_CurveUser || InterpMode==CIM_CurveBreak; }
};
namespace InterpCurveDetail {
inline float ClampTangent(float p,float pt,float c,float ct,float n,float nt) {
    float pd=c-p, nd=n-c, total=n-p;
    if ((pd>=0 && nd<=0)||(pd<=0 && nd>=0)) return 0;
    float all=total/(std::max)(1.e-4f,nt-pt), prev=pd/(std::max)(1.e-4f,ct-pt), next=nd/(std::max)(1.e-4f,nt-ct);
    float alpha=pd/total, result=all; constexpr float threshold=.333f;
    if(alpha<threshold) { float bound=FMath::Lerp(all,prev,1.f-alpha/threshold); result=total>0 ? (std::min)(result,bound) : (std::max)(result,bound); }
    if(alpha>1.f-threshold) { float bound=FMath::Lerp(all,next,(alpha-(1.f-threshold))/threshold); result=total>0 ? (std::min)(result,bound) : (std::max)(result,bound); }
    return result;
}
inline float Clamped(float p,float pt,float c,float ct,float n,float nt) { return ClampTangent(p,pt,c,ct,n,nt); }
template<class T> T ClampedVector(const T& p,float pt,const T& c,float ct,const T& n,float nt,int count) {
    T result(0); for(int i=0;i<count;++i) result[i]=ClampTangent(p[i],pt,c[i],ct,n[i],nt); return result;
}
inline glm::vec2 Clamped(const glm::vec2& p,float pt,const glm::vec2& c,float ct,const glm::vec2& n,float nt) { return ClampedVector(p,pt,c,ct,n,nt,2); }
inline glm::vec3 Clamped(const glm::vec3& p,float pt,const glm::vec3& c,float ct,const glm::vec3& n,float nt) { return ClampedVector(p,pt,c,ct,n,nt,3); }
inline glm::vec4 Clamped(const glm::vec4& p,float pt,const glm::vec4& c,float ct,const glm::vec4& n,float nt) { return ClampedVector(p,pt,c,ct,n,nt,4); }
}
template<class T> struct FInterpCurve {
    std::vector<FInterpCurvePoint<T>> Points; bool bIsLooped=false; float LoopKeyOffset=0.f;
    int AddPoint(float in,const T& out) { int i=0; while(i<int(Points.size()) && Points[i].InVal<in) ++i; Points.insert(Points.begin()+i,FInterpCurvePoint<T>(in,out)); return i; }
    int MovePoint(int index,float in) { if(index<0 || index>=int(Points.size())) return index; auto point=Points[index]; Points.erase(Points.begin()+index); int i=AddPoint(in,point.OutVal); point.InVal=in; Points[i]=point; return i; }
    void Reset() { Points.clear(); }
    T Eval(float in,const T& fallback=T(0)) const {
        int n=int(Points.size()); if(!n || std::isnan(in)) return fallback;
        int last=n-1; if(in<Points[0].InVal) return Points[0].OutVal;
        int index=last;
        if(in<Points[last].InVal) { int lo=0,hi=n; while(hi-lo>1) { int mid=(lo+hi)/2; if(Points[mid].InVal<=in) lo=mid; else hi=mid; } index=lo; }
        if(index==last) { if(!bIsLooped) return Points[last].OutVal; if(in>=Points[last].InVal+LoopKeyOffset) return Points[0].OutVal; }
        bool loop=bIsLooped && index==last; const auto& p=Points[index]; const auto& q=Points[loop?0:index+1];
        float diff=loop?LoopKeyOffset:q.InVal-p.InVal;
        if(diff>0 && p.InterpMode!=CIM_Constant) { float a=(in-p.InVal)/diff; return p.InterpMode==CIM_Linear ? FMath::Lerp(p.OutVal,q.OutVal,a) : FMath::CubicInterp(p.OutVal,p.LeaveTangent*diff,q.OutVal,q.ArriveTangent*diff,a); }
        return p.OutVal;
    }
    void AutoSetTangents(float tension=0.f,bool stationary=true) {
        int n=int(Points.size()),last=n-1;
        for(int i=0;i<n;++i) {
            int prev=i==0?(bIsLooped?last:0):i-1, next=i==last?(bIsLooped?0:last):i+1;
            auto& p=Points[i]; const auto& a=Points[prev]; const auto& b=Points[next];
            if(p.InterpMode==CIM_CurveAuto || p.InterpMode==CIM_CurveAutoClamped) {
                if(stationary && (i==0 || (i==last && !bIsLooped))) p.ArriveTangent=p.LeaveTangent=T(0);
                else if(a.IsCurveKey()) {
                    float pt=bIsLooped && i==0?p.InVal-LoopKeyOffset:a.InVal, nt=bIsLooped && i==last?p.InVal+LoopKeyOffset:b.InVal;
                    T t=p.InterpMode==CIM_CurveAutoClamped ? (1.f-tension)*InterpCurveDetail::Clamped(a.OutVal,pt,p.OutVal,p.InVal,b.OutVal,nt) : (1.f-tension)*((p.OutVal-a.OutVal)+(b.OutVal-p.OutVal))/(std::max)(1.e-4f,nt-pt);
                    p.ArriveTangent=p.LeaveTangent=t;
                } else { p.ArriveTangent=a.ArriveTangent; p.LeaveTangent=a.LeaveTangent; }
            } else if(p.InterpMode==CIM_Linear) { p.LeaveTangent=b.OutVal-p.OutVal; p.ArriveTangent=a.IsCurveKey()?p.LeaveTangent:p.OutVal-a.OutVal; }
            else if(p.InterpMode==CIM_Constant) p.ArriveTangent=p.LeaveTangent=T(0);
        }
    }
};
using FInterpCurveFloat=FInterpCurve<float>;
using FInterpCurveVector=FInterpCurve<glm::vec3>;
using FInterpCurveVector2D=FInterpCurve<glm::vec2>;
