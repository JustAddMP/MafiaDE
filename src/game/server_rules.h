#pragma once
// One instance per host session. All calls run on the session thread.
#include "net/authority.h"
#include <map>
#include <vector>

namespace mc::game::server {

constexpr uint16_t kReplay = 0x0105;
constexpr uint16_t kSeatDenied = 0x0106;

constexpr uint16_t kCorrection = 0x0107;
constexpr uint8_t kPosition = 1, kHealth = 2, kAdminHealth = 4;

struct Correction {
    uint8_t flags = 0;
    uint32_t stamp = 0;  // rejected sample on the claimant's clock
    uint8_t health = 0;
    std::array<float, 3> position{}, rejected{};
};
void WriteCorrection(net::ByteWriter& w, const Correction& c);
bool ReadCorrection(net::ByteReader& r, Correction& c);

struct Denial {
    uint64_t entity = 0;
    uint8_t seat = 0;
    net::PlayerId keeper = net::kNoPlayer;
};

class Rules {
public:
    bool AllowSession(const net::Session& session, uint16_t msg, net::PlayerId from, net::PlayerId target,
                      std::span<const uint8_t> data, net::Reliability rel, double now, bool friendlyFire) {
        return Allow(msg, from, target, data, rel, now, friendlyFire, session.IsPrivate());
    }
    bool Allow(uint16_t msg, net::PlayerId from, net::PlayerId target, std::span<const uint8_t> data,
               net::Reliability rel, double now, bool friendlyFire, bool privateSession = false);
    bool SetHealth(net::PlayerId id, int hp, double now);
    // Dedicated sessions accept native damage reports. Healing requires a
    // server command or the end of the server's downed interval.
    void Dedicated(bool enabled) { dedicated_ = enabled; }
    void SetProvider(net::PlayerId id) { provider_ = id; }
    std::string TakeWeaponCorrection(net::PlayerId id);
    bool Equip(net::PlayerId id, const std::string& weapon);
    void Drop(net::PlayerId id);
    bool Replay(net::PlayerId id, net::ByteWriter& out) const;
    Correction TakeCorrection(net::PlayerId id);
    Denial TakeDenial(net::PlayerId id);
    const net::authority::World& State() const { return world_; }

private:
    bool dedicated_ = false;
    net::PlayerId provider_ = net::kHostPlayer;
    struct Peer {
        std::string equipped, drawn, reselect;
        double nextEquip = 0, nextShot = 0;
        std::vector<uint8_t> model, state;
        uint32_t stamp = 0;
        double accepted = 0, nextDenial = 0;
        double travel = 12;  // burst allowance in metres, replenished using server time
        double nextCorrection = 0, damageUntil = 0, downUntil = 0, adminUntil = 0;
        std::array<float, 3> candidate{};
        uint32_t candidateStamp = 0;
        double candidateAt = -1;
        Correction correction;
        Denial denied;
    };
    std::array<Peer, net::kMaxPlayers> peers_{};
    net::authority::World world_;
    std::map<uint64_t, net::PlayerId> drivers_;
    net::PlayerId Driver(uint64_t entity) const;
    bool Sample(net::PlayerId from, std::span<const uint8_t> data, double now, bool privateSession);
    bool Hit(net::PlayerId from, net::PlayerId target, net::ByteReader& r, bool friendlyFire, double now);
};

}  // namespace mc::game::server
