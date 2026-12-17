// Run on arm64 to exercise the reduced-argument path. No GL, assets or engine startup.
#include "../../app/src/main/cpp/engine/math.h"
#include <cstdio>
#include <limits>

int main() {
    double worst = 0;
    auto check = [&](double a) {
        worst = std::max(worst, std::fabs(ash::latticeSin(a) - std::sin(a)));
    };
    // Actual lattice angles, both signs, near the origin and far enough to use the fallback.
    ash::Rng rng(7);
    for (int i = 0; i < 30000; ++i) {
        int span = i % 2 ? 10000 : 500000;
        int x = int(rng.nextU() % (2 * span)) - span, z = int(rng.nextU() % (2 * span)) - span;
        check(x * 127.1 + z * 311.7);
    }
    // Neighbours of quadrants and half-way choices, including right at the cutoff.
    for (double q : {-40000000., -17., -1., 0., 1., 17., 40000000.}) {
        for (double bias : {0., .5}) {
            const double a = (q + bias) * 0x1.921fb54442d18p+0;
            check(a); check(std::nextafter(a, -INFINITY)); check(std::nextafter(a, INFINITY));
        }
    }
    for (double a : {-0x1p26, 0x1p26}) { check(a); check(std::nextafter(a, 0.)); }
    std::printf("lattice sine max absolute error: %.4g\n", worst);
    return worst <= 2 * std::numeric_limits<double>::epsilon() ? 0 : 1;
}
