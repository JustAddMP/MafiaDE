// A real Core session and production Mafia rules on loopback. No game installed or launched.
#include "game/player_state.h"
#include "game/server_rules.h"
#include "net/udp_transport.h"

#include <chrono>
#include <cstdio>
#include <thread>

using namespace mc::net;
using namespace mc::game;

#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (false)

int main() {
    UdpOptions udp;
    udp.loopbackOnly = true;
    UdpTransport local(udp), remote(udp), newcomer(udp);
    SessionConfig cfg;
    cfg.gameId = "mafia-de";
    server::Rules policy;
    Session host(local, cfg), driver(remote, cfg), rival(newcomer, cfg);
    int rejected = 0;
    host.authorizeApp = [&](uint16_t msg, PlayerId from, PlayerId to, auto bytes, Reliability rel) {
        const bool ok = policy.Allow(msg, from, to, bytes, rel, 1.0, true);
        if (!ok) ++rejected;
        return ok;
    };
    const auto until = [&](auto done) {
        for (int n = 0; n < 2000 && !done(); ++n) {
            host.Poll();
            driver.Poll();
            rival.Poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return done();
    };
    CHECK(host.Host(0));
    player_wire::PlayerState s;
    s.health = 100;
    ByteWriter onFoot;
    player_wire::Write(onFoot, s, 100);
    CHECK(host.Broadcast(0x0100, onFoot.Span(), Reliability::Unreliable));
    CHECK(policy.State().Health(0) == 100);  // host publishes before a guest exists
    const auto address = std::string("127.0.0.1:") + std::to_string(local.BoundPort());
    CHECK(driver.Join(address));
    CHECK(until([&] { return driver.IsActive(); }));
    s.flags = player_wire::kInVehicle;
    s.model = "taxi";
    s.vehId = 44;
    ByteWriter wheel;
    player_wire::Write(wheel, s, 101);
    CHECK(driver.Broadcast(0x0100, wheel.Span(), Reliability::Unreliable));
    CHECK(until([&] { return policy.State().Occupant(44, 0) == driver.LocalId(); }));
    CHECK(rival.Join(address));
    CHECK(until([&] { return rival.IsActive() && driver.Players().size() == 3; }));
    bool restored = false;
    rival.On(server::kReplay, [&](PlayerId from, ByteReader& r) {
        if (from != kHostPlayer || r.U8() != driver.LocalId() || r.U16() != 0) return;
        player_wire::PlayerState baseline;
        uint32_t stamp;
        restored = player_wire::Read(r, baseline, stamp) && stamp == 101 && baseline.vehId == 44;
    });
    ByteWriter replay;
    CHECK(policy.Replay(driver.LocalId(), replay));
    CHECK(host.SendTo(rival.LocalId(), server::kReplay, replay.Span(), Reliability::Reliable));
    CHECK(until([&] { return restored; }));
    int leaked = 0;
    driver.On(0x0100, [&](PlayerId, ByteReader&) { ++leaked; });
    driver.On(0x0200, [&](PlayerId, ByteReader&) { ++leaked; });
    CHECK(rival.Broadcast(0x0100, wheel.Span(), Reliability::Unreliable));
    CHECK(rival.Broadcast(0x0200, onFoot.Span(), Reliability::Reliable));
    CHECK(until([&] { return rejected == 2; }));
    const auto denial = policy.TakeDenial(rival.LocalId());
    CHECK(denial.entity == 44 && denial.keeper == driver.LocalId() && !leaked);
    CHECK(!host.Broadcast(0x0100, wheel.Span(), Reliability::Unreliable));
    CHECK(policy.TakeDenial(0).keeper == driver.LocalId());
    std::puts("PASS server session, late join, local and remote seat contention");
    return 0;
}
