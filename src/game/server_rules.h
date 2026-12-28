#pragma once
// One instance per host session. All calls run on the session thread.
#include "net/authority.h"
#include <map>
#include <vector>

namespace mc::game::server {

constexpr uint16_t kReplay = 0x0105;
constexpr uint16_t kSeatDenied = 0x0106;

struct Denial {
    uint64_t entity = 0;
    uint8_t seat = 0;
    net::PlayerId keeper = net::kNoPlayer;
};

class Rules {
public:
    bool Allow(uint16_t msg, net::PlayerId from, net::PlayerId target, std::span<const uint8_t> data,
               net::Reliability rel, double now, bool friendlyFire);
    void Drop(net::PlayerId id);
    bool Replay(net::PlayerId id, net::ByteWriter& out) const;
    Denial TakeDenial(net::PlayerId id);
    const net::authority::World& State() const { return world_; }

private:
    struct Peer {
        std::vector<uint8_t> model, state;
        uint32_t stamp = 0;
        double accepted = 0, nextDenial = 0;
        double travel = 12;  // burst allowance in metres, replenished using server time
        Denial denied;
    };
    std::array<Peer, net::kMaxPlayers> peers_{};
    net::authority::World world_;
    std::map<uint64_t, net::PlayerId> drivers_;
    net::PlayerId Driver(uint64_t entity) const;
    bool Sample(net::PlayerId from, std::span<const uint8_t> data, double now);
    bool Hit(net::PlayerId from, net::PlayerId target, net::ByteReader& r, bool friendlyFire);
};

}  // namespace mc::game::server
