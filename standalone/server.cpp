// Native Free Ride host. No game DLL, graphics, Steam or retail installation.
#include <windows.h>
#include "net/dedicated.h"
#include "net/discovery.h"
#include "game/server_rules.h"
#include "game/world_env.h"
#include "game/characters.h"
#include "game/world_provider.h"
#include "game/police_model.h"
#include "persistence.h"
#include "interactions.h"
#include <charconv>
#include <chrono>
#include <iomanip>
#include <fstream>
#include <set>
#include <filesystem>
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
    int health = 100, notifiedRounds = -1;
    ambient::Point previous{}, velocity{};
    double sampled = 0, lastWanted = 0;
    uint16_t wantedSeq = 0;
    bool pursued=false, hunt=false;
    uint8_t level=0;
    double nextChase=0;
    bool ready = false, spawned = false, wanted = false;
    double reported = 0, commandAt = 0, respawnAt = 0;
    std::string outfit, account;

    void Emit(PlayerId id, const char* event, const std::string& text = {}) const {
        std::cout << R"({"v":1,"game":"mafia-de","event":")" << event
                  << R"(","player":{"id":)" << int(id) << R"(,"joinSeq":)" << generation
                  << R"(,"name":)" << std::quoted(name) << R"(,"health":)" << health;
        if (!outfit.empty()) std::cout << R"(,"outfit":)" << std::quoted(outfit);
        std::cout << "}";
        if (!account.empty() && std::string_view(event) == "playerConnect")
            std::cout << ",\"account\":" << std::quoted(account);
        if (!text.empty()) std::cout << ",\"text\":" << std::quoted(text);
        std::cout << "}" << std::endl;
    }
};

SessionConfig RoomConfig() {
    auto cfg = NativeConfig("Free Ride Server");
    cfg.maxPlayers = kMaxPlayers;
    return cfg;
}

struct Room {
    double clockAt = Now(), nextClock = 0;
    worldenv::Env clock{12, 1, "_default_game", 0, true};
    bool LoadClock() {
        const auto file = _wgetenv(L"JUSTADDMP_WORLD");
        if (!file) return true;
        std::ifstream input{std::filesystem::path(file)};
        std::string extra;
        if (!(input >> clock.t >> clock.flow >> clock.weather) || input >> extra) return false;
        if (!std::isfinite(clock.t) || clock.t < 0 || clock.t >= 24 ||
            !std::isfinite(clock.flow) || clock.flow < 0 || clock.flow > 20) return false;
        return clock.weather == "_default_game" || clock.weather == "_default_game_rainy" ||
               clock.weather == "_default_game_foggy" || clock.weather == "day_cycle_01";
    }
    persistence::Store store;
    double nextSave = 0;
    worldenv::Env Current(double now) const {
        auto env = clock;
        env.t = static_cast<float>(worldenv::Wrap24(env.t + (now-clockAt)*env.flow*worldenv::kDefaultRate));
        return env;
    }
    void Clock(double now) {
        if (store.Finished() && !store.Join()) std::cerr << "Cannot flush JUSTADDMP_STATE\n";
        if (now >= nextSave && !store.Busy()) {
            if (!store.Save(Current(now),simulation,true)) std::cerr << "Cannot checkpoint JUSTADDMP_STATE\n";
            nextSave = now+30;
        }
        if (now < nextClock || session.Players().size() < 2) return;
        auto env = Current(now);
        env.sampleMs = session.SessionTimeMs();
        ByteWriter w;
        worldenv::Write(w, env);
        session.Broadcast(worldenv::kMsgWorldEnv, w.Span(), Reliability::Reliable);
        nextClock = now + worldenv::kSendPeriodS;
    }
    PlayerId provider = kNoPlayer;
    uint32_t epoch = 1;
    void Announce(PlayerId id) {
        ByteWriter w;
        w.U8(provider == kHostPlayer ? world_sync::kHeadless : provider);
        w.U32(epoch);
        session.SendTo(id, 0x010A, w.Span(), Reliability::Reliable);
    }
    ambient::Simulation simulation;
    double lastStep = 0, nextFrame = 0;
    unsigned frame = 0;
    bool LoadRoutes() {
        const auto file = _wgetenv(L"JUSTADDMP_ROUTES");
        if (!file) return true;
        std::ifstream input{std::filesystem::path(file)};
        if (!simulation.Load(input)) return false;
        rules.SetProvider(provider = kHostPlayer);
        lastStep = Now();
        interactions.Attach();
        session.On(police::kMsgState, [this](PlayerId id, ByteReader& r) {
            police::WantedState state;
            uint16_t seq;
            if (!id || id>=kMaxPlayers || !police::ReadState(r,state,seq)) return;
            auto& g = guests[id];
            double now = Now();
            if (g.lastWanted && now-g.lastWanted<10 && static_cast<int16_t>(seq-g.wantedSeq)<=0) return;
            g.wantedSeq = seq;
            g.lastWanted = now;
            g.wanted = state.Wanted() && !(state.flags & (police::kDecaying | police::kOffencesOff));
            g.hunt=state.Hunt();
            g.level=state.level;
        });
        return true;
    }
    void Simulate(double now) {
        if (provider != kHostPlayer || now < nextFrame) return;
        std::vector<ambient::Body> players;
        for (PlayerId i=1; i<kMaxPlayers; ++i) {
            auto& g = guests[i];
            if (!g.ready || now-g.reported>=8) {
                interactions.Ready(i,false,true);
                g.spawned = g.wanted = g.ready = false;
                continue;
            }
            const auto* p = rules.State().Find(i);
            if (!p || !p->positioned || !p->health) continue;
            auto pos = p->position;
            if (now-g.sampled>.75 || (p->entity && p->seat!=0)) continue;
            players.push_back({{pos[0],pos[1],pos[2]},p->entity ? 2.2f : .4f,
                               g.wanted && now-g.lastWanted<3,g.velocity,i});
        }
        for (auto& [key,c]:simulation.world.cars) {
            if (!(c.flags&parked::kWrecked)) players.push_back({{c.t[0],c.t[1],c.t[2]},2.2f});
        }
        interactions.Fires(now-lastStep);
        simulation.Advance(now-lastStep,players);
        lastStep = now;
        nextFrame = now+.05;
        std::vector<traffic::SpawnInfo> cars;
        std::vector<ped::PedSpawnInfo> people;
        simulation.Snapshot(cars,people);
        std::vector<traffic::CarState> cs;
        std::vector<ped::PedState> ps;
        ++frame;
        auto ms = static_cast<uint32_t>(static_cast<uint64_t>(now*1000));

        for (PlayerId i=1; i<kMaxPlayers; ++i) {
            auto& g = guests[i];
            if (!g.ready || !g.generation) continue;
            auto chase=simulation.Chase(i,g.previous);
            if (g.pursued!=chase.active || (chase.active && now>=g.nextChase)) {
                chase.hunt=chase.active && g.hunt;
                chase.level=chase.active?g.level:0;
                ByteWriter report;
                police::WriteChase(report,chase);
                if (session.SendTo(i,police::kMsgChase,report.Span(),Reliability::Reliable)) {
                    g.pursued=chase.active;
                    g.nextChase=now+police::kChaseInterval;
                }
            }
            const bool full = !g.spawned || now-g.sampled>.75 || (frame+i)%4==0;
            if (!g.spawned) {
                if (!cars.empty() && !session.SendTo(i,traffic::kMsgSpawn,traffic::PackSpawns(cars),Reliability::Reliable)) continue;
                if (!people.empty() && !session.SendTo(i,ped::kMsgSpawn,ped::PackSpawns(people),Reliability::Reliable)) continue;
                g.spawned = true;
            }
            // Stagger background updates per guest. Preserve full cadence for
            // nearby actors and send the first full frame after every spawn.
            cs.clear();
            ps.clear();
            for (auto& c : cars) if (full || ambient::Distance(g.previous,c.st.pos)<120) cs.push_back(c.st);
            for (auto& p : people) if (full || ambient::Distance(g.previous,p.st.pos)<75) ps.push_back(p.st);
            for (auto& packet : traffic::PackStates(ms,cs))
                session.SendTo(i,traffic::kMsgStates,packet,Reliability::Unreliable);
            for (auto& packet : ped::PackStates(ms,ps))
                session.SendTo(i,ped::kMsgStates,packet,Reliability::Unreliable);
        }
    }
    void Elect() {
        if (provider == kHostPlayer) return;
        const auto now = Now();
        auto ready = [&](PlayerId id) {
            return id < kMaxPlayers && guests[id].generation && guests[id].ready && now-guests[id].reported < 8;
        };
        if (ready(provider)) return;
        PlayerId next = kNoPlayer;
        for (PlayerId i=1; i<kMaxPlayers; ++i) if (ready(i)) { next = i; break; }
        if (provider == next) return;
        rules.SetProvider(provider = next);
        ++epoch;
        for (PlayerId i=1; i<kMaxPlayers; ++i) if (guests[i].generation) Announce(i);
    }
    bool LoadAccounts() {
        const auto path = _wgetenv(L"JUSTADDMP_ACCOUNTS");
        if (!path) return true;
        std::ifstream file{std::filesystem::path(path)};
        std::map<std::string, std::string> accounts;
        std::set<std::string> tokens;
        std::string line;
        while (std::getline(file, line)) {
            if (line.empty()) continue;
            const auto split = line.find(' ');
            if (!split || split > 32) return false;
            const auto name = line.substr(0, split);
            const auto token = line.substr(split+1);
            if (name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos ||
                token.size() != 64 || token.find_first_not_of("0123456789abcdef") != std::string::npos ||
                !accounts.emplace(name, token).second || !tokens.insert(token).second) return false;
        }
        if (!file.eof() || accounts.empty()) return false;
        session.accountPassword = [accounts = std::move(accounts)](const std::string& name) {
            auto it = accounts.find(name);
            return it == accounts.end() ? std::string{} : it->second;
        };
        return true;
    }
    // Retain combat state for an authenticated account for this room's
    // lifetime. Anonymous players can resume only via Core's held-slot token.
    struct Life { int hp=100, ammo=-1; double respawn=0; bool saved=false; };
    std::map<std::string,Life> accountsInRoom;
    Life held[kMaxPlayers];
    int rounds=-1;
    bool LoadAmmo() {
        const auto raw=std::getenv("JUSTADDMP_AMMO");
        if (!raw) return true;
        unsigned n=0;
        if (!Number(raw,n) || n>10000) return false;
        rounds=static_cast<int>(n);
        return true;
    }
    void Refill(PlayerId id) {
        rules.SetAmmo(id,rounds);
        guests[id].notifiedRounds=-1;
    }
    server::Rules rules;
    Guest guests[kMaxPlayers];
    Dedicated host;
    Session& session;
    ambient::Interactions interactions{simulation,session};
    explicit Room(bool lan, bool pvp) : host(RoomConfig(), lan), session(host.session) {
        rules.SetProvider(kNoPlayer);
        rules.Dedicated(true);
        session.On(0x010B, [this](PlayerId id, ByteReader& r) {
            guests[id].ready = r.U8() != 0;
            guests[id].reported = Now();
            interactions.Ready(id,guests[id].ready,provider==kHostPlayer);
            Elect();
        });
        session.On(0x010C, [this](PlayerId id, ByteReader& r) {
            auto cmd = r.Str(256);
            auto& g = guests[id];
            if (r.Ok() && r.AtEnd() && Text(cmd) && cmd.starts_with("/") && Now() >= g.commandAt) {
                g.commandAt = Now() + 0.25;
                g.Emit(id, "playerCommand", cmd);
            }
        });
        session.authorizeApp = [this,pvp](uint16_t msg, PlayerId from, PlayerId to, auto bytes, Reliability rel) {
            if (msg == 0x0400 && (to >= kMaxPlayers || !guests[to].generation)) return false;
            const bool ok = rules.AllowSession(session, msg, from, to, bytes, rel, Now(), pvp);
            if (ok && from && from<kMaxPlayers) {
                if (msg==0x0100) interactions.Sample(from,bytes,Now());
                if (msg==0x0101) return interactions.Park(from,bytes,Now());
            }
            if (ok && msg == 0x0100 && from && from<kMaxPlayers && provider==kHostPlayer) {
                auto& g = guests[from];
                const auto* p = rules.State().Find(from);
                if (p && p->positioned) {
                    auto pos = p->position;
                    ambient::Point current{pos[0],pos[1],pos[2]};
                    double now = Now(), dt = now-g.sampled;
                    if (dt>=.02) {
                        auto delta = ambient::Offset(current,g.previous);
                        float speed = ambient::Distance(current,g.previous)/static_cast<float>(dt);
                        g.velocity = dt<.4 && speed<(p->entity?80:12)
                            ? ambient::Along({},delta,static_cast<float>(1/dt)) : ambient::Point{};
                        g.previous = current;
                        g.sampled = now;
                    }
                }
            }
            if (ok && (msg == 0x0100 || msg == 0x0400)) Update(msg == 0x0400 ? to : from);
            return ok;
        };
        auto joined = [this](const PlayerInfo& p, bool resume) {
            auto& guest = guests[p.id];
            guest = {};
            guest.generation = p.joinSeq;
            Refill(p.id);
            Life life;
            if (session.accountPassword) {
                guest.account=p.name;
                life=accountsInRoom[p.name];
                accountsInRoom.erase(p.name);
            } else if (resume) life=held[p.id];
            held[p.id]={};
            guest.name = Text(p.name) && p.name.size() <= 64 ? p.name : "Guest";
            const uint8_t version[] = {1};
            session.SendTo(p.id, 0x0109, version, Reliability::Reliable);
            if (life.saved) {
                bool revived=!life.hp && Now()>=life.respawn;
                guest.health=revived?100:life.hp;
                guest.respawnAt=guest.health?0:life.respawn;
                if (!revived) rules.SetAmmo(p.id,life.ammo);
                rules.SetHealth(p.id,guest.health,Now());
                rules.TakeCorrection(p.id);
                ByteWriter w;
                if (revived) w.U8(3);
                else { w.U8(2); w.U8(static_cast<uint8_t>(guest.health)); }
                session.SendTo(p.id,0x0108,w.Span(),Reliability::Reliable);
            }
            for (PlayerId i=1; i<kMaxPlayers; ++i) {
                ByteWriter w;
                if (i != p.id && guests[i].generation && rules.Replay(i, w))
                    session.SendTo(p.id, server::kReplay, w.Span(), Reliability::Reliable);
            }
            Announce(p.id);
            nextClock = 0;
            guest.Emit(p.id, "playerConnect");
        };
        session.onPlayerJoined=[joined](const PlayerInfo& p){joined(p,false);};
        session.onPlayerResumed=[joined](const PlayerInfo& p){joined(p,true);};
        auto left=[this](const PlayerInfo& p, bool temporary) {
            auto& guest = guests[p.id];
            if (!temporary) held[p.id]={};
            if (!guest.generation) return;
            Life life{guest.health,rules.Ammo(p.id),guest.respawnAt,true};
            if (!guest.account.empty()) accountsInRoom[guest.account]=life;
            else if (temporary) held[p.id]=life;
            guest.Emit(p.id,"playerDisconnect");
            guest = {};
            interactions.Drop(p.id,Now());
            rules.Drop(p.id);
            Elect();
        };
        session.onPlayerDropped=[left](const PlayerInfo& p,const std::string&){left(p,true);};
        session.onPlayerLeft=[left](const PlayerInfo& p,const std::string&){left(p,false);};
    }
    void Update(PlayerId id) {
        auto& g = guests[id];
        const int hp = rules.State().Health(id);
        if (!g.generation || hp < 0 || hp == g.health) return;
        if (!g.health && hp>0) Refill(id);
        g.health = hp;
        g.respawnAt = hp ? 0 : Now() + 5;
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
        } else if (verb == "weapon") {
            if (!rules.Equip(id, arg)) return;
            w.U8(5);
            w.Str(arg);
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
        Elect();
        const auto now = Now();
        Clock(now);
        Simulate(now);
        for (PlayerId i=1; i<kMaxPlayers; ++i) {
            if (!guests[i].generation) continue;
            if (guests[i].respawnAt && now >= guests[i].respawnAt && rules.SetHealth(i, 100, now)) {
                Update(i);
                rules.TakeCorrection(i);
                const uint8_t respawn[] = {3};
                session.SendTo(i, 0x0108, respawn, Reliability::Reliable);
            }
            int left=rules.Ammo(i);
            auto& guest=guests[i];
            if (guest.ready && left>=0 && left!=guest.notifiedRounds && guest.health &&
                (guest.notifiedRounds<0 || !left || (left<=5 && guest.notifiedRounds>5))) {
                ByteWriter notice;
                notice.U8(1);
                notice.Str("PvP rounds left this life: "+std::to_string(left));
                if (session.SendTo(i,0x0108,notice.Span(),Reliability::Reliable)) guest.notifiedRounds=left;
            }
            const auto weapon = rules.TakeWeaponCorrection(i);
            if (!weapon.empty()) {
                ByteWriter w;
                w.U8(5);
                w.Str(weapon);
                session.SendTo(i, 0x0108, w.Span(), Reliability::Reliable);
            }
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

std::atomic<bool> stopRequested{false};
BOOL WINAPI Shutdown(DWORD event) {
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) return FALSE;
    stopRequested = true;
    return TRUE;
}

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
    if (!room.LoadAmmo()) {
        std::cerr << "Invalid JUSTADDMP_AMMO (0 to 10000)\n";
        return 2;
    }
    if (!room.LoadRoutes()) {
        std::cerr << "Invalid JUSTADDMP_ROUTES file\n";
        return 1;
    }
    if (!room.LoadClock()) {
        std::cerr << "Invalid JUSTADDMP_WORLD configuration" << std::endl;
        return 2;
    }
    if (!room.LoadAccounts()) {
        std::cerr << "Invalid or unreadable account registry" << std::endl;
        return 2;
    }
    if (!room.store.Load(room.clock,room.simulation)) {
        std::cerr << "Cannot open or validate JUSTADDMP_STATE\n";
        return 2;
    }
    room.clockAt = room.lastStep = Now();
    room.nextSave = room.clockAt;
    if (!room.host.Start(static_cast<uint16_t>(port), 0)) {
        std::cerr << "Cannot start UDP host: " << room.session.LastError() << std::endl;
        return 1;
    }
    std::cout << R"({"v":1,"game":"mafia-de","port":)" << room.host.Port() << "}" << std::endl;
    Discovery discovery;
    if (!discovery.Open(lan, room.host.Port(), "mafia-de", "JustAddMP Free Ride",
                        mc::GetGameInfo().modVersion, kMaxPlayers-1, "Free Ride"))
        std::cerr << "Discovery unavailable. Use direct UDP join." << std::endl;
    // Avoid the default Windows sleep quantum on idle polls without changing
    // timer resolution for other applications on this machine.
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                          TIMER_MODIFY_STATE | SYNCHRONIZE);
    LARGE_INTEGER due{};
    due.QuadPart = -10000;  // relative millisecond
    SetConsoleCtrlHandler(Shutdown, TRUE);
    while (!stopRequested && Commands(room)) {
        room.host.Poll();
        room.Flush();
        discovery.Poll(static_cast<int>(room.session.Players().size()) - 1);
        if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
            WaitForSingleObject(timer, 20);
        else
            Sleep(1);
    }
    if (timer) CloseHandle(timer);
    room.host.Stop();
    if (!room.store.Join()) std::cerr << "Previous checkpoint failed, retrying on shutdown\n";
    if (!room.store.Save(room.Current(Now()),room.simulation)) {
        std::cerr << "Cannot checkpoint JUSTADDMP_STATE\n";
        return 1;
    }
}
