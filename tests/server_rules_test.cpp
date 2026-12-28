// Game-free checks using the production wire encoders and server rules.
#include "game/server_rules.h"
#include "game/player_state.h"
#include "game/car_damage.h"

#include <cstdio>
#include <limits>

using namespace mc::game;
using namespace mc::net;
using namespace player_wire;

#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (false)

int main() {
    server::Rules rules;
    constexpr auto R = Reliability::Reliable, U = Reliability::Unreliable;
    const auto sample = [&](PlayerId from, uint32_t stamp, const PlayerState& s, double now = 1.0) {
        ByteWriter w;
        Write(w, s, stamp);
        return rules.Allow(0x0100, from, kAllPlayers, w.Span(), U, now, true);
    };
    PlayerState car;
    car.health = 100;
    car.flags = kInVehicle;
    car.model = "taxi";
    car.vehId = 77;
    car.keyOwner = 0;
    CHECK(sample(2, 20, car));
    CHECK(!sample(0, 30, car)); // authority also applies to the local host
    CHECK(rules.State().Occupant(77, 0) == 2);
    CHECK(rules.State().Find(0) == nullptr);
    const auto denied = rules.TakeDenial(0);
    CHECK(denied.entity == 77 && denied.keeper == 2 && denied.seat == 0);
    CHECK(!rules.TakeDenial(0).entity);
    car.seat = 1;
    CHECK(sample(0, 31, car));
    CHECK(!sample(1, 19, car));
    CHECK(!sample(2, 21, car));
    CHECK(rules.State().Occupant(77, 0) == 2);
    car.seat = 9;
    CHECK(sample(0, 32, car));
    CHECK(!rules.TakeDenial(1).entity);
    car.seat = 1;
    CHECK(sample(1, 20, car));
    car.seat = 8;
    CHECK(!sample(1, 21, car));
    CHECK(!rules.Allow(0x0100, 1, kAllPlayers, {}, U, 1, true));
    CHECK(!rules.Allow(0x0100, 1, kHostPlayer, {}, R, 1, true));
    CHECK(!sample(kMaxPlayers, 40, car));

    ByteWriter model, bad, replay;
    model.Str("man/tommy"); model.Str("suit");
    bad.Str("x\nH"); bad.Str("suit");
    CHECK(rules.Allow(0x0102, 1, kAllPlayers, model.Span(), R, 1, true));
    CHECK(!rules.Allow(0x0102, 1, kAllPlayers, bad.Span(), R, 1, true));
    CHECK(rules.Replay(1, replay));
    ByteReader read(replay.Span());
    CHECK(read.U8() == 1 && read.U16() == model.Size());
    CHECK(read.Str(96) == "man/tommy" && read.Str(96) == "suit");
    PlayerState old;
    uint32_t stamp = 0;
    CHECK(Read(read, old, stamp) && read.AtEnd());
    CHECK(stamp == 20 && old.vehId == 77 && old.seat == 1);
    CHECK(!rules.Allow(server::kReplay, 1, 2, replay.Span(), R, 1, true));
    CHECK(rules.Allow(server::kReplay, 0, 2, replay.Span(), R, 1, true));

    auto hit = [&](PlayerId from, PlayerId target, float amount, int npc, bool ff = true) {
        ByteWriter w;
        w.U8(1); w.F32(amount); w.U8(0); w.U8(0); w.U32(0);
        w.F32(0); w.F32(0); w.F32(0); w.U8(static_cast<uint8_t>(npc)); w.U32(0);
        return rules.Allow(0x0400, from, target, w.Span(), R, 1, ff);
    };
    CHECK(!hit(2, 0, 10, 0));
    CHECK(!hit(2, 1, 10, 1));
    CHECK(!hit(2, 1, 10, 0, false));
    CHECK(!hit(2, 1, std::numeric_limits<float>::quiet_NaN(), 0));
    CHECK(hit(0, 1, 10, 1, false));
    CHECK(hit(2, 1, 20, 0));
    CHECK(rules.State().Health(1) == 70);
    CHECK(hit(2, 1, 100, 0));
    CHECK(!hit(2, 1, 10, 0));
    CHECK(rules.State().Health(1) == 0 && rules.State().Occupant(77, 1) == kNoPlayer);

    PlayerState walk;
    walk.health = 100;
    walk.pos[0] = 500;
    CHECK(!sample(1, 19, walk));
    CHECK(!sample(1, 21, walk, 1.01));
    CHECK(!sample(1, 22, walk, 1.30)); // lethal hit cannot immediately be undone
    const auto damage = rules.TakeCorrection(1);
    CHECK(damage.flags == server::kHealth && damage.health == 0 && damage.stamp == 22);
    CHECK(!sample(1, 23, walk, 1.75)); // a lone packet cannot establish a checkpoint snap
    CHECK(!sample(1, 23, walk, 1.76));
    CHECK(sample(1, 24, walk, 1.8)); // stable new location after the grace period
    CHECK(!hit(2, 1, 10, 0));
    rules.Drop(1);
    CHECK(!rules.Replay(1, replay));
    CHECK(sample(1, 0xffffffffu, walk));
    CHECK(sample(1, 1, walk));
    CHECK(!sample(1, 0xffffffffu, walk));

    walk.pos[0] = 510;
    CHECK(sample(1, 2, walk));
    walk.pos[0] = 520;
    CHECK(!sample(1, 3, walk));   // a second packet does not grant another burst
    const auto correction = rules.TakeCorrection(1);
    CHECK(correction.flags == server::kPosition && correction.position[0] == 510 && correction.rejected[0] == 520);
    CHECK(!rules.TakeCorrection(1).flags);
    ByteWriter wire;
    server::WriteCorrection(wire, correction);
    CHECK(wire.Size() == 30);
    server::Correction decoded;
    ByteReader packet(wire.Span());
    CHECK(server::ReadCorrection(packet, decoded) && decoded.stamp == 3 && decoded.position == correction.position);
    ByteReader shortPacket(wire.Span().first(29));
    CHECK(!server::ReadCorrection(shortPacket, decoded));
    CHECK(!rules.Allow(server::kCorrection, 1, 2, wire.Span(), R, 1, true));
    CHECK(rules.Allow(server::kCorrection, 0, 1, wire.Span(), R, 1, true));
    CHECK(!rules.Allow(0x0108, 1, 2, {}, R, 1, true));
    CHECK(rules.Allow(0x0109, 0, 1, {}, R, 1, true));
    CHECK(sample(1, 4, walk, 1.3));
    const auto request = car_damage::WriteRequest({car_damage::CarRef::kPlayer, 0, 77});
    CHECK(rules.Allow(0x0252, 1, 2, request, R, 1, true));
    CHECK(!rules.Allow(0x0252, 1, 0, request, R, 1, true));
    CHECK(!rules.Allow(0x0252, 1, kAllPlayers, request, R, 1, true));
    ByteWriter parked;
    parked.U8(0); parked.U32(77); parked.Str("taxi");
    for (int i = 0; i < 7; ++i) parked.F32(0);
    parked.U8(0);
    CHECK(!rules.Allow(0x0101, 0, kAllPlayers, parked.Span(), R, 1, true));
    CHECK(!sample(2, 22, walk, 2));
    CHECK(sample(2, 23, walk, 2.01));
    CHECK(rules.Allow(0x0101, 2, kAllPlayers, parked.Span(), R, 2, true));
    rules.Drop(2);
    CHECK(!rules.Allow(0x0101, 2, kAllPlayers, parked.Span(), R, 2, true));
    CHECK(rules.Allow(0x0020, 0, kAllPlayers, {}, R, 1, true));
    CHECK(rules.Allow(0x0021, 1, 0, {}, R, 1, true));
    CHECK(!rules.Allow(0x0022, 1, kAllPlayers, {}, R, 1, true));
    CHECK(rules.Allow(0x0200, 0, kAllPlayers, {}, R, 1, true));
    CHECK(!rules.Allow(0x0200, 1, kAllPlayers, {}, R, 1, true));
    CHECK(!rules.Allow(0x0212, 2, 1, {}, U, 1, true));
    CHECK(!rules.Allow(0x0230, 1, kAllPlayers, {}, R, 1, true));
    CHECK(rules.Allow(0x0230, 1, 0, {}, R, 1, true));
    CHECK(!rules.Allow(0x0424, 1, 0, {}, U, 1, true));
    // Downed guests cannot report an immediate heal or extend the lock by publishing more zeros.
    walk.health = 0;
    CHECK(sample(1, 5, walk, 2));
    CHECK(sample(1, 6, walk, 3));
    walk.health = 100;
    CHECK(!sample(1, 7, walk, 5));
    CHECK(sample(1, 8, walk, 7));
    CHECK(!rules.SetHealth(3, 101, 7) && !rules.State().Find(3));
    CHECK(!rules.SetHealth(kNoPlayer, 50, 7));
    CHECK(rules.SetHealth(3, 40, 7));  // before the first sample
    const auto admin = rules.TakeCorrection(3);
    CHECK(admin.flags == server::kAdminHealth && admin.health == 40);
    CHECK(!sample(3, 1, walk, 7.1));
    walk.health = 40;
    CHECK(sample(3, 2, walk, 7.2));
    walk.health = 90;
    CHECK(!sample(3, 3, walk, 7.4));
    CHECK(sample(3, 4, walk, 7.7)); // legitimate medkit
    walk.pos[0] = 5000;
    ByteWriter solo;
    Write(solo, walk, 400);
    CHECK(rules.Allow(0x0100, 0, kAllPlayers, solo.Span(), U, 2, true, true));
    CHECK(rules.State().Find(0)->position[0] == 5000 && !rules.TakeCorrection(0).flags);
    const uint8_t route[7]{};
    CHECK(!rules.Allow(0x0229, 1, 0, route, R, 8, true));
    CHECK(!rules.Allow(0x0244, 0, 1, {}, R, 8, true));
    rules.Dedicated(true);
    CHECK(rules.Allow(0x0244, 0, 1, {}, R, 8, true));
    CHECK(!rules.Allow(0x0244, 0, kAllPlayers, {}, R, 8, true));
    CHECK(!rules.Allow(0x0244, 0, 1, {}, U, 8, true));
    CHECK(!rules.Allow(0x0244, 1, 0, {}, R, 8, true));
    CHECK(rules.Allow(0x0229, 1, 0, route, R, 8, true));
    CHECK(!rules.Allow(0x0229, 1, 0, route, U, 8, true));
    CHECK(!rules.Allow(0x0229, 1, 0, {}, R, 8, true));
    CHECK(!rules.Allow(0x0229, 1, 2, route, R, 8, true));
    CHECK(!rules.Allow(0x0229, 0, 0, route, R, 8, true));
    rules.SetProvider(3);
    CHECK(!rules.Allow(0x0229, 1, 0, route, R, 8, true));
    CHECK(!rules.Allow(0x0200, 3, kAllPlayers, {}, R, 8, true));
    CHECK(rules.Allow(0x0200, 0, kAllPlayers, {}, R, 8, true));
    CHECK(rules.SetHealth(3, 40, 9));
    rules.TakeCorrection(3);
    walk.health = 95;
    CHECK(!sample(3, 100, walk, 15));
    CHECK(rules.TakeCorrection(3).flags == server::kAdminHealth && rules.State().Health(3) == 40);
    CHECK(!rules.Equip(3, "unregistered") && rules.Equip(3, "rev_alf_a_v1"));
    walk.health = 40;
    walk.weapon = "p_mast_a_v1";
    CHECK(!sample(3, 101, walk, 16));
    CHECK(rules.TakeWeaponCorrection(3) == "rev_alf_a_v1");
    CHECK(rules.TakeWeaponCorrection(3).empty());
    walk.pos[0] = 500;
    walk.weapon.clear();
    rules.Drop(3);
    CHECK(sample(3, 1, walk, 1));
    CHECK(!hit(3, 1, 1, 0));
    walk.weapon = "rev_alf_a_v1";
    CHECK(sample(3, 2, walk, 1.1));
    CHECK(hit(3, 1, 1, 0));
    CHECK(!hit(3, 1, 1, 0));
    server::Rules arena;
    arena.Dedicated(true);
    uint32_t clock = 1000;
    auto place = [&](PlayerId id, double now, float x, uint8_t shots = 0,
                     const char* weapon = "rev_alf_a_v1", uint8_t hp = 100) {
        PlayerState state;
        state.health = hp;
        state.weapon = weapon;
        state.pos[0] = x;
        state.shots = shots;
        ByteWriter encoded;
        Write(encoded, state, ++clock);
        return arena.Allow(0x0100, id, kAllPlayers, encoded.Span(), U, now, true);
    };
    const RequestTiming delayed{true, true, 50, 100, 0};
    auto strike = [&](double now, RequestTiming timing, uint8_t kind = 0, float dx = 1.0f) {
        ByteWriter report;
        report.U8(2); report.F32(1); report.U8(kind); report.U8(0); report.U32(0);
        report.F32(dx); report.F32(0); report.F32(0); report.U8(0); report.U32(0);
        return arena.Allow(0x0400, 1, 2, report.Span(), R, now, true, false, timing);
    };
    // At arrival the target is outside gun range. At the measured round
    // trip it was 149 m away, between two accepted states.
    CHECK(place(2, 9.85, 147));
    CHECK(place(2, 9.95, 151));
    CHECK(place(1, 9.99, 0));
    CHECK(!strike(10, {true, true, 50, 0, 0}));
    CHECK(!strike(10, {true, false, 0, 100, 0}));
    CHECK(!strike(10, {true, true, 351, 100, 0}));
    CHECK(!strike(10, {true, true, -76, 100, 0}));
    CHECK(!strike(10, {true, true, 50, 100, 251}));
    CHECK(!strike(10, delayed, 0, -1));
    CHECK(!strike(10, delayed, 0, 0));
    CHECK(!place(2, 9.99, 500)); // rejected samples never enter history
    CHECK(strike(10, delayed));
    CHECK(arena.State().Health(2) == 99);
    CHECK(!strike(10.2, {true, true, 200, 600, 0})); // at most 150 ms
    CHECK(!strike(11, delayed)); // stale authority
    arena.Drop(2);
    CHECK(place(2, 11.97, 3) && place(1, 11.98, 0));
    CHECK(!strike(12, delayed, 3)); // previous occupant's history is gone
    CHECK(!strike(12, {true, true, 80, 10, 0}, 3)); // delayed reliable copy from the old life
    CHECK(place(2, 12.04, 3) && place(2, 12.11, 5));
    CHECK(strike(12.12, delayed, 3)); // 3 m then, 5 m now
    CHECK(!strike(12.13, delayed, 3));
    CHECK(arena.SetHealth(2, 0, 12.25) && arena.SetHealth(2, 100, 12.30));
    CHECK(place(2, 12.32, 3) && place(1, 12.32, 0));
    CHECK(!strike(12.34, delayed, 3)); // no rewind into a prior life
    arena.Drop(1);
    arena.Drop(2);
    CHECK(!arena.SetAmmo(kNoPlayer, 4) && !arena.SetAmmo(1, -2));
    CHECK(arena.Ammo(1) == -1 && arena.SetAmmo(1, 5));
    CHECK(place(1, 20, 0, 254) && place(2, 20, 4));
    CHECK(arena.Ammo(1) == 5); // baseline, not 254 spent shots
    CHECK(!place(1, 20.01, 500, 255) && arena.Ammo(1) == 5);
    CHECK(place(1, 20.02, 0, 0) && arena.Ammo(1) == 3); // wrap, two misses
    CHECK(place(1, 20.5, 0, 0) && place(2, 20.5, 4));
    CHECK(strike(20.51, {}) && arena.Ammo(1) == 2); // hit arrives first
    CHECK(place(1, 20.52, 0, 1) && arena.Ammo(1) == 2);
    CHECK(place(1, 20.56, 0, 2) && arena.Ammo(1) == 1); // state arrives first
    CHECK(strike(20.57, {}) && arena.Ammo(1) == 1);
    CHECK(arena.Equip(1, "p_mast_a_v1"));
    CHECK(place(1, 20.6, 0, 2, "p_mast_a_v1") && arena.Ammo(1) == 1);
    CHECK(place(1, 20.65, 0, 3, "p_mast_a_v1") && arena.Ammo(1) == 0);
    CHECK(strike(20.66, {})); // the last paid round can still land
    CHECK(!strike(20.72, {}));
    CHECK(arena.Equip(1, "rev_alf_a_v1"));
    CHECK(place(1, 20.73, 0, 4) && !strike(20.74, {}));
    CHECK(arena.SetAmmo(1, 2) && arena.Ammo(1) == 2);
    CHECK(place(1, 20.75, 0, 4) && arena.Ammo(1) == 2);
    arena.Drop(1);
    CHECK(arena.Ammo(1) == -1);
    std::puts("server rules passed");
    return 0;
}
