#include "game/snapshot_codec.h"
#include <cstdio>
using namespace mc;
using namespace mc::game::snapshot;

int main() {
    for (int fps : {30, 60, 120, 144, 165, 240}) {
        Pacer p;
        int n = 0;
        for (int i = 0; i < fps * 10; ++i) {
            const double t = double(i) / fps;
            if (p.Ready(t, 1.0 / 120, 0)) ++n;
            if (p.Ready(t, 1.0 / 120, 0)) return 1;
        }
        std::printf("%d fps: %d sends over ten seconds\n", fps, n);
        if (std::abs(n - 10 * (fps < 120 ? fps : 120)) > 1) return 2;
        if (!p.Ready(20, 0.1, 0) || p.Ready(20.001, 0.1, 0) || !p.Ready(20.002, 0.1, 1)) return 3;
    }
    net::ByteWriter w;
    const float pos[] = {-1532.127f, 205.903f, 12.03f}, vel[] = {13.51f, -4.1f, 0};
    for (float v : pos) Scalar(w, v, 256, 1e6f);
    for (float v : vel) Scalar(w, v, 128, 1e3f);
    for (float v : {-1.f, 0.f, 0.7071f, 1.f, 2.f}) Direction(w, v);
    std::printf("foot vectors %zu bytes vs 44\n", w.Size());
    if (w.Size() >= 44) return 4;
    net::ByteReader r(w.Span());
    for (float v : pos) if (std::abs(r.VarI32()/256.f - v) > 0.002f) return 5;
    for (float v : vel) if (std::abs(r.VarI32()/128.f - v) > 0.004f) return 6;
    for (float v : {-1.f, 0.f, 0.7071f, 1.f, 2.f}) if (std::abs(Direction(r) - v) > 0.00004f) return 7;
    if (!r.Ok()) return 8;
    Direction(r);
    if (r.Ok()) return 9;
    net::ByteWriter invalid;
    Scalar(invalid, NAN, 256, 1e6f);
    Direction(invalid, INFINITY);
    net::ByteReader bad(invalid.Span());
    if (bad.VarI32()/256.f <= 1e6f || std::abs(Direction(bad)) <= 2) return 10;
    return 0;
}
