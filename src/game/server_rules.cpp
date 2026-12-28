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

void WriteCorrection(ByteWriter& w, const Correction& c) {
    w.U8(c.flags);
    w.U32(c.stamp);
    w.U8(c.health);
    for (auto value : c.position) w.F32(value);
    for (auto value : c.rejected) w.F32(value);
}

bool ReadCorrection(ByteReader& r, Correction& c) {
    c.flags = r.U8();
    c.stamp = r.U32();
    c.health = r.U8();
    for (auto& value : c.position) value = r.F32();
    for (auto& value : c.rejected) value = r.F32();
    return r.Ok() && r.AtEnd() && (c.flags == kPosition || c.flags == kHealth || c.flags == kAdminHealth) && c.health <= 100 &&
           player_wire::InRange(c.position.data(), 3, player_wire::kMaxCoord) &&
           player_wire::InRange(c.rejected.data(), 3, player_wire::kMaxCoord);
}

Correction Rules::TakeCorrection(PlayerId id) {
    if (id >= kMaxPlayers) return {};
    const auto c = peers_[id].correction;
    peers_[id].correction = {};
    return c;
}

static uint64_t Key(PlayerId owner, uint32_t guid) {
    return (uint64_t(owner) << 32) | guid;
}

void Rules::History::Record(double now, const std::array<float, 3>& position) {
    if (count) {
        auto& previous = points[(next + points.size() - 1) % points.size()];
        if (now == previous.at) {
            previous.position = position;
            return;
        }
        if (now < previous.at || now - previous.at > 0.25) count = 0;
    }
    points[next] = {now, position};
    next = (next + 1) % points.size();
    count = std::min(count + 1, points.size());
}

bool Rules::History::At(double then, std::array<float, 3>& out) const {
    const Point* newer = nullptr;
    for (size_t i = 0; i < count; ++i) {
        const auto& sample = points[(next + points.size() - i - 1) % points.size()];
        if (sample.at <= then) {
            if (!newer) {
                out = sample.position;
                return then - sample.at <= 0.25;
            }
            const float t = static_cast<float>((then - sample.at) / (newer->at - sample.at));
            for (size_t k = 0; k < out.size(); ++k)
                out[k] = std::lerp(sample.position[k], newer->position[k], t);
            return true;
        }
        newer = &sample;
    }
    return false; // predates this connection, life or continuous movement segment
}

bool Rules::SetAmmo(PlayerId id, int rounds) {
    if (id >= kMaxPlayers || rounds < -1) return false;
    auto& p = peers_[id];
    p.rounds = rounds;
    p.reported.clear();
    p.prepaid.clear();
    return true;
}

int Rules::Ammo(PlayerId id) const {
    return id < kMaxPlayers ? peers_[id].rounds : -1;
}

void Rules::Peer::ExpireShots(double now) {
    // Reliable damage reports and unreliable state can arrive in either order.
    // Unmatched reported shots expire as misses. Prepaid hits never refund.
    while (!reported.empty() && now - reported.front() > 0.35) reported.pop_front();
    while (!prepaid.empty() && now - prepaid.front() > 0.35) prepaid.pop_front();
}

void Rules::Peer::ObserveShots(uint8_t counter, const std::string& weapon, double now) {
    int delta = state.empty() ? 0 : static_cast<uint8_t>(counter - shotCounter);
    shotCounter = counter;
    if (rounds < 0) return;
    ExpireShots(now);
    if (weapon != drawn) reported.clear();
    while (delta && !prepaid.empty()) {
        prepaid.pop_front();
        --delta;
    }
    const int paid = std::min(rounds, delta);
    rounds -= paid;
    // The dedicated fire interval allows at most eleven hits in this window.
    if (!weapon.empty())
        for (int i = 0; i < paid && reported.size() < 12; ++i) reported.push_back(now);
}

bool Rules::Peer::SpendShot(double now) {
    if (rounds < 0) return true;
    ExpireShots(now);
    if (!reported.empty()) {
        reported.pop_front();
        return true;
    }
    if (!rounds || prepaid.size() >= 12) return false;
    --rounds;
    prepaid.push_back(now);
    return true;
}

bool Rules::SetHealth(PlayerId id, int hp, double now) {
    const bool alive = world_.Health(id) > 0;
    if (hp < 0 || hp > 100 || !std::isfinite(now) || !world_.Connect(id) || !world_.SetHealth(id, hp)) return false;
    auto& p = peers_[id];
    if (!alive || !hp) p.history.count = 0;
    p.adminUntil = now + 0.6;
    p.damageUntil = p.downUntil = 0;
    const auto& pos = world_.Find(id)->position;
    p.correction = {kAdminHealth, p.stamp, static_cast<uint8_t>(hp), pos, pos};
    p.nextCorrection = now + 0.2;
    return true;
}

std::string Rules::TakeWeaponCorrection(PlayerId id) {
    if (id >= kMaxPlayers) return {};
    std::string result;
    result.swap(peers_[id].reselect);
    return result;
}

bool Rules::Equip(PlayerId id, const std::string& weapon) {
    if (id >= kMaxPlayers || (weapon != "p_mast_a_v1" && weapon != "rev_alf_a_v1" &&
        weapon != "smg_trench_a_v1" && weapon != "sg_barker_a_v1")) return false;
    if (peers_[id].equipped != weapon) peers_[id].reported.clear();
    peers_[id].equipped = weapon;
    peers_[id].reselect.clear();
    return true;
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

bool Rules::Sample(PlayerId from, std::span<const uint8_t> data, double now, bool privateSession) {
    ByteReader r(data);
    player_wire::PlayerState s;
    uint32_t stamp = 0;
    auto& p = peers_[from];
    if (!player_wire::Read(r, s, stamp) || !r.AtEnd() || s.mode > 3 || (s.flags & 128)) return false;
    if (!p.state.empty() && static_cast<int32_t>(stamp - p.stamp) <= 0) return false;
    if (!p.equipped.empty() && !s.weapon.empty() && s.weapon != p.equipped) {
        if (now >= p.nextEquip) {
            p.reselect = p.equipped;
            p.nextEquip = now + 0.5;
        }
        return false;
    }
    const bool car = (s.flags & player_wire::kInVehicle) != 0;
    if (car && (s.keyOwner >= kMaxPlayers || !s.vehId || s.model.empty() || (s.seat > 3 && s.seat != 9)))
        return false;

    const auto* prior = world_.Find(from);
    const std::array<float, 3> incoming = {s.pos[0], s.pos[1], s.pos[2]};
    auto correct = [&](uint8_t flags) {
        if (prior && now >= p.nextCorrection) {
            p.correction = {flags, stamp, static_cast<uint8_t>(prior->health), prior->position, incoming};
            p.nextCorrection = now + 0.2;
        }
        return false;
    };
    if (dedicated_ && s.health > 100) return correct(kAdminHealth);
    if (dedicated_ && prior && s.health > prior->health) return correct(kAdminHealth);
    if (prior && now < p.adminUntil && s.health != prior->health) return correct(kAdminHealth);
    // Keep an in-flight PvP hit from being undone by a stale sample. Give the native damage script
    // time to run before correcting HP. A downed guest normally respawns after five seconds.
    if (!privateSession && prior && s.health > prior->health) {
        if (now < p.downUntil) return correct(kHealth);
        if (now < p.damageUntil) {
            if (p.damageUntil - now > 0.4) return false;
            return correct(kHealth);
        }
    }

    // Require two consistent, increasing samples for a checkpoint/leash discontinuity. A single
    // packet after silence no longer authorizes an arbitrary jump. Normal traffic spends distance.
    const double gap = std::max(0.0, now - p.accepted);
    const double speed = car || (prior && prior->entity) ? 150.0 : 30.0;
    double budget = p.travel + std::min(gap, 0.5) * speed;
    double spent = 0;
    bool snap = privateSession || !prior || !prior->positioned;
    if (!snap) {
        auto distance = [&](const auto& v) {
            return std::hypot(s.pos[0] - v[0], s.pos[1] - v[1], s.pos[2] - v[2]);
        };
        spent = distance(prior->position);
        if (spent > budget) {
            const double since = now - p.candidateAt;
            snap = gap >= 0.5 && p.candidateAt >= 0 && since >= 0 && since < 0.5 &&
                   static_cast<int32_t>(stamp - p.candidateStamp) > 0 &&
                   distance(p.candidate) <= 3.0 + since * speed;
            if (!snap) {
                if (p.candidateAt < 0 || static_cast<int32_t>(stamp - p.candidateStamp) > 0) {
                    p.candidate = incoming;
                    p.candidateAt = now;
                    p.candidateStamp = stamp;
                }
                // Avoid moving a seated actor, a dead body, or a player loading another part of the map.
                if (gap < 0.5 && !car && !prior->entity && prior->health && s.health && spent < 40)
                    return correct(kPosition);
                return false;
            }
        }
    }
    // Rejection must leave the accepted state, clock and previous seat intact.
    auto draft = world_;
    draft.Connect(from);
    draft.SetHealth(from, std::min<int>(s.health, 100));
    if (s.health && !draft.Move(from, stamp, incoming, snap ? 4e6f : static_cast<float>(budget))) return false;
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
    if (!privateSession && from != kHostPlayer && !s.health && (!prior || prior->health || p.downUntil == 0))
        p.downUntil = now + 4.5;
    if (s.health) p.downUntil = 0;
    if (!prior || !prior->health || !s.health || (snap && !privateSession) ||
        (privateSession && std::hypot(incoming[0] - prior->position[0], incoming[1] - prior->position[1],
                                     incoming[2] - prior->position[2]) > 20.0)) p.history.count = 0;
    if (s.health) p.history.Record(now, incoming);
    world_ = draft;
    p.candidateAt = -1;
    p.correction = {};
    p.denied = {};
    p.ObserveShots(s.shots, s.weapon, now);
    p.state.assign(data.begin(), data.end());
    p.drawn = s.weapon;
    p.reselect.clear();
    p.stamp = stamp;
    p.accepted = now;
    p.travel = snap ? 12.0 : std::min(12.0, budget - spent);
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

bool Rules::Hit(PlayerId from, PlayerId target, ByteReader& r, bool friendlyFire, double now,
                const RequestTiming& timing) {
    if (target >= kMaxPlayers || target == from || r.U8() != target) return false;
    const float amount = r.F32();
    const auto kind = r.U8();
    r.U8(); r.U32();  // zone, weapon
    const float direction[] = {r.F32(), r.F32(), r.F32()};
    const auto npc = r.U8();
    r.U32();
    if (!r.Ok() || !r.AtEnd() || !(amount > 0 && amount <= 1000) ||
        !player_wire::InRange(direction, 3, player_wire::kMaxCoord) || npc > 1) return false;
    if (npc) {
        if (from != provider_) return false;
    } else {
        if (!friendlyFire || world_.Health(from) <= 0 || world_.Health(target) <= 0) return false;
        const auto& a = world_.Find(from)->position;
        auto b = world_.Find(target)->position;
        const bool direct = kind == 0 || kind == 3;
        if (timing.remote && direct) {
            if (!std::isfinite(timing.rttMs) || !std::isfinite(timing.queuedMs) ||
                timing.rttMs < 0 || timing.queuedMs < 0 || timing.queuedMs > 250 ||
                (timing.stamped && (timing.ageMs < -75 || timing.ageMs > 350))) return false;
            // The attacker's accepted samples travel with the shot. The target
            // made a round trip via the attacker. Only the host's RTT estimate
            // sets this window, never a requested client timestamp.
            const double rewind = timing.stamped ? std::min(0.150, timing.rttMs / 1000.0) : 0;
            const auto& attacker = peers_[from];
            const auto& victim = peers_[target];
            if (!attacker.history.count || now < attacker.accepted || now < victim.accepted ||
                now - attacker.accepted > 0.250 || now - victim.accepted > 0.250) return false;
            // A delayed reliable report must not land on a replacement player
            // or another life even when the measured round trip is short.
            if (timing.stamped && timing.ageMs > rewind * 1000 &&
                !victim.history.At(now - timing.ageMs / 1000.0, b)) return false;
            if (!victim.history.At(now - rewind, b)) return false;
        }
        double d2 = 0;
        for (int i = 0; i < 3; ++i) d2 += (a[i] - b[i]) * (a[i] - b[i]);
        if (d2 > 300 * 300) return false;
        if (timing.remote && direct) {
            const double length = std::hypot(direction[0], direction[1], direction[2]);
            if (length < 0.98 || length > 1.02) return false;
            double along = 0;
            for (int i = 0; i < 3; ++i) along += direction[i] * (b[i] - a[i]) / length;
            // The game reports a direction to the puppet, not a muzzle ray.
            // Allow a close-range overlap and pose/vehicle prediction error.
            if (d2 > 2.25 && (along <= 0 || d2 - along * along > 6.25 + 0.01 * d2)) return false;
            if (d2 > (kind == 3 ? 16 : 22500)) return false;
        }
        if (dedicated_) {
            if (!world_.Find(from)->positioned || !world_.Find(target)->positioned) return false;
            if (kind == 3) {
                if (d2 > 4 * 4 || now < peers_[from].nextMelee) return false;
                peers_[from].nextMelee = now + 0.2;
            }
            if (kind == 0) {
                auto& shooter = peers_[from];
                if (shooter.drawn.empty() || d2 > 150 * 150 || now < shooter.nextShot ||
                    (!shooter.equipped.empty() && shooter.drawn != shooter.equipped)) return false;
                if (!shooter.SpendShot(now)) return false;
                shooter.nextShot = now + 0.035;
            }
        }
    }
    if (!world_.Damage(target, static_cast<int>(std::ceil(amount)))) return false;
    if (!world_.Health(target)) peers_[target].history.count = 0;
    // An NPC replica may have already hit the player locally. Leave its reconciliation to the native script.
    peers_[target].adminUntil = 0;
    if (!npc) peers_[target].damageUntil = now + 0.6;
    return true;
}

bool Rules::Allow(uint16_t msg, PlayerId from, PlayerId target, std::span<const uint8_t> data,
                  Reliability rel, double now, bool friendlyFire, bool privateSession, RequestTiming timing) {
    const bool host = from == kHostPlayer, all = target == kAllPlayers, reliable = rel == Reliability::Reliable;
    if (!std::isfinite(now) || from >= kMaxPlayers || (!all && target >= kMaxPlayers)) return false;
    ByteReader r(data);
    switch (msg) {
    case Lobby::kMsgState: case Lobby::kMsgStart: return host && all && reliable; // Core lobby state and start
    case Lobby::kMsgReady: return !host && target == kHostPlayer && reliable; // ready
    case 0x0100: return all && !reliable && Sample(from, data, now, privateSession);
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
    case 0x0244: return dedicated_ && host && reliable && !all;
    case 0x0240: {
        boom::Explosion m;
        return all && reliable && boom::ReadExplosion(r, m) && r.AtEnd();
    }
    case 0x0241: {
        boom::CarBlast m;
        if (!all || !reliable || !boom::ReadCarBlast(r, m) || !r.AtEnd()) return false;
        if (m.what == boom::CarWhat::Traffic) return from == provider_;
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
        PlayerId authority = provider_;
        if (ref.kind == car_damage::CarRef::kPlayer) {
            if (ref.owner >= kMaxPlayers || !ref.id) return false;
            authority = msg == 0x0253 ? ref.owner : Driver(Key(ref.owner, ref.id));
        }
        return request ? target == authority && from != target : from == authority;
    }
    case 0x0400: return reliable && Hit(from, target, r, friendlyFire, now, timing);
    // Guest reports and requests go only to the server. Existing handlers validate their game-specific bodies.
    case 0x0205: case 0x0207: case 0x0209:
        return !dedicated_ && provider_ == kHostPlayer && !host && target == kHostPlayer && reliable;
    case 0x0229: // Guest requests a simulated route car from the dedicated authority.
        return dedicated_ && provider_ == kHostPlayer && !host && target == kHostPlayer && reliable && data.size() == 7;
    case 0x0223: case 0x0230: case 0x0233: case 0x0271:
    case 0x0284: case 0x0410: return provider_ < kMaxPlayers && from != provider_ && target == provider_ && reliable;
    case 0x010B: return !host && target == kHostPlayer && reliable && data.size() == 1 && data[0] <= 1;
    case 0x010C: return !host && target == kHostPlayer && reliable && data.size() <= 260;
    case 0x010A: return host && !all && reliable;
    case 0x0104: case kReplay: case kSeatDenied: case kCorrection:
    case 0x0108: case 0x0109: return host && !all && reliable;
    // Mission, world, NPCs, traffic, doors, police, items and pedestrians originate on the host.
    case 0x0201: case 0x0202: case 0x0203: case 0x0206: case 0x0208:
        return !dedicated_ && host && provider_ == kHostPlayer;
    case 0x0200:
        if (dedicated_) return host && reliable;
        return from == provider_;
    case 0x0211: case 0x0212: case 0x0213: case 0x0214:
    case 0x0220: case 0x0221: case 0x0222: case 0x0228: case 0x0231: case 0x0232:
    case 0x0262: case 0x0270: case 0x0272: case 0x0280: case 0x0281: case 0x0282: case 0x0283:
        return from == provider_;
    default: return false;
    }
}

}  // namespace mc::game::server
