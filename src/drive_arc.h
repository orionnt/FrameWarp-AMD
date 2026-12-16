#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
namespace drive {
// Fit the slope of cumulative mouse position in continuous time. Each
// report contributes its count times the integral of the regression
// weight from arrival until now. A report enters and leaves at zero
// weight, including when the mouse stops sending packets.
inline double kernel(double age, double width) {
    const double u=age/width;
    return u<1 ? (6/width)*u*(1-u) : 0;
}
template<class Report, std::size_t N>
void predict(const Report (&ring)[N], uint64_t newest, uint64_t now, double speed[2]) {
    speed[0]=speed[1]=0;
    for (unsigned n=0; newest && n+1<N && n<320; ++n,--newest) {
        const auto &a=ring[newest%N], &b=ring[(newest-1)%N];
        const double age=double(now-std::min(now,a.us));
        if (age>=32000) break;
        // Short fit for changes of direction, longer fit for slow drags.
        // No acceleration extrapolation and no speed threshold.
        const double k=.7*kernel(age,16000)+.3*kernel(age,32000);
        speed[0]+=k*double(a.sum_x-b.sum_x);
        speed[1]+=k*double(a.sum_y-b.sum_y);
    }
}
// `speed`: the quick estimate in, what to go by out. In a slow pan the smooth one above, in a quick turn the quick one.
template<class Report, std::size_t N>
void steady(const Report (&ring)[N], uint64_t newest, uint64_t now, double speed[2]) {
    double smooth[2];
    predict(ring,newest,now,smooth);
    const double rate=std::max(std::hypot(smooth[0],smooth[1]),std::hypot(speed[0],speed[1]))*1000; // counts a millisecond
    const double t=std::clamp((rate-.4)/.8,0.,1.), quick=t*t*(3-2*t);
    for (int i=0;i<2;i++) speed[i]=smooth[i]+(speed[i]-smooth[i])*quick;
}
}
