#include "../src/slow_pan.h"
#include <cassert>
#include <cstdio>
struct R {uint64_t us; int64_t sum_x,sum_y;};
int main(){
    R ring[512]{};
    for (double rate : {.035,.065,.12,.19,.28,.5,1.5}) {
        uint64_t n=0;
        double prev=0,prevOut=0,raw=0,out=0,source=0,before=0;
        for(int j=1;j<=1000;j++){
            const int time=j*10;
            for(int i=time-9;i<=time;i++){
                const auto x=int64_t(std::round(i*rate));
                if(x!=ring[n%512].sum_x){++n;ring[n%512]={uint64_t(i)*1000,x,0};}
            }
            const double x=double(ring[n%512].sum_x);
            auto s=pan::history(ring,n,time*1000);
            auto a=s.settle({x,0},{x,0});
            assert(a.x<=x && a.x>=x-1.000001 && a.x>=prevOut-1e-6);
            double speed[]={ (x-prev)/10000,0 };
            before+=std::abs(speed[0]*44000-44*rate);
            s.predict(speed);
            source+=std::abs(speed[0]*44000-44*rate);
            raw+=std::abs(x-prev-10*rate);
            out+=std::abs(a.x-prevOut-10*rate);
            prev=x;prevOut=a.x;
        }
        printf("%.3f counts/ms mean step error %.3f -> %.3f, lead error vs 10ms slope %.3f -> %.3f counts\n",rate,raw/1000,out/1000,before/1000,source/1000);
        if(rate<.3) assert(out<raw && source<before);
        const auto idle=pan::history(ring,n,10040000);
        assert(!idle.lag.x && !idle.velocity.x);
    }
    pan::Slow flick; flick.add(100,22,0); assert(flick.weight()==0);
    pan::Slow reverse; reverse.add(6000,1,0); reverse.add(3000,-1,0);
    const auto r=reverse.settle({0,0},{0,0});
    assert(r.x>=0 && r.x<=1);
}
