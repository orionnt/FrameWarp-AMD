#pragma once
#include "pan_clock.h"

namespace pan {
// Cumulative mouse positions are a staircase. Integrate the actual steps
// over wall time, including gaps with no report. Keep this independent of
// the game's simulation boundary so a step cannot be applied twice.
struct Slow {
    Point velocity{}, lag{};
    double travel = 0, recent = 0;
    static constexpr double window = 36000., box = 12000.;
    void add(double age, double dx, double dy) {
        const double u = age/window;
        // Slope of a least-squares line fitted to the last 36 ms of position.
        // A count enters and leaves the window with zero weight.
        const double k = 6*u*(1-u)/window;
        velocity.x += dx*k;
        velocity.y += dy*k;
        const double d = std::abs(dx)+std::abs(dy);
        travel += d;
        if (age < box) {
            lag.x += dx*(1-age/box);
            lag.y += dy*(1-age/box);
            recent += d;
        }
    }
    double weight() const {
        // Fade to the fast path on either sustained motion or a flick.
        return std::clamp(std::min((30-travel)/16.,(10-recent)/6.),0.,1.);
    }
    Point settle(Point p, Point latest) const {
        // Scale with fitted speed before the hard limit so consecutive steps
        // retain fractional motion even when a typical step exceeds one count.
        const double k = weight()/std::max({1.,std::abs(velocity.x)*9000.,std::abs(velocity.y)*9000.,
                                            std::abs(lag.x),std::abs(lag.y)});
        return {p.x+weight()*(latest.x-p.x)-k*lag.x,
                p.y+weight()*(latest.y-p.y)-k*lag.y};
    }
    void predict(double speed[2]) const {
        const double w = weight();
        speed[0] += w*(velocity.x-speed[0]);
        speed[1] += w*(velocity.y-speed[1]);
    }
};
template<class Report, std::size_t N>
Slow history(const Report (&ring)[N], uint64_t i, uint64_t now) {
    Slow s;
    for (unsigned n=0; i && n<320 && n+1<N; ++n,--i) {
        const auto &a=ring[i%N], &b=ring[(i-1)%N];
        const auto age=now-std::min(now,a.us);
        if (age>=Slow::window) break;
        s.add(double(age),double(a.sum_x-b.sum_x),double(a.sum_y-b.sum_y));
        if (s.travel>=30 || s.recent>=10) break;
    }
    return s;
}
}
