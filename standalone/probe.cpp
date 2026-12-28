// Offline native client pair, run by verify.mjs.
#include "net/dedicated.h"
#include "game/player_state.h"
#include "game/server_rules.h"
#include <chrono>
#include <thread>
#include <cstdio>
using namespace mc::net;
using namespace mc::game;

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "failed at line %d: %s\n", __LINE__, #c); return 1; } } while (0)

int main(int argc, char** argv) {
    CHECK(argc == 2);
    const std::string address = std::string("127.0.0.1:") + argv[1];
    UdpTransport first, second;
    Session a(first, NativeConfig("Driver")), b(second, NativeConfig("Rival"));
    Lobby lobby;
    lobby.Attach(a);
    bool dedicated = false, message = false, health = false, outfit = false, replay = false, denied = false;
    bool leaked = false;
    a.On(0x0109, [&](PlayerId from, ByteReader& r) {
        dedicated = from == kHostPlayer && r.U8() == 1 && r.AtEnd();
    });
    a.On(0x0108, [&](PlayerId from, ByteReader& r) {
        if (!dedicated || from != kHostPlayer) return;
        switch (r.U8()) {
        case 1: message = r.Str(256) == "Welcome Driver" && r.AtEnd(); break;
        case 2: health = r.U8() == 90 && r.AtEnd(); break;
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
    CHECK(until([&] { return dedicated && message && health && outfit && lobby.InGame(); }));
    CHECK(lobby.GameMode() == 0 && a.LocalId() == 1);
    player_wire::PlayerState state;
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
    CHECK(until([&] { return replay; }));
    CHECK(b.Broadcast(0x0100, sample.Span(), Reliability::Unreliable));
    CHECK(until([&] { return denied; }));
    CHECK(!leaked);
    a.Leave();
    b.Leave();
    std::puts("PASS native SDK commands, lobby, late join and seat correction");
}
