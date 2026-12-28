#include <windows.h>
#include "net/dedicated.h"
#include "game/player_state.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

using namespace mc::net;
using namespace mc::game;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

namespace {
// A private high-resolution timer avoids measuring a long scheduler tick as
// network delay. Leave the machine's global timer resolution alone.
struct PollTimer {
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                         TIMER_MODIFY_STATE | SYNCHRONIZE);
    ~PollTimer() { if (timer) CloseHandle(timer); }
    void Wait() const {
        LARGE_INTEGER delay;
        delay.QuadPart = -10000;
        if (timer && SetWaitableTimer(timer, &delay, 0, nullptr, nullptr, FALSE))
            WaitForSingleObject(timer, 20);
        else std::this_thread::sleep_for(1ms);
    }
};

int Decimal(std::string_view text, int maximum) {
    int n = 0;
    const auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, n);
    if (result.ec != std::errc{} || result.ptr != end || n < 0 || n > maximum ||
        std::to_string(n) != text) return -1;
    return n;
}

// Require a single literal unicast endpoint. No discovery or DNS requests.
bool LocalAddress(std::string_view address) {
    int parts[4];
    for (int i = 0; i < 4; ++i) {
        auto dot = address.find('.');
        if ((i == 3) != (dot == address.npos)) return false;
        parts[i] = Decimal(address.substr(0, dot), 255);
        if (parts[i] < 0) return false;
        if (i < 3) address.remove_prefix(dot + 1);
    }
    if (parts[3] == 0 || parts[3] == 255) return false;
    return parts[0] == 10 || (parts[0] == 172 && parts[1] >= 16 && parts[1] <= 31) ||
           (parts[0] == 192 && parts[1] == 168) ||
           (parts[0] == 127 && parts[1] == 0 && parts[2] == 0 && parts[3] == 1);
}

struct Observation {
    uint32_t last = 0;
    unsigned samples = 0;
    bool ready = false;
    std::vector<float> ages;
};

int Fail(const char* why) {
    std::fprintf(stderr, "NetworkCheck: %s\n", why);
    return 1;
}
}

int main(int argc, char** argv) {
    if (argc < 5 || argc > 6 || !LocalAddress(argv[1]))
        return Fail("NetworkCheck.exe PRIVATE_IPV4 PORT NAME TOTAL_GUESTS [--impaired]");
    const std::string name = argv[3];
    const int port = Decimal(argv[2], 65535);
    const int total = Decimal(argv[4], kMaxPlayers - 1);
    const bool impaired = argc == 6;
    if (port < 1 || total < 2 || name.empty() || name.size() > 24 ||
        name.find_first_not_of("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_-") != name.npos ||
        (impaired && std::string_view(argv[5]) != "--impaired"))
        return Fail("Invalid port, player name, guest count or option");

    auto cfg = NativeConfig(name);
    if (const char* password = std::getenv("JUSTADDMP_CHECK_TOKEN")) {
        cfg.password = password;
        if (cfg.password.size() != 64 || cfg.password.find_first_not_of("0123456789abcdef") != name.npos)
            return Fail("Invalid private account token");
    }
    UdpOptions options;
    options.loopbackOnly = std::string_view(argv[1]) == "127.0.0.1";
    if (impaired) {
        options.simLoss = 0.05f;
        options.simLatencyMs = 25;
        options.simJitterMs = 8;
        for (unsigned char c : name) options.simSeed = options.simSeed * 31 + c;
    }
    UdpTransport udp(options);
    Session peer(udp, std::move(cfg));
    Lobby lobby;
    lobby.Attach(peer);
    bool dedicated = false;
    bool invalid = false;
    bool ready = false;
    std::array<Observation, kMaxPlayers> stats{};
    peer.On(0x0109, [&](PlayerId from, ByteReader& bytes) {
        dedicated = from == kHostPlayer && bytes.U8() == 1 && bytes.AtEnd();
    });
    peer.On(0x0100, [&](PlayerId from, ByteReader& bytes) {
        player_wire::PlayerState state;
        uint32_t stamp = 0;
        if (!from || from >= stats.size() || from == peer.LocalId() ||
            !player_wire::Read(bytes, state, stamp) || !bytes.AtEnd() || state.health != 100 ||
            state.pos[0] != static_cast<float>(from) || stamp == 0) {
            invalid = true;
            return;
        }
        auto& remote = stats[from];
        if (stamp <= remote.last) return;
        remote.last = stamp;
        remote.ready = state.mode == 1;
        ++remote.samples;
        const float age = peer.MessageAgeMs();
        if (age >= 0) remote.ages.push_back(age);
    });
    if (!peer.Join(std::string(argv[1]) + ":" + argv[2])) return Fail("Cannot open UDP connection");
    const auto start = Clock::now();
    PollTimer timer;
    auto next = start;
    auto finish = Clock::time_point::max();
    uint32_t sent = 0;
    const auto timeout = options.loopbackOnly ? 15s : 90s;
    while (Clock::now() < start + timeout) {
        peer.Poll();
        if (invalid) return Fail("Unexpected player state. Use a dedicated test room with matching probes only");
        if (peer.State() == SessionState::Disconnected || peer.IsReconnecting())
            return Fail("Disconnected. Verify the host address, account and build");
        const auto now = Clock::now();
        if (dedicated && lobby.InGame() && lobby.GameMode() == 0 && peer.ClockSynced() && now >= next) {
            player_wire::PlayerState state;
            state.health = 100;
            state.pos[0] = static_cast<float>(peer.LocalId());
            state.pos[1] = std::sin(static_cast<float>(sent) * 0.05f);
            state.mode = ready ? 1 : 0;
            ByteWriter sample;
            player_wire::Write(sample, state, ++sent);
            if (!peer.Broadcast(0x0100, sample.Span(), Reliability::Unreliable))
                return Fail("Could not queue a state sample");
            peer.Flush();
            next = now + 33ms;
        }
        int sampled = 0, confirmed = 0;
        for (const auto& remote : stats) {
            if (remote.ages.size() >= 60) ++sampled;
            if (remote.ready) ++confirmed;
        }
        // Signal completion via the walk bit in the probe's synthetic state.
        // Keep transmitting until each remote peer has completed its own sample.
        if (sampled == total - 1 && peer.Players().size() == static_cast<size_t>(total + 1)) ready = true;
        if (ready && confirmed == total - 1 && finish == Clock::time_point::max()) finish = now + 1500ms;
        if (now >= finish) break;
        timer.Wait();
    }
    if (Clock::now() < finish) {
        std::fprintf(stderr, "dedicated=%d lobby=%d clock=%d guestsExpected=%d sent=%u\n",
            int(dedicated), int(lobby.InGame()), int(peer.ClockSynced()), total, sent);
        for (unsigned id = 1; id < stats.size(); ++id) {
            const auto& s = stats[id];
            if (s.samples) std::fprintf(stderr, "peer=%u timed=%zu ready=%d\n", id, s.ages.size(), int(s.ready));
        }
        return Fail("Timed out awaiting dedicated lobby, synced clocks or 60 samples per remote guest");
    }
    const auto* host = peer.FindPlayer(kHostPlayer);
    PeerStats transport;
    if (!host || !udp.GetStats(host->peer, transport)) return Fail("Host transport stats unavailable");
    std::printf("{\"id\":%u,\"sent\":%u,\"hostRttMs\":%.2f,\"clockErrorMs\":%.2f,\"peers\":[",
        unsigned(peer.LocalId()), sent, transport.rttMs, peer.ClockErrorMs());
    bool first = true;
    for (unsigned id = 1; id < stats.size(); ++id) {
        auto& s = stats[id];
        if (s.ages.empty()) continue;
        std::sort(s.ages.begin(), s.ages.end());
        std::printf("%s{\"id\":%u,\"received\":%u,\"p50Ms\":%.2f,\"p95Ms\":%.2f}",
            first ? "" : ",", id, s.samples, s.ages[s.ages.size()/2], s.ages[(s.ages.size()*95)/100]);
        first = false;
    }
    std::puts("]}");
    peer.Leave();
}
