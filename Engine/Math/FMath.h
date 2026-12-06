#pragma once
#include <algorithm>
#include <cassert>
#include <cmath>
#include <vector>
#include <glm/glm.hpp>

struct FMath {
    template<class T, class U> static T Lerp(const T& a, const T& b, U alpha) { return a + alpha * (b - a); }
    template<class T> static T Clamp(T x, T min, T max) { return x < min ? min : x < max ? x : max; }
    template<class T, class U> static T CubicInterp(const T& p0, const T& t0, const T& p1, const T& t1, U a) {
        const U a2 = a*a, a3 = a2*a;
        return (2*a3-3*a2+1)*p0 + (a3-2*a2+a)*t0 + (a3-a2)*t1 + (-2*a3+3*a2)*p1;
    }
    template<class T, class U> static T CubicInterpDerivative(const T& p0, const T& t0, const T& p1, const T& t1, U a) {
        const T x = 6.f*p0+3.f*t0+3.f*t1-6.f*p1;
        const T y = -6.f*p0-4.f*t0-2.f*t1+6.f*p1;
        return x*(a*a)+y*a+t0;
    }
    template<class T> static T SmoothStep(T a, T b, T x) {
        if (x < a) return T(0); if (x >= b) return T(1);
        T f=(x-a)/(b-a); return f*f*(3.f-2.f*f);
    }
    template<class T> static T FInterpTo(T current, T target, float dt, float speed) {
        if (speed <= 0.f) return target;
        T dist=target-current; if (dist*dist < 1.e-8f) return target;
        return current+dist*Clamp(dt*speed,0.f,1.f);
    }
    template<class T> static T VInterpTo(const T& current, const T& target, float dt, float speed) {
        if (speed <= 0.f) return target;
        T dist=target-current; if (glm::dot(dist,dist) < 1.e-4f) return target;
        return current+dist*Clamp(dt*speed,0.f,1.f);
    }
    template<class T> static T UnwindDegrees(T a) { while(a>180.f) a-=360.f; while(a< -180.f) a+=360.f; return a; }
    template<class T> static bool IsNearlyEqual(T a,T b,T tolerance=T(1.e-8)) { return std::abs(a-b)<=tolerance; }
    template<class T> static T Bezier(const T& p0,const T& p1,const T& p2,const T& p3,float a) {
        float b=1.f-a; return b*b*b*p0+3.f*a*b*b*p1+3.f*a*a*b*p2+a*a*a*p3;
    }
    static float Distance(float a,float b) { return std::abs(a-b); }
    template<class T> static float Distance(const T& a,const T& b) { return glm::length(a-b); }
    template<class T> static float EvaluateBezier(const T& p0,const T& p1,const T& p2,const T& p3,int count,std::vector<T>& out) {
        assert(count>=2); float q=1.f/(count-1);
        T b=3.f*(p1-p0), c=3.f*(p2-2.f*p1+p0), d=p3-3.f*p2+3.f*p1-p0;
        T s=p0,u=b*q+c*q*q+d*q*q*q,v=2.f*c*q*q+6.f*d*q*q*q,w=6.f*d*q*q*q;
        float length=0; T old=p0; out.push_back(p0);
        for(int i=1;i<count;++i) { s+=u; u+=v; v+=w; length+=Distance(s,old); old=s; out.push_back(s); }
        return length;
    }
    template<class T> static void EvaluateBezierDeCasteljau(const T* points,int count,int tess,std::vector<T>& out) {
        assert(points && count>0 && tess>0);
        for(int i=0;i<=tess;++i) { std::vector<T> tmp(points,points+count); float u=float(i)/tess;
            for(int r=1;r<count;++r) for(int k=0;k<count-r;++k) tmp[k]=Lerp(tmp[k],tmp[k+1],u);
            out.push_back(tmp[0]); }
    }
};
