#pragma once
// The network host remains slot zero. A dedicated server can lease the simulation to one Free Ride client.
#include "net/session.h"
#include <atomic>

namespace mc::game::world_sync {

constexpr uint16_t kProvider = 0x010A;
constexpr uint16_t kPresence = 0x010B;

constexpr net::PlayerId kHeadless = 0xFD;  // dedicated slot zero, never a playable host

struct Election {
    net::PlayerId id = net::kHostPlayer;
    uint32_t epoch = 0;
    bool assigned = false;

    bool Dedicated() const { return id != net::kHostPlayer; }
    bool Announce() {
        if (Dedicated()) return false;
        id = net::kNoPlayer;
        return true;
    }
    bool Read(net::PlayerId from, net::ByteReader& r) {
        if (!Dedicated() || from != net::kHostPlayer) return false;
        const auto next = r.U8();
        const auto generation = r.U32();
        if (!r.Ok() || !r.AtEnd() || next == net::kHostPlayer ||
            (next != kHeadless && next != net::kNoPlayer && next >= net::kMaxPlayers) ||
            (assigned && static_cast<int32_t>(generation - epoch) <= 0)) return false;
        id = next;
        epoch = generation;
        assigned = true;
        return true;
    }
};

// Only the session thread changes roles. The script thread also reads the current source and reset counter.
inline std::atomic<net::PlayerId> source{net::kHostPlayer};
inline std::atomic<uint32_t> revision{0};
inline net::PlayerId Source() { const auto id = source.load(); return id == kHeadless ? net::kHostPlayer : id; }
inline bool Dedicated() { return source.load() != net::kHostPlayer; }
inline bool Ready() { return Source() < net::kMaxPlayers; }
inline bool Active(const net::Session& s) { return s.IsActive() && Ready(); }
inline bool Provides(const net::Session& s) { return Ready() && s.LocalId() == Source(); }
inline bool RealPlayer(net::PlayerId id) {
    return id < net::kMaxPlayers && (id != net::kHostPlayer || !Dedicated());
}
inline bool Send(net::Session& s, uint16_t msg, std::span<const uint8_t> data, net::Reliability rel) {
    const auto to = Source();
    return to < net::kMaxPlayers && to != s.LocalId() && s.SendTo(to, msg, data, rel);
}

}  // namespace mc::game::world_sync
