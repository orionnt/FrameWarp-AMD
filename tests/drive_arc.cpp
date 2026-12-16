#include "../src/drive_arc.h"
#include "../src/edge_limit.h"
#include <cassert>
#include <cstdio>
#include <vector>
struct Packet {uint64_t us; int64_t sum_x,sum_y;};
int main() {
    // Quantised mouse positions, including sparse packets, wrap, stops
    // and a change of direction. No game or OS input is generated.
    for (int interval : {1,2,4,8}) {
        Packet ring[128]{};
        uint64_t newest=0;
        double raw=0;
        for(int ms=1;ms<=530;++ms) {
            const int sign=ms<=200 ? 1 : ms<=400 ? -1 : 0;
            raw+=sign;
            if(ms%interval==0 && sign) {
                ++newest;
                ring[newest%128]={uint64_t(ms)*1000,int64_t(raw),-int64_t(raw)};
            }
            double speed[2];
            drive::predict(ring,newest,ms*1000,speed);
            assert(speed[0]==-speed[1]);
            if(ms>450) assert(speed[0]==0);
            if(interval<=2 && ((ms>=40 && ms<=200)||(ms>=240 && ms<=400)))
                assert(std::abs(speed[0]*1000-sign)<.02);
        }
    }
    // steady: the smooth estimate in a slow pan, the quick one in a quick turn, and no step between.
    {
        Packet pan[512]{};
        for(double rate : {.1,.3,.39}) {
            for(int i=0;i<512;i++) pan[i]={uint64_t(i)*1000,int64_t(std::llround(i*rate)),0};
            double smooth[2], out[2]={rate/1000*1.0001,0};
            drive::predict(pan,500,500000,smooth);
            drive::steady(pan,500,500000,out);
            assert(std::abs(out[0]-smooth[0])<1e-9);
        }
        for(int i=0;i<512;i++) pan[i]={uint64_t(i)*1000,int64_t(i*3),0};
        double out[2]={.0035,0};
        drive::steady(pan,500,500000,out);
        assert(std::abs(out[0]-.0035)<1e-12);
        double before=-1;
        for(double rate=.2;rate<2;rate+=.001) {
            double a[2]={rate/1000,0};
            Packet still[8]{};
            drive::steady(still,0,500000,a);
            assert(before<0||a[0]-before<6e-6);
            before=a[0];
        }
    }
    // Compare the unpredicted source, predicted source and final camera.
    // 20 ms simulation cadence, 38 ms from camera to GPU, 2x FG.
    Packet ring[512]{};
    uint64_t newest=0;
    std::vector<double> mouse,draw;
    double angle=0;
    for(int i=0;i<1200;i++) {
        const double v=i<100 ? 0 : i<300 ? .03 : i<550 ? -.03 : i<750 ? 0 : i<970 ? .006 : 0;
        angle+=v;
        const int64_t count=std::llround(angle/.03);
        if(count!=ring[newest%512].sum_x) {
            ++newest;
            ring[newest%512]={uint64_t(i)*1000,count,0};
        }
        double speed[2];
        drive::predict(ring,newest,i*1000,speed);
        mouse.push_back(count*.03);
        draw.push_back(mouse.back()+.03*speed[0]*41800);
    }
    double peak=0,peakWarp=0;
    for(int i=20;i<1160;i+=20) for(int half : {0,1}) {
        const double src=half ? (draw[i]+draw[i-20])*.5 : draw[i];
        const double target=mouse[i+38-10*half];
        const double delta=target-src;
        const double output=src+edge::limited(delta,0,0,6);
        peak=std::max(peak,std::abs(target-output));
        peakWarp=std::max(peakWarp,std::abs(delta));
    }
    assert(peak<1.e-6 && peakWarp>1.);
    printf("PASS: stops, reversal, slow sweep, packet gaps. Maximum target error %.6f degrees, largest correction %.3f degrees in test.\n",peak,peakWarp);
}
