// Dedicated handover with real loopback sessions, the highest player slot, and ordinary wire codecs.
#include "game/world_provider.h"
#include "game/server_rules.h"
#include "game/traffic_model.h"
#include "game/world_env.h"
#include "net/udp_transport.h"
#include <chrono>
#include <cstdio>
#include <memory>
#include <thread>

using namespace mc::game;
using namespace mc::net;

#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (false)

int main() {
    world_sync::Election election;
    auto offer = [&](PlayerId by, PlayerId next, uint32_t epoch) {
        ByteWriter w;
        w.U8(next);
        w.U32(epoch);
        ByteReader r(w.Span());
        return election.Read(by, r);
    };
    CHECK(!offer(0, 1, 1) && election.id == kHostPlayer);
    CHECK(election.Announce() && !election.Announce());
    CHECK(!offer(1, 2, 1) && !offer(0, kMaxPlayers, 1) && !offer(0, 0, 1));
    CHECK(offer(0, kNoPlayer, UINT32_MAX) && offer(0, 1, 0));
    CHECK(!offer(0, 2, UINT32_MAX) && !offer(0, 3, 0) && election.id == 1);
    CHECK(traffic::Route(traffic::kMsgSpawn, false, 1, 1) == traffic::Inbound::Spawn);
    CHECK(traffic::Route(traffic::kMsgSpawn, false, 0, 1) == traffic::Inbound::Ignore);
    CHECK(traffic::Route(traffic::kMsgBump, true, 2, 1) == traffic::Inbound::Bump);
    CHECK(traffic::Route(traffic::kMsgBump, true, 2, kNoPlayer) == traffic::Inbound::Ignore);

    SessionConfig cfg;
    CHECK(cfg.maxPlayers == 4);
    cfg.maxPlayers = kMaxPlayers;
    cfg.gameId = "mafia-de";
    UdpOptions udp;
    udp.loopbackOnly = true;
    udp.maxPeersPerAddress = kMaxPlayers - 1;  // every simulated client runs on this one loopback address
    std::array<std::unique_ptr<UdpTransport>, kMaxPlayers> endpoints;
    std::array<std::unique_ptr<Session>, kMaxPlayers> sessions;
    for (size_t i = 0; i < sessions.size(); ++i) {
        endpoints[i] = std::make_unique<UdpTransport>(udp);
        sessions[i] = std::make_unique<Session>(*endpoints[i], cfg);
    }
    auto& host = *sessions[0];
    server::Rules rules;
    rules.Dedicated(true);
    rules.SetProvider(kNoPlayer);
    int rejected = 0;
    host.authorizeApp = [&](uint16_t msg, PlayerId from, PlayerId to, auto bytes, Reliability rel) {
        const bool ok = rules.Allow(msg, from, to, bytes, rel, 1, true);
        if (!ok) ++rejected;
        return ok;
    };
    CHECK(host.Host(0));
    const auto address = std::string("127.0.0.1:") + std::to_string(endpoints[0]->BoundPort());
    const auto until = [&](auto done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            for (auto& s : sessions) s->Poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return done();
    };
    for (PlayerId id = 1; id < kMaxPlayers; ++id) {
        CHECK(sessions[id]->Join(address));
        CHECK(until([&] { return sessions[id]->IsActive(); }));
        CHECK(sessions[id]->LocalId() == id);
    }
    constexpr PlayerId last = kMaxPlayers - 1;
    CHECK(until([&] { return sessions[1]->Players().size() == kMaxPlayers; }));
    auto& observer = *sessions[2];
    auto& provider = *sessions[last];
    observer.On(world_sync::kProvider, [&](PlayerId from, ByteReader& r) {
        if (election.Read(from, r)) world_sync::source = election.id;
    });
    auto select = [&](PlayerId id, uint32_t epoch) {
        rules.SetProvider(id);
        ByteWriter w;
        w.U8(id);
        w.U32(epoch);
        return host.SendTo(2, world_sync::kProvider, w.Span(), Reliability::Reliable) &&
               until([&] { return election.epoch == epoch; });
    };
    CHECK(select(last, 1));
    CHECK(world_sync::Provides(provider) && !world_sync::Provides(observer) && !world_sync::RealPlayer(0));
    int received = 0, bumps = 0;
    observer.On(worldenv::kMsgWorldEnv, [&](PlayerId from, ByteReader& r) {
        worldenv::Env e;
        if (from == kHostPlayer && worldenv::Read(r, e) && e.weather == "rain") ++received;
    });
    provider.On(traffic::kMsgBump, [&](PlayerId from, ByteReader& r) {
        traffic::BumpInfo bump;
        if (from == 2 && traffic::ReadBump(r, bump) && bump.net == 5) ++bumps;
    });
    ByteWriter env;
    worldenv::Write(env, {12, 1, "rain", 1000});
    CHECK(host.SendTo(2, worldenv::kMsgWorldEnv, env.Span(), Reliability::Reliable));
    CHECK(world_sync::Send(observer, traffic::kMsgBump, traffic::PackBump({5, 1, 0, 0}), Reliability::Reliable));
    CHECK(until([&] { return received == 1 && bumps == 1; }));
    CHECK(select(kNoPlayer, 2));
    CHECK(!world_sync::Active(observer) && !world_sync::Send(observer, traffic::kMsgBump, {}, Reliability::Reliable));
    CHECK(select(1, 3));
    CHECK(provider.SendTo(2, worldenv::kMsgWorldEnv, env.Span(), Reliability::Reliable));
    CHECK(sessions[1]->SendTo(2, worldenv::kMsgWorldEnv, env.Span(), Reliability::Reliable));
    CHECK(host.SendTo(2, worldenv::kMsgWorldEnv, env.Span(), Reliability::Reliable));
    CHECK(sessions[1]->SendTo(2, 0x0201, env.Span(), Reliability::Reliable)); // dedicated has no story
    CHECK(until([&] { return received == 2 && rejected == 3; }));
    std::puts("PASS dedicated simulation provider handover, all player slots and guest reports");
    return 0;
}
