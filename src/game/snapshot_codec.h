#pragma once

#include <cmath>
#include <cstdint>
#include "net/wire.h"

namespace mc::game::snapshot {

// Invalid inputs decode outside the existing validation limits. Avoid rounding
// NaNs and avoid converting out-of-range values to integers.
inline void Scalar(net::ByteWriter& w, float v, int scale, float limit) {
    w.VarI32(std::abs(v) <= limit ? static_cast<int32_t>(std::lround(v * scale)) : INT32_MAX);
}

inline void Direction(net::ByteWriter& w, float v) {
    w.I16(std::abs(v) <= 2 ? static_cast<int16_t>(std::lround(v * 16383)) : INT16_MIN);
}
inline float Direction(net::ByteReader& r) { return r.I16() / 16383.0f; }

// Carry fractional frame time forward, never send a sample twice or repay
// missed ticks after a pause. Discrete changes may use the next fresh sample.
struct Pacer {
    double last = -1, due = -1;
    uint64_t previous = 0;

    bool Ready(double t, double interval, uint64_t edge) {
        if (t <= last) return false;
        const bool urgent = previous != edge;
        if (!urgent && t + 0.0005 < due) return false;
        previous = edge;
        last = t;
        due = (urgent || due < 0 || t >= due + interval ? t : due) + interval;
        return true;
    }
};

}  // namespace mc::game::snapshot
