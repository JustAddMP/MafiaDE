// Three local transports, game-free. Exchange test claims over real UDP using the same lag profiles as onepc.
// Exercise the production seat rules on both guests after reordered, competing claims reach the host.
#include <windows.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include "game/seats.h"
#include "net/net_sim.h"
#include "net/udp_transport.h"

namespace {
using namespace mc;
using namespace mc::game::seats;
using Clock = std::chrono::steady_clock;

bool Run(const char* profile, float expectedLoss, bool reverse) {
    net::UdpOptions options;
    options.ioPump = true;
    net::NetSim sim;
    if (!net::ParseNetSim(profile, sim)) return false;
    net::ApplyNetSim(sim, options);
    if (std::abs(options.simLoss - expectedLoss) > 0.00001f) return false;
    options.simSeed = 7;
    net::UdpTransport host(options);
    options.simSeed = 11;
    net::UdpTransport first(options);
    options.simSeed = 17;
    net::UdpTransport second(options);
    if (!host.Host(0)) return false;
    const auto addr = "127.0.0.1:" + std::to_string(host.BoundPort());
    net::UdpTransport* guests[] = {&first, &second};
    net::PeerId links[2]{}, peers[2]{};
    for (int i : {0, 1}) links[i] = guests[i]->Connect(addr);
    bool connected[2]{}, confirmed[2]{};
    int reports[2]{};
    const auto deadline = Clock::now() + std::chrono::seconds(6);
    auto next = Clock::now();
    while (Clock::now() < deadline) {
        host.Poll([&](const net::Event& event) {
            if (event.type != net::EventType::Message || event.data.size() != 2) return;
            int i = event.data[0] - 1;
            if (i < 0 || i > 1 || event.data[1] != 1) return;
            peers[i] = event.peer;
            ++reports[i];
        });
        for (int i : {0, 1}) {
            guests[i]->Poll([&](const net::Event& event) {
                if (event.type == net::EventType::Connected) connected[i] = true;
                if (event.type != net::EventType::Message || event.data.size() != 4) return;
                const auto data = event.data;
                const std::vector<Claim> claims{{data[0], data[1]}, {data[2], data[3]}};
                const auto id = static_cast<uint8_t>(i + 1);
                confirmed[i] = YieldSeat(id, 1, 3, 4, claims) == (i ? 2 : kStay) &&
                               YieldSeat(id, 1, 2, 0, claims) == (i ? kNoSeat : kStay) &&
                               WheelKeeper(3, data[0], data[2]) == 1;
            });
        }
        if (confirmed[0] && confirmed[1] && reports[0] >= 30 && reports[1] >= 30) return true;
        if (Clock::now() >= next) {
            next = Clock::now() + std::chrono::milliseconds(16);
            for (int i : {0, 1}) {
                if (!connected[i]) continue;
                const uint8_t claim[] = {static_cast<uint8_t>(i + 1), 1};
                guests[i]->Send(links[i], claim, net::Reliability::Unreliable);
                guests[i]->Flush();
            }
            if (peers[0] && peers[1]) {
                const uint8_t claims[] = {static_cast<uint8_t>(reverse ? 2 : 1), 1,
                                          static_cast<uint8_t>(reverse ? 1 : 2), 1};
                for (auto peer : peers) host.Send(peer, claims, net::Reliability::Unreliable);
                host.Flush();
            }
        }
        Sleep(1);
    }
    return false;
}
}  // namespace

int main() {
    for (bool reverse : {false, true}) {
        if (!Run("latency=8,jitter=2,loss=0,dup=0", 0.0f, reverse)) return 1;
        if (!Run("latency=40,jitter=15,loss=2,dup=0", 0.02f, reverse)) return 2;
    }
    std::puts("PASS three UDP transports, both orders, default and 2 percent loss profiles");
}
