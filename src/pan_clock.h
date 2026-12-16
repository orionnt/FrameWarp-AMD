#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace pan {
struct Point { double x, y; };
struct Stats {
    unsigned pairs = 0;
    double first = 0, second = 0, back = 0, raw = 0, adjusted = 0;
};

// Gate thread only. Estimate the next real gate from completed real-to-real
// intervals. Never wait for it or extrapolate input past the newest report.
struct Clock {
    uint64_t serial = 0, real = 0, mid = 0, shift = 0;
    double period = 0;
    Point previousAim{}, start{}, original{}, sampled{};
    Stats stats{};
    uint64_t begin(uint64_t id, uint64_t now, Point p) {
        if (!real || mid || id != serial + 1 || now <= real || !period ||
            now-real < period*.25 || now-real > period*.75) return 0;
        mid = now;
        original = sampled = p;
        shift = 0;
        return uint64_t(std::clamp(double(now-real)-period*.5, 0., std::min(2200.,period*.12)));
    }
    // Keep the sample within a contiguous run of fast reports. On a pause,
    // a low polling rate or a missing history, use the unmodified raw point.
    template<typename Report, std::size_t N>
    bool resample(const Report (&ring)[N], uint64_t &used, uint64_t floor,
                  uint64_t now, uint64_t floorUs, uint64_t back) {
        const auto last = ring[used%N].us;
        if (!back || last < back || last > now || now-last > 2000 || last-back < floorUs) return false;
        const uint64_t at = last-back;
        for (uint64_t hi=used; hi>floor && used-hi<32; --hi) {
            const auto &a = ring[(hi-1)%N], &b = ring[hi%N];
            if (b.us < a.us || b.us-a.us > 2000) return false;
            if (a.us > at) continue;
            if (b.us <= at) return false;
            const double t = double(at-a.us)/double(b.us-a.us);
            sampled = {double(a.sum_x)+t*(b.sum_x-a.sum_x),double(a.sum_y)+t*(b.sum_y-a.sum_y)};
            shift = back;
            used = at == a.us ? hi-1 : hi;
            return true;
        }
        return false;
    }
    void finish(uint64_t id, uint64_t now, Point p) { finish(id,now,p,p); }
    void finish(uint64_t id, uint64_t now, Point p, Point aim) {
        const double dt = now > real ? double(now-real) : 0;
        if (!real || id != serial+1 || dt < 6000 || dt > 40000 ||
            (period && std::abs(dt-period) > period*.30)) period = 0;
        else {
            if (mid && now > mid && now-mid < dt*.75 && now-mid > dt*.25) {
                const double x = (start.x+p.x)*.5, y = (start.y+p.y)*.5;
                stats.pairs++;
                stats.first += mid-real;
                stats.second += now-mid;
                stats.back += shift;
                stats.raw += std::hypot(original.x-x,original.y-y);
                stats.adjusted += std::hypot(sampled.x-(previousAim.x+aim.x)*.5,
                                             sampled.y-(previousAim.y+aim.y)*.5);
            }
            period = period ? period + .20*(dt-period) : dt;
        }
        serial = id; real = now; start = p; previousAim = aim; mid = 0;
    }
    void reset() { real = mid = 0; period = 0; }
};

// Ignore isolated count quantisation in two adjacent speed estimates.
// Blend back to the original acceleration on a decisive change of speed.
inline double velocity(double speed, double was, double predicted, double span, double before) {
    if (speed*was < 0 || speed == 0) return predicted;
    const double change = std::abs(speed-was)*std::min(span,before);
    const double weight = std::clamp((change-1.)/3.,0.,1.);
    const double mean = (speed*span+was*before)/(span+before);
    return mean + weight*(predicted-mean);
}
}
