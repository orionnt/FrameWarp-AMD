#include "../src/pan_clock.h"
#include <cassert>
#include <cstdio>
struct Report {uint64_t us; int64_t sum_x,sum_y;};
int main() {
    pan::Clock clock;
    assert(!clock.begin(1,80000,{}));
    clock.finish(1,100000,{});
    clock.finish(2,119720,{0,0});
    auto offset=clock.begin(3,130550,{1083,-1083});
    assert(offset==970);
    Report ring[8]{};
    uint64_t i=9;
    ring[7]={129550,983,-983}; ring[0]={130050,1033,-1033}; ring[1]={130550,1083,-1083};
    assert(clock.resample(ring,i,6,130550,120000,offset));
    assert(i==8 && clock.sampled.x==986 && clock.sampled.y==-986);
    clock.finish(3,139440,{1972,-1972});
    assert(clock.stats.pairs==1 && clock.stats.adjusted==0 && clock.stats.raw>0);
    assert(!clock.begin(4,149300,{})); // already evenly spaced
    clock.finish(4,159160,{});
    assert(!clock.begin(6,170000,{})); // missing real
    assert(!clock.begin(5,210000,{})); // stall
    clock.reset();
    assert(!clock.begin(5,170000,{}));
    i=9;
    assert(!clock.resample(ring,i,8,130550,0,offset));
    assert(!clock.resample(ring,i,6,130550,130000,offset));
    assert(!clock.resample(ring,i,6,140000,0,offset));
    ring[7].us=127000;
    assert(!clock.resample(ring,i,6,130550,0,offset));
    ring[7]={129550,1113,-1113};
    assert(clock.resample(ring,i,6,130550,0,offset));
    assert(clock.sampled.x<=1113 && clock.sampled.x>=1033);
    assert(pan::velocity(0,.001,0,10000,10000)==0);
    assert(pan::velocity(-.001,.001,-.0015,10000,10000)==-.0015);
    assert(std::abs(pan::velocity(.0005,.0004,.0006,10000,10000)-.00045)<1e-9);
    puts("PASS: midpoint, ring wrap, equal spacing, missing frame, stall, floor, sparse packets, stop, reversal, quantisation");
}
