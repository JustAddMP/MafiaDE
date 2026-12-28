// Native Free Ride host. No game DLL, graphics, Steam or retail installation.
#include <windows.h>
#include "net/dedicated.h"
#include "game/server_rules.h"
#include "game/characters.h"
#include <charconv>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <sstream>

namespace {
using namespace mc::net;
using namespace mc::game;

double Now() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

bool Number(std::string_view s, unsigned& n) {
    auto r = std::from_chars(s.data(), s.data()+s.size(), n);
    return r.ec == std::errc{} && r.ptr == s.data()+s.size();
}

bool Text(const std::string& s) {
    if (s.empty() || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(),
                                         static_cast<int>(s.size()), nullptr, 0)) return false;
    for (unsigned char c : s) if (c < 32 || c == 127) return false;
    return s.find_first_not_of(' ') != std::string::npos;
}

std::string Decode(std::string_view hex) {
    if (hex.size() > 512 || hex.size() % 2) return {};
    std::string s;
    for (size_t i=0; i<hex.size(); i+=2) {
        unsigned byte;
        const char* p = hex.data()+i;
        auto r = std::from_chars(p, p+2, byte, 16);
        if (r.ec != std::errc{} || r.ptr != p+2) return {};
        s.push_back(static_cast<char>(byte));
    }
    return s;
}

struct Guest {
    uint32_t generation = 0;
    std::string name;
    int health = 100;
    std::string outfit;

    void Emit(PlayerId id, const char* event) const {
        std::cout << R"({"v":1,"game":"mafia-de","event":")" << event
                  << R"(","player":{"id":)" << int(id) << R"(,"joinSeq":)" << generation
                  << R"(,"name":)" << std::quoted(name) << R"(,"health":)" << health;
        if (!outfit.empty()) std::cout << R"(,"outfit":)" << std::quoted(outfit);
        std::cout << "}}" << std::endl;
    }
};

struct Room {
    server::Rules rules;
    Guest guests[kMaxPlayers];
    Dedicated host;
    Session& session;
    explicit Room(bool lan, bool pvp) : host(NativeConfig("Free Ride Server"), lan), session(host.session) {
        session.authorizeApp = [this,pvp](uint16_t msg, PlayerId from, PlayerId to, auto bytes, Reliability rel) {
            if (msg == 0x0400 && (to >= kMaxPlayers || !guests[to].generation)) return false;
            const bool ok = rules.Allow(msg, from, to, bytes, rel, Now(), pvp);
            if (ok && (msg == 0x0100 || msg == 0x0400)) Update(msg == 0x0400 ? to : from);
            return ok;
        };
        session.onPlayerJoined = [this](const PlayerInfo& p) {
            auto& guest = guests[p.id];
            guest = {};
            guest.generation = p.joinSeq;
            guest.name = Text(p.name) && p.name.size() <= 64 ? p.name : "Guest";
            const uint8_t version[] = {1};
            session.SendTo(p.id, 0x0109, version, Reliability::Reliable);
            for (PlayerId i=1; i<kMaxPlayers; ++i) {
                ByteWriter w;
                if (i != p.id && guests[i].generation && rules.Replay(i, w))
                    session.SendTo(p.id, server::kReplay, w.Span(), Reliability::Reliable);
            }
            guest.Emit(p.id, "playerConnect");
        };
        session.onPlayerDropped = session.onPlayerLeft = [this](const PlayerInfo& p, const std::string&) {
            auto& guest = guests[p.id];
            if (guest.generation) guest.Emit(p.id, "playerDisconnect");
            guest = {};
            rules.Drop(p.id);
        };
    }
    void Update(PlayerId id) {
        auto& g = guests[id];
        const int hp = rules.State().Health(id);
        if (!g.generation || hp < 0 || hp == g.health) return;
        g.health = hp;
        g.Emit(id, hp ? "playerUpdate" : "playerDeath");
    }
    void Command(const std::string& line) {
        std::istringstream input(line);
        std::string verb, slot, sequence, arg, extra;
        unsigned target, generation;
        if (!(input >> verb >> slot >> sequence) || !Number(slot, target) || target == 0 ||
            target >= kMaxPlayers || !Number(sequence, generation) || !generation) return;
        const PlayerId id = static_cast<PlayerId>(target);
        auto& g = guests[id];
        if (g.generation != generation) return;
        input >> arg;
        if (input >> extra) return;
        ByteWriter w;
        if (verb == "message") {
            const auto message = Decode(arg);
            if (!Text(message)) return;
            w.U8(1);
            w.Str(message);
        } else if (verb == "health" || verb == "respawn") {
            unsigned hp = 100;
            if (verb == "health") {
                if (!Number(arg, hp) || hp > 100) return;
                w.U8(2);
                w.U8(static_cast<uint8_t>(hp));
            } else {
                if (!arg.empty() || g.health) return;
                w.U8(3);
            }
            if (!rules.SetHealth(id, static_cast<int>(hp), Now())) return;
            rules.TakeCorrection(id);  // 0x0108 below already carries the initial assignment
            Update(id);
        } else if (verb == "outfit") {
            size_t character, outfit;
            if (arg.size() > 64 || !characters::Find(arg, &character, &outfit) || g.outfit == arg) return;
            g.outfit = arg;
            w.U8(4);
            w.Str(arg);
            g.Emit(id, "playerUpdate");
        } else return;
        session.SendTo(id, 0x0108, w.Span(), Reliability::Reliable);
    }
    void Flush() {
        for (PlayerId i=1; i<kMaxPlayers; ++i) {
            if (!guests[i].generation) continue;
            const auto d = rules.TakeDenial(i);
            if (d.entity) {
                ByteWriter w;
                w.U8(static_cast<uint8_t>(d.entity >> 32));
                w.U32(static_cast<uint32_t>(d.entity));
                w.U8(d.seat);
                w.U8(d.keeper);
                session.SendTo(i, server::kSeatDenied, w.Span(), Reliability::Reliable);
            }
            const auto correction = rules.TakeCorrection(i);
            if (correction.flags) {
                ByteWriter w;
                server::WriteCorrection(w, correction);
                session.SendTo(i, server::kCorrection, w.Span(), Reliability::Reliable);
            }
        }
        session.Flush();
    }
};

// Drain a bounded amount per poll so an active script cannot starve the socket.
bool Commands(Room& room) {
    static HANDLE pipe = GetStdHandle(STD_INPUT_HANDLE);
    static bool scripted = GetFileType(pipe) == FILE_TYPE_PIPE;
    static std::string line;
    if (!scripted) return true;
    DWORD available = 0;
    if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr)) return false;
    if (!available) return true;
    char buffer[4096];
    DWORD size = 0;
    if (!ReadFile(pipe, buffer, std::min<DWORD>(available, sizeof buffer), &size, nullptr)) return false;
    for (DWORD i=0; i<size; ++i) {
        const char c = buffer[i];
        if (c == '\n') {
            if (line == "stop") return false;
            room.Command(line);
            line.clear();
        } else if (c != '\r') {
            if (line.size() >= 1024) return false;
            line += c;
        }
    }
    return true;
}
} // namespace

int main(int argc, char** argv) {
    unsigned port = mc::GetGameInfo().defaultPort;
    bool lan = false, pvp = false;
    for (int i=1; i<argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--lan") lan = true;
        else if (arg == "--pvp") pvp = true;
        else if (arg != "--port" || ++i == argc || !Number(argv[i], port) || port > 65535) return 2;
    }
    Room room(lan, pvp);
    if (!room.host.Start(static_cast<uint16_t>(port), 0)) {
        std::cerr << "Cannot start UDP host: " << room.session.LastError() << std::endl;
        return 1;
    }
    std::cout << R"({"v":1,"game":"mafia-de","port":)" << room.host.Port() << "}" << std::endl;
    // Avoid the default Windows sleep quantum on idle polls without changing
    // timer resolution for other applications on this machine.
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                          TIMER_MODIFY_STATE | SYNCHRONIZE);
    LARGE_INTEGER due{};
    due.QuadPart = -10000;  // relative millisecond
    while (Commands(room)) {
        room.host.Poll();
        room.Flush();
        if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
            WaitForSingleObject(timer, 20);
        else
            Sleep(1);
    }
    if (timer) CloseHandle(timer);
    room.host.Stop();
}
