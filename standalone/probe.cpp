// Offline native client pair, run by verify.mjs.
#include "net/dedicated.h"
#include "game/player_state.h"
#include "game/world_env.h"
#include "game/server_rules.h"
#include "game/world_provider.h"
#include "game/traffic_model.h"
#include "game/ped_model.h"
#include <chrono>
#include <thread>
#include <cstdio>
using namespace mc::net;
using namespace mc::game;

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "failed at line %d: %s\n", __LINE__, #c); return 1; } } while (0)

int main(int argc, char** argv) {
    CHECK(argc == 3 || argc == 4);
    const bool resumed = std::string_view(argv[2])=="4";
    const bool simulated = resumed || std::string_view(argv[2])=="3";
    CHECK((argc==4)==resumed);
    const float minimum = resumed ? std::stof(argv[3]) : 17.f;
    const auto expected = std::string("Welcome Driver ") + argv[2] + " " + argv[2];
    const std::string address = std::string("127.0.0.1:") + argv[1];
    UdpTransport first, second;
    auto driver = NativeConfig("Driver"), rival = NativeConfig("Rival");
    driver.password = std::string(64, 'a');
    rival.password = std::string(64, 'b');
    Session a(first, driver), b(second, rival);
    Lobby lobby;
    lobby.Attach(a);
    bool dedicated = false, message = false, health = false, outfit = false, replay = false, denied = false;
    bool leaked = false, weapon = false, climate = false;
    a.On(worldenv::kMsgWorldEnv, [&](PlayerId from, ByteReader& r) {
        worldenv::Env e;
        climate = from == 0 && worldenv::Read(r, e) && e.t >= minimum && e.t < 18 && e.flow == (simulated?1:0) && e.weather == "_default_game_rainy";
    });
    bool cars = false, people = false;
    float carX = -1, pedX = -1;
    b.On(traffic::kMsgSpawn,[&](PlayerId id, ByteReader& r) {
        std::vector<traffic::SpawnInfo> v;
        cars = !id && traffic::ReadSpawns(r,v) && v.size()==1 && v[0].model=="taxi" && (!resumed || v[0].st.pos.x>.5f);
    });
    b.On(ped::kMsgSpawn,[&](PlayerId id, ByteReader& r) {
        std::vector<ped::PedSpawnInfo> v;
        people = !id && ped::ReadSpawns(r,v) && v.size()==1 && (!resumed || v[0].st.pos.x>.5f);
    });
    b.On(traffic::kMsgStates,[&](PlayerId id, ByteReader& r) {
        std::vector<traffic::CarState> v;
        uint32_t ms;
        if (!id && traffic::ReadStates(r,ms,v) && v.size()==1 && v[0].net==1) carX = v[0].pos.x;
    });
    b.On(ped::kMsgStates,[&](PlayerId id, ByteReader& r) {
        std::vector<ped::PedState> v;
        uint32_t ms;
        if (!id && ped::ReadStates(r,ms,v) && v.size()==1 && v[0].net==2) pedX = v[0].pos.x;
    });
    PlayerId provider = kNoPlayer;
    b.On(0x010A, [&](PlayerId from, ByteReader& r) {
        if (from == 0) provider = r.U8();
    });
    a.On(0x0109, [&](PlayerId from, ByteReader& r) {
        dedicated = from == kHostPlayer && r.U8() == 1 && r.AtEnd();
    });
    a.On(0x0108, [&](PlayerId from, ByteReader& r) {
        if (!dedicated || from != kHostPlayer) return;
        switch (r.U8()) {
        case 1: message = r.Str(256) == expected && r.AtEnd(); break;
        case 2: health = r.U8() == 90 && r.AtEnd(); break;
        case 5: weapon = r.Str(32) == "rev_alf_a_v1" && r.AtEnd(); break;
        case 4: outfit = r.Str(64) == "tommy_suit" && r.AtEnd(); break;
        }
    });
    b.On(0x0108, [&](PlayerId, ByteReader&) { leaked = true; });
    b.On(server::kReplay, [&](PlayerId from, ByteReader& r) {
        player_wire::PlayerState state;
        uint32_t stamp;
        replay = from == 0 && r.U8() == a.LocalId() && r.U16() == 0 &&
            player_wire::Read(r,state,stamp) && stamp == 101 && state.vehId == 44 && state.health == 90;
    });
    b.On(server::kSeatDenied, [&](PlayerId from, ByteReader& r) {
        denied = from == 0 && !r.U8() && r.U32() == 44 && !r.U8() && r.U8() == a.LocalId() && r.AtEnd();
    });
    auto until = [&](auto ok) {
        for (int i=0; i<3000 && !ok(); ++i) {
            a.Poll(); b.Poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return ok();
    };
    CHECK(a.Join(address));
    CHECK(until([&] { return dedicated; }));
    ByteWriter request;
    request.Str("/check");
    CHECK(a.SendToHost(0x010C, request.Span(), Reliability::Reliable));
    CHECK(until([&] { return dedicated && climate && message && health && outfit && weapon && lobby.InGame(); }));
    CHECK(lobby.GameMode() == 0 && a.LocalId() == 1);
    const uint8_t ready[] = {1};
    CHECK(a.SendToHost(0x010B, ready, Reliability::Reliable));
    player_wire::PlayerState state;
    state.weapon = "rev_alf_a_v1";
    state.health = 90;
    state.flags = player_wire::kInVehicle;
    state.vehId = 44;
    state.model = "taxi";
    ByteWriter sample;
    player_wire::Write(sample, state, 101);
    CHECK(a.Broadcast(0x0100, sample.Span(), Reliability::Unreliable));
    a.Flush();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(b.Join(address));
    CHECK(until([&] { return replay && provider == (simulated ? world_sync::kHeadless : a.LocalId()); }));
    CHECK(b.Broadcast(0x0100, sample.Span(), Reliability::Unreliable));
    CHECK(until([&] { return denied; }));
    CHECK(!leaked);
    CHECK(b.SendToHost(0x010B, ready, Reliability::Reliable));
    a.Leave();
    if (simulated) {
        CHECK(until([&] { return cars && people && carX>.5f && pedX>.5f && !b.FindPlayer(1); }));
        float x = carX, y = pedX;
        CHECK(until([&] { return carX>x+.1f && pedX>y+.1f; }));
        CHECK(provider == world_sync::kHeadless);
        std::puts("PASS independent traffic and pedestrians after first guest leaves");
    } else CHECK(until([&] { return provider == b.LocalId(); }));
    b.Leave();
    std::puts("PASS native SDK commands, lobby, late join and seat correction");
}
