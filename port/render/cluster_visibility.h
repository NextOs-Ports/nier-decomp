#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

namespace nier::render {

// Clip-space half planes for a D3D projection. A linear function is maximal
// at its supporting corner, so each cluster needs one dot per plane.
class ClusterVisibility {
    struct Row {
        float c[4]{};
        float upper(const float *lo, const float *hi) const {
            return c[0] * (c[0] < 0 ? lo[0] : hi[0]) + c[1] * (c[1] < 0 ? lo[1] : hi[1]) +
                   c[2] * (c[2] < 0 ? lo[2] : hi[2]) + c[3];
        }
    };
    Row rows_[4], planes_[6];
    float error_[6]{};

  public:
    explicit ClusterVisibility(const float (&m)[4][4]) {
        for (unsigned i = 0; i < 4; ++i)
            std::copy_n(m[i], 4, rows_[i].c);
        for (unsigned p = 0; p < 6; ++p) {
            const unsigned axis = p / 2;
            for (unsigned j = 0; j < 4; ++j) {
                const float w = p == 4 ? 0.f : m[3][j];
                planes_[p].c[j] = (p & 1) ? w - m[axis][j] : w + m[axis][j];
                error_[p] += std::abs(w) + std::abs(m[axis][j]);
            }
            // Bound the rounding of the original separate clip-row products,
            // the plane coefficients and their dot. Keep borderline geometry.
            error_[p] *= 16 * std::numeric_limits<float>::epsilon();
        }
    }

    // Menor w de recorte da caixa (distância do ponto mais próximo).
    float nearest(const float *lo, const float *hi) const { return rows_[3].upper(hi, lo); }

    bool visible(const float *lo, const float *hi, float objectMagnitude, int width, int height,
                 float lodDistance, bool explicitDistance) const {
        for (unsigned i = 0; i < 6; ++i) {
            if (planes_[i].upper(lo, hi) < -error_[i] * objectMagnitude)
                return false;
        }
        if (lodDistance <= 0)
            return true;
        const float nearW = rows_[3].upper(hi, lo);
        if (!(nearW > lodDistance))
            return true;
        if (explicitDistance)
            return false;
        const float farW = rows_[3].upper(lo, hi);
        if (!std::isfinite(farW))
            return true;
        const float invNear = 1.f / nearW, invFar = 1.f / farW;
        auto span = [&](unsigned axis) {
            const float lower = rows_[axis].upper(hi, lo), upper = rows_[axis].upper(lo, hi);
            return upper * (upper < 0 ? invFar : invNear) - lower * (lower < 0 ? invNear : invFar);
        };
        // A distant wall can still span the screen. Only drop distant boxes
        // whose conservative projected extent is below two pixels in BOTH axes.
        return !(span(0) * width < 4.f && span(1) * height < 4.f);
    }
};

} // namespace nier::render
