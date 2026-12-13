#pragma once
#include <algorithm>
#include <vector>

namespace BSplineBasis {
inline int FindSpan(const std::vector<float>& knots, int count, int degree, float u) {
    if (u >= knots[count]) return count - 1;
    if (u <= knots[degree]) return degree;
    return int(std::upper_bound(knots.begin()+degree, knots.begin()+count+1, u)-knots.begin())-1;
}
inline void ComputeBasis(const std::vector<float>& knots, int span, float u, int degree, std::vector<float>& basis) {
    basis.assign(degree+1, 0.f); basis[0]=1.f;
    std::vector<float> left(degree+1), right(degree+1);
    for (int j=1;j<=degree;++j) {
        left[j]=u-knots[span+1-j]; right[j]=knots[span+j]-u; float saved=0;
        for (int r=0;r<j;++r) {
            float den=right[r+1]+left[j-r]; float temp=den==0.f?0.f:basis[r]/den;
            basis[r]=saved+right[r+1]*temp; saved=left[j-r]*temp;
        }
        basis[j]=saved;
    }
}
inline void ComputeBasisDerivs(const std::vector<float>& knots, int span, float u, int degree, std::vector<float>& values, std::vector<float>& derivs) {
    ComputeBasis(knots,span,u,degree,values); derivs.assign(degree+1,0.f);
    if (!degree) return;
    std::vector<float> lower; ComputeBasis(knots,span,u,degree-1,lower);
    for (int j=0;j<=degree;++j) {
        int i=span-degree+j;
        float a=knots[i+degree]-knots[i], b=knots[i+degree+1]-knots[i+1];
        if (j>0 && a!=0.f) derivs[j]+=degree*lower[j-1]/a;
        if (j<degree && b!=0.f) derivs[j]-=degree*lower[j]/b;
    }
}
}
