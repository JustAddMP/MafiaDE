#include "game/server_rules.h"
#include "net/lobby.h"
#include "game/car_look.h"
#include "game/characters.h"
#include "game/player_state.h"
#include "game/explosion_model.h"
#include "game/throw_model.h"
#include "game/world_items.h"
#include "game/peer_pause.h"
#include "game/police_model.h"

#include <charconv>

namespace mc::game::server {
using namespace net;

static uint64_t Key(PlayerId owner, uint32_t guid) {
    return (uint64_t(owner) << 32) | guid;
}

void Rules::Drop(PlayerId id) {
    if (id >= kMaxPlayers) return;
    peers_[id] = {};
    world_.Disconnect(id);
    std::erase_if(drivers_, [id](auto& entry) { return entry.second == id; });
}

PlayerId Rules::Driver(uint64_t entity) const {
    const auto active = world_.Occupant(entity, 0);
    if (active != kNoPlayer) return active;
    auto it = drivers_.find(entity);
    return it == drivers_.end() ? static_cast<PlayerId>(entity >> 32) : it->second;
}

bool Rules::Sample(PlayerId from, std::span<const uint8_t> data, double now) {
    ByteReader r(data);
    player_wire::PlayerState s;
    uint32_t stamp = 0;
    auto& p = peers_[from];
    if (!player_wire::Read(r, s, stamp) || !r.AtEnd() || s.mode > 3 || (s.flags & 128)) return false;
    if (!p.state.empty() && static_cast<int32_t>(stamp - p.stamp) <= 0) return false;
    const bool car = (s.flags & player_wire::kInVehicle) != 0;
    if (car && (s.keyOwner >= kMaxPlayers || !s.vehId || s.model.empty() || (s.seat > 3 && s.seat != 9)))
        return false;

    // A rejected sample must not advance time, change health or abandon the old seat.
    auto draft = world_;
    draft.Connect(from);
    draft.SetHealth(from, std::min<int>(s.health, 100));  // native observation reconciles pending hits
    // Story loads, leash teleports and respawns may snap across town. Require a gap before accepting a jump.
    const double gap = std::max(0.0, now - p.accepted);
    const auto* prior = world_.Find(from);
    const bool snap = !prior || !prior->positioned || gap >= 0.5;
    const double budget = snap ? 4e6 : p.travel + gap * (car || prior->entity ? 150 : 30);
    double spent = 0;
    if (!snap) {
        const auto& prev = prior->position;
        spent = std::hypot(s.pos[0] - prev[0], s.pos[1] - prev[1], s.pos[2] - prev[2]);
        if (spent > budget) return false;
    }
    if (s.health && !draft.Move(from, stamp, {s.pos[0], s.pos[1], s.pos[2]}, static_cast<float>(budget)))
        return false;
    if (car && s.health && s.seat != 9) {
        const auto key = Key(s.keyOwner, s.vehId);
        if (!draft.Claim(from, key, s.seat)) {
            if (now >= p.nextDenial) {
                p.denied = {key, s.seat, draft.Occupant(key, s.seat)};
                p.nextDenial = now + 0.35;
            }
            return false;
        }
        if (!s.seat) {
            if (drivers_.size() >= 512 && !drivers_.contains(key)) drivers_.erase(drivers_.begin());
            drivers_[key] = from;
        }
    } else {
        draft.Release(from);  // seat 9 means still entering
    }
    world_ = draft;
    p.denied = {};
    p.state.assign(data.begin(), data.end());
    p.stamp = stamp;
    p.accepted = now;
    p.travel = std::min(12.0, budget - spent);
    return true;
}

Denial Rules::TakeDenial(PlayerId id) {
    if (id >= kMaxPlayers) return {};
    const auto d = peers_[id].denied;
    peers_[id].denied = {};
    if (world_.Occupant(d.entity, d.seat) != d.keeper) return {};
    return d;
}

bool Rules::Replay(PlayerId id, ByteWriter& out) const {
    if (id >= kMaxPlayers) return false;
    const auto& p = peers_[id];
    if (p.model.empty() && p.state.empty()) return false;
    out.U8(id);
    out.U16(static_cast<uint16_t>(p.model.size()));
    if (!p.model.empty()) out.Bytes(p.model);
    if (!p.state.empty()) {
        // A lethal verdict can free a seat between successive native samples. Never replay the stale claim.
        ByteReader r(p.state);
        player_wire::PlayerState state;
        uint32_t stamp;
        if (!player_wire::Read(r, state, stamp)) return false;
        state.health = static_cast<uint8_t>(world_.Health(id));
        if (!state.health) state.flags &= ~player_wire::kInVehicle;
        player_wire::Write(out, state, stamp);
    }
    return true;
}

bool Rules::Hit(PlayerId from, PlayerId target, ByteReader& r, bool friendlyFire) {
    if (target >= kMaxPlayers || target == from || r.U8() != target) return false;
    const float amount = r.F32();
    r.U8(); r.U8(); r.U32();  // damage kind, zone, weapon
    const float direction[] = {r.F32(), r.F32(), r.F32()};
    const auto npc = r.U8();
    r.U32();
    if (!r.Ok() || !r.AtEnd() || !(amount > 0 && amount <= 1000) ||
        !player_wire::InRange(direction, 3, player_wire::kMaxCoord) || npc > 1) return false;
    if (npc) {
        if (from != kHostPlayer) return false;
    } else {
        if (!friendlyFire || world_.Health(from) <= 0 || world_.Health(target) <= 0) return false;
        const auto& a = world_.Find(from)->position;
        const auto& b = world_.Find(target)->position;
        double d2 = 0;
        for (int i = 0; i < 3; ++i) d2 += (a[i] - b[i]) * (a[i] - b[i]);
        if (d2 > 300 * 300) return false;
    }
    return world_.Damage(target, static_cast<int>(std::ceil(amount)));
}

bool Rules::Allow(uint16_t msg, PlayerId from, PlayerId target, std::span<const uint8_t> data,
                  Reliability rel, double now, bool friendlyFire) {
    const bool host = from == kHostPlayer, all = target == kAllPlayers, reliable = rel == Reliability::Reliable;
    if (from >= kMaxPlayers || (!all && target >= kMaxPlayers)) return false;
    ByteReader r(data);
    switch (msg) {
    case Lobby::kMsgState: case Lobby::kMsgStart: return host && all && reliable; // Core lobby state and start
    case Lobby::kMsgReady: return !host && target == kHostPlayer && reliable; // ready
    case 0x0100: return all && !reliable && Sample(from, data, now);
    case 0x0101: {
        const auto owner = r.U8();
        const auto guid = r.U32();
        const auto model = r.Str(48);
        float transform[7];
        for (float& f : transform) f = r.F32();
        r.U8();
        return all && reliable && r.Ok() && r.AtEnd() && owner < kMaxPlayers && guid &&
               !model.empty() && player_wire::Token(model) && player_wire::InRange(transform, 7, player_wire::kMaxCoord)
               && Driver(Key(owner, guid)) == from;
    }
    case 0x0102: {
        const auto model = r.Str(96), look = r.Str(96);
        if (!all || !reliable || !r.Ok() || !r.AtEnd() || (!model.empty() && !characters::SafeProfile(model)) ||
            (!look.empty() && !characters::SafeProfile(look))) return false;
        peers_[from].model.assign(data.begin(), data.end());
        return true;
    }
    case 0x0103: {
        peer_pause::Msg m;
        return all && reliable && peer_pause::Read(r, m) && r.AtEnd();
    }
    case 0x0240: {
        boom::Explosion m;
        return all && reliable && boom::ReadExplosion(r, m) && r.AtEnd();
    }
    case 0x0241: {
        boom::CarBlast m;
        if (!all || !reliable || !boom::ReadCarBlast(r, m) || !r.AtEnd()) return false;
        if (m.what == boom::CarWhat::Traffic) return host;
        const auto& k = m.key;
        if (k.size() < 3 || k[0] < '0' || k[0] >= '0' + kMaxPlayers || k[1] != ':') return false;
        uint32_t guid = 0;
        const auto end = k.data() + k.size();
        const auto parsed = std::from_chars(k.data() + 2, end, guid);
        return parsed.ec == std::errc{} && parsed.ptr == end && guid &&
               Driver(Key(static_cast<PlayerId>(k[0] - '0'), guid)) == from;
    }
    case 0x0242: {
        arc::ThrowMsg m;
        return all && reliable && arc::ReadThrow(r, m) && r.AtEnd();
    }
    case 0x0243: {
        arc::FixMsg m;
        return all && arc::ReadFix(r, m) && r.AtEnd();
    }
    case 0x0260: {
        police::WantedState m;
        uint16_t seq;
        return all && police::ReadState(r, m, seq) && r.AtEnd();
    }
    case 0x0261: {
        police::EventMsg m;
        return all && reliable && police::ReadEvent(r, m) && r.AtEnd();
    }
    case 0x0273: return all && reliable && items::CollectibleName(r.Str(64)) && r.Ok() && r.AtEnd();
    case 0x0250: case 0x0251: case 0x0252: case 0x0253: {
        if (!reliable) return false;
        car_damage::CarRef ref;
        bool request = msg == 0x0251 || msg == 0x0252;
        if (msg == 0x0253) {
            car_look::Message m;
            if (!car_look::Read(data.data(), data.size(), m)) return false;
            request = m.op == car_look::Message::kRequest;
            ref = m.ref;
        } else if (msg == 0x0252) {
            if (!car_damage::ReadRequest(data.data(), data.size(), ref)) return false;
        } else {
            car_damage::Update u;
            if (!car_damage::Read(data.data(), data.size(), u)) return false;
            ref = u.ref;
        }
        PlayerId authority = kHostPlayer;
        if (ref.kind == car_damage::CarRef::kPlayer) {
            if (ref.owner >= kMaxPlayers || !ref.id) return false;
            authority = msg == 0x0253 ? ref.owner : Driver(Key(ref.owner, ref.id));
        }
        return request ? target == authority && from != target : from == authority;
    }
    case 0x0400: return reliable && Hit(from, target, r, friendlyFire);
    // Guest reports and requests go only to the server. Existing handlers validate their game-specific bodies.
    case 0x0205: case 0x0207: case 0x0209: case 0x0223: case 0x0230: case 0x0233: case 0x0271:
    case 0x0284: case 0x0410: return !host && target == kHostPlayer && reliable;
    case 0x0104: case kReplay: case kSeatDenied: return host && !all && reliable;
    // Mission, world, NPCs, traffic, doors, police, items and pedestrians originate on the host.
    case 0x0200: case 0x0201: case 0x0202: case 0x0203: case 0x0206: case 0x0208:
    case 0x0211: case 0x0212: case 0x0213: case 0x0214:
    case 0x0220: case 0x0221: case 0x0222: case 0x0228: case 0x0231: case 0x0232:
    case 0x0262: case 0x0270: case 0x0272: case 0x0280: case 0x0281: case 0x0282: case 0x0283:
        return host;
    default: return false;
    }
}

}  // namespace mc::game::server
