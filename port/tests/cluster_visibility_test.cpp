#include "../render/cluster_visibility.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <random>

using nier::render::ClusterVisibility;

static bool cornerVisible(const float (&m)[4][4], const float *lo, const float *hi) {
    unsigned common = 63;
    for (unsigned i = 0; i < 8; ++i) {
        float clip[4];
        for (unsigned r = 0; r < 4; ++r)
            clip[r] = m[r][0] * (i & 1 ? hi[0] : lo[0]) + m[r][1] * (i & 2 ? hi[1] : lo[1]) +
                      m[r][2] * (i & 4 ? hi[2] : lo[2]) + m[r][3];
        const float w = clip[3];
        common &= (clip[0] < -w) | ((clip[0] > w) << 1) | ((clip[1] < -w) << 2) | ((clip[1] > w) << 3) |
                  ((clip[2] < 0) << 4) | ((clip[2] > w) << 5);
    }
    return common == 0;
}
int main() {
    const float perspective[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, -1}, {0, 0, 1, 0}};
    ClusterVisibility v(perspective);
    float wallLo[] = {-60, -30, 120}, wallHi[] = {60, 30, 125};
    assert(v.visible(wallLo, wallHi, 125, 640, 360, 80, false));
    assert(!v.visible(wallLo, wallHi, 125, 640, 360, 80, true));
    float tinyLo[] = {0, 0, 150}, tinyHi[] = {.01f, .01f, 150.01f};
    assert(!v.visible(tinyLo, tinyHi, 151, 640, 360, 80, false));
    assert(v.visible(tinyLo, tinyHi, 151, 640, 360, 0, false));
    std::mt19937 rng(0x53504143);
    std::uniform_real_distribution<float> number(-2, 2);
    unsigned visible = 0, outside = 0;
    for (unsigned trial = 0; trial < 100000; ++trial) {
        float m[4][4], lo[3], hi[3], magnitude = 1;
        for (auto &row : m)
            for (float &k : row)
                k = number(rng);
        for (unsigned i = 0; i < 3; ++i) {
            lo[i] = number(rng) * 16;
            hi[i] = lo[i] + std::abs(number(rng)) * 4;
            magnitude = std::max({magnitude, std::abs(lo[i]), std::abs(hi[i])});
        }
        const bool actual = ClusterVisibility(m).visible(lo, hi, magnitude, 640, 360, 0, false);
        const bool reference = cornerVisible(m, lo, hi);
        assert(!reference || actual);
        if (actual)
            ++visible;
        else
            ++outside;
    }
    assert(visible > 0 && outside > 0);
    std::printf("100000 projections, %u visible, %u excluded. Distant wall and subpixel bounds passed.\n",
                visible, outside);
}
