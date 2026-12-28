// Offline native client pair, run by verify.mjs.
#include "net/dedicated.h"
#include "game/player_state.h"
#include "game/world_env.h"
#include "game/server_rules.h"
#include "game/world_provider.h"
#include "game/traffic_model.h"
#include "game/ped_model.h"
#include "game/police_model.h"
#include "game/car_damage.h"
#include "game/explosion_model.h"
#include "game/door_model.h"
#include "game/parked_cars.h"
#include <chrono>
#include <thread>
#include <cstdio>
using namespace mc::net;
using namespace mc::game;

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "failed at line %d: %s\n", __LINE__, #c); return 1; } } while (0)

// Exercise server decisions exclusively over the same UDP messages a game receives.
int Junction(const std::string& address) {
    UdpTransport transport;
    Session driver(transport,NativeConfig("Intersection"));
    Lobby lobby;
    lobby.Attach(driver);
    bool siren=false, stopped=false, escaped=false, passed=false, overlap=false, resumed=false;
    bool assigned=false, held=false, released=false;
    driver.On(police::kMsgChase,[&](PlayerId from,ByteReader& r) {
        police::Chase c;
        if (!from && police::ReadChase(r,c)) {
            assigned |= c.active && c.cops==2 && c.level==2;
            released |= assigned && !c.active;
        }
    });
    float nearest=1000;
    unsigned nearby=0, distant=0;
    driver.On(traffic::kMsgStates,[&](PlayerId from, ByteReader& r) {
        std::vector<traffic::CarState> v;
        uint32_t t;
        if (from || !traffic::ReadStates(r,t,v) || v.size()!=4) return;
        held |= (v[3].flags&traffic::kHandbrake) && std::abs(v[3].pos.x-34)<.6f;
        auto& patrol=v[0];
        siren |= (patrol.flags & traffic::kSiren)!=0;
        if (patrol.pos.y<0 && std::abs(patrol.pos.x-8)<.1f) {
            if (!stopped) nearest=std::min(nearest,patrol.pos.y+10);
            stopped |= patrol.pos.y < -4 && std::abs(patrol.vel.y)<.1f;
            resumed |= stopped && patrol.pos.y < -10;
        }
        float d=std::hypot(v[1].pos.x-v[2].pos.x,v[1].pos.y-v[2].pos.y);
        overlap |= d<4.32f;
        passed |= v[1].pos.x>3 && v[2].pos.y>53;
    });
    driver.On(ped::kMsgStates,[&](PlayerId from, ByteReader& r) {
        std::vector<ped::PedState> v;
        uint32_t t;
        if (from || !ped::ReadStates(r,t,v)) return;
        for (auto& p : v) {
            if (p.net==2) {
                ++nearby;
                escaped |= p.pos.y < -18 && (p.flags & ped::kPanic);
            } else if (p.net==5) ++distant;
        }
    });
    CHECK(driver.Join(address));
    using Clock=std::chrono::steady_clock;
    auto start=Clock::now(), next=start;
    uint16_t seq=0;
    while (Clock::now()-start<std::chrono::seconds(13) && !(passed && escaped && resumed && released)) {
        driver.Poll();
        if (lobby.InGame() && Clock::now()>=next) {
            next=Clock::now()+std::chrono::milliseconds(50);
            if (seq%20==0) {
                const uint8_t ready[]={1};
                CHECK(driver.SendToHost(world_sync::kPresence,ready,Reliability::Reliable));
            }
            player_wire::PlayerState p;
            p.health=100;
            p.flags=player_wire::kInVehicle;
            p.model="taxi";
            p.vehId=44;
            p.pos[0]=p.cpos[0]=stopped?16.f:8.f;
            p.pos[1]=p.cpos[1]=-10;
            ByteWriter w;
            player_wire::Write(w,p,++seq*50);
            CHECK(driver.Broadcast(0x0100,w.Span(),Reliability::Unreliable));
            police::WantedState wanted;
            wanted.flags=police::kInWorld | police::kWanted | police::kHunt;
            wanted.level=2;
            if (held && resumed) wanted.flags=police::kInWorld;
            ByteWriter report;
            police::WriteState(report,wanted,seq);
            CHECK(driver.Broadcast(police::kMsgState,report.Span(),Reliability::Unreliable));
            driver.Flush();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    driver.Leave();
    std::printf("Junction: siren %d, stopped %d, gap %.2f, resumed %d, fled %d, passed %d, overlap %d\n",
                siren,stopped,nearest,resumed,escaped,passed,overlap);
    std::printf("Pedestrian updates: %u nearby, %u distant\n",nearby,distant);
    CHECK(distant>0 && nearby>2*distant && nearby<6*distant);
    CHECK(assigned && held && released);
    CHECK(siren && stopped && nearest>=4.32f && resumed && escaped && passed && !overlap);
    return 0;
}

int Changes(const std::string& address, bool restore) {
    UdpTransport socket;
    auto config=NativeConfig("Driver");
    config.password=std::string(64,'a');
    Session user(socket,config);
    Lobby lobby;
    lobby.Attach(user);
    bool hidden=false, empty=false, pristine=false, burning=false, exploded=false;
    int blasts=0;
    user.On(boom::kMsgDestroyed,[&](PlayerId from,ByteReader& r) {
        hidden=!from && r.Str(64)=="barrel_1" && r.F32()==6 && r.F32()==4 && r.F32()==0 && r.AtEnd();
    });
    user.On(0x0108,[&](PlayerId from,ByteReader& r) {
        if (!from && r.U8()==1 && r.Str(256)=="PvP rounds left this life: 0") empty=true;
    });
    bool parkedCar=false, removed=false, dead=false, damaged=false, locked=false, corrected=false;
    bool survivor=false, duplicate=false, seenWalker=false;
    user.On(traffic::kMsgSpawn,[&](PlayerId from,ByteReader& r) {
        std::vector<traffic::SpawnInfo> list;
        if (from || !traffic::ReadSpawns(r,list)) return;
        for (auto& c:list) {
            survivor |= c.net==3;
            duplicate |= c.net==1;
        }
    });
    user.On(ped::kMsgSpawn,[&](PlayerId from,ByteReader& r) {
        std::vector<ped::PedSpawnInfo> list;
        if (from || !ped::ReadSpawns(r,list)) return;
        for (auto& p:list) seenWalker |= p.net==2;
    });
    user.On(traffic::kMsgDespawn,[&](PlayerId from,ByteReader& r) {
        std::vector<uint16_t> list;
        removed = !from && traffic::ReadDespawns(r,list) && list==std::vector<uint16_t>{1};
    });
    user.On(ped::kMsgDeath,[&](PlayerId from,ByteReader& r) {
        uint16_t id;
        ped::Vec3 pos;
        dead=!from && ped::ReadDeath(r,id,pos) && id==2;
    });
    user.On(doors::kMsgApply,[&](PlayerId from,ByteReader& r) {
        doors::Event e;
        if (from || !doors::ReadEvent(r,e) || e.door.name!=777 || e.state!=doors::kLocked) return;
        locked |= e.act==doors::Act::Lock && e.by==user.LocalId();
        corrected |= e.act==doors::Act::Set && e.by==doors::kWorld;
    });
    user.On(doors::kMsgSnapshot,[&](PlayerId from,ByteReader& r) {
        std::vector<doors::SnapEntry> list;
        locked=!from && doors::ReadSnapshot(r,list) && list.size()==1 &&
            list[0].door.name==777 && list[0].state==doors::kLocked;
    });
    user.On(parked::kMsgParkedCars,[&](PlayerId from,ByteReader& r) {
        std::vector<parked::Car> list;
        parkedCar=!from && parked::Read(r,list) && list.size()==1 &&
            list.front().guid==730 && list.front().model=="taxi" && list.front().t[0]==4;
    });
    user.On(boom::kMsgCarExploded,[&](PlayerId from,ByteReader& r) {
        boom::CarBlast blast;
        if (!from && boom::ReadCarBlast(r,blast) && blast.key=="3") ++blasts;
    });
    user.On(car_damage::kMsgDamage,[&](PlayerId from,ByteReader& r) {
        car_damage::Update d;
        std::vector<uint8_t> data(r.Remaining());
        if (from || !r.Bytes(data.data(),data.size()) || !car_damage::Read(data.data(),data.size(),d) ||
            !d.full || d.ref.id!=3 || d.layout!=17 || d.partCount!=4) return;
        pristine |= d.parts.empty() && d.wheels.size()==4;
        damaged |= d.parts.size()==1 && d.parts[0].second==90;
        burning |= (d.flags&car_damage::kBurning)!=0;
        exploded |= (d.flags&car_damage::kExploded) && d.wheels.size()==4 && d.wheels[0]==car_damage::kWheelBurst;
    });
    auto wait=[&](auto ok) {
        auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(4);
        while (!ok() && std::chrono::steady_clock::now()<deadline) {
            user.Poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return ok();
    };
    CHECK(user.Join(address));
    CHECK(wait([&]{return lobby.InGame();}));
    const uint8_t ready[]={1};
    CHECK(user.SendToHost(world_sync::kPresence,ready,Reliability::Reliable));
    CHECK(wait([&]{return survivor;}));
    car_damage::CarRef ref{car_damage::CarRef::kTraffic,0,3};
    if (restore) {
        CHECK(user.SendToHost(car_damage::kMsgRequest,car_damage::WriteRequest(ref),Reliability::Reliable));
        CHECK(wait([&]{return locked && damaged && parkedCar && hidden;}));
        CHECK(!duplicate && !seenWalker && exploded && !blasts);
        std::puts("PASS resumed lock, parked car, part damage, retired traffic and pedestrian");
    } else {
        CHECK(wait([&]{return duplicate && seenWalker;}));
        ByteWriter inspect;
        inspect.Bytes(car_damage::WriteRequest(ref));
        inspect.U32(17); inspect.U8(4); inspect.U8(4);
        CHECK(user.SendToHost(car_damage::kMsgRequest,inspect.Span(),Reliability::Reliable));
        CHECK(wait([&]{return pristine;}));
        player_wire::PlayerState p;
        p.pos[0]=p.cpos[0]=4;
        p.health=100;
        p.flags=player_wire::kInVehicle;
        p.vehId=730;
        p.keyOwner=user.LocalId();
        p.model="taxi";
        auto sample=[&](unsigned stamp) {
            ByteWriter w;
            player_wire::Write(w,p,stamp);
            return user.Broadcast(0x0100,w.Span(),Reliability::Unreliable);
        };
        ByteWriter take;
        take.U16(1); take.U8(p.keyOwner); take.U32(p.vehId);
        CHECK(user.SendToHost(traffic::kMsgTaken,take.Span(),Reliability::Reliable));
        CHECK(sample(1));
        CHECK(wait([&]{return removed;}));
        doors::Event door{1,7,doors::Act::Lock,doors::kLocked,{777,{5,0,0}},{}};
        ByteWriter w;
        doors::WriteEvent(w,door);
        CHECK(user.SendToHost(doors::kMsgEvent,w.Span(),Reliability::Reliable));
        CHECK(user.SendToHost(ped::kMsgKill,ped::PackKill(2),Reliability::Reliable));
        car_damage::Update update;
        update.ref=ref;
        update.layout=17;
        update.partCount=4;
        update.parts={{uint8_t{2},uint8_t{90}}};
        CHECK(user.SendToHost(car_damage::kMsgReport,car_damage::Write(update),Reliability::Reliable));
        boom::Explosion blast;
        blast.kind=boom::Kind::Object;
        blast.seq=1;
        blast.object="barrel_1";
        blast.pos={6,4,0};
        CHECK(user.Broadcast(boom::kMsgExplosion,boom::PackExplosion(blast),Reliability::Reliable));
        CHECK(wait([&]{return locked && dead && damaged && hidden;}));
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        update.parts.clear();
        update.wheels={1,0,0,0};
        update.flags=car_damage::kBurning;
        update.burnLeft=.3f;
        CHECK(user.SendToHost(car_damage::kMsgReport,car_damage::Write(update),Reliability::Reliable));
        door.seq++;
        door.act=doors::Act::Open;
        door.state=doors::kOpen;
        ByteWriter denied;
        doors::WriteEvent(denied,door);
        CHECK(user.SendToHost(doors::kMsgEvent,denied.Span(),Reliability::Reliable));
        CHECK(wait([&]{return corrected;}));
        p.flags=0;
        p.health=81;
        p.shots=2;
        CHECK(sample(101));
        ByteWriter req;
        doors::WriteRequest(req,{{4,0,0},doors::Reason::Join});
        locked=false;
        CHECK(user.SendToHost(doors::kMsgSnapRequest,req.Span(),Reliability::Reliable));
        CHECK(wait([&]{return locked && empty && burning && exploded && blasts==1;}));
        std::puts("PASS handover before driver sample, death, lock correction, damage, scenery and ammo");
    }
    user.Leave();
    if (!restore) {
        auto reconnect=[&](const std::string& name,char credential,int ammo,int hp) {
            auto cfg=NativeConfig(name);
            cfg.password=std::string(64,credential);
            UdpTransport next;
            Session client(next,cfg);
            bool sent=false, received=false, health=!hp;
            client.On(0x0109,[&](PlayerId from,ByteReader&) {
                if (!from) sent=client.SendToHost(world_sync::kPresence,ready,Reliability::Reliable);
            });
            client.On(0x0108,[&](PlayerId from,ByteReader& r) {
                if (from) return;
                auto op=r.U8();
                if (op==2) health=hp && r.U8()==hp;
                if (op==1) received=r.Str(256)=="PvP rounds left this life: "+std::to_string(ammo);
            });
            std::this_thread::sleep_for(std::chrono::milliseconds(80));
            if (!client.Join(address)) return false;
            bool ok=wait([&]{client.Poll(); return sent && received && health;});
            client.Leave();
            return ok;
        };
        CHECK(reconnect("Driver",'a',0,81));
        CHECK(reconnect("Rival",'b',2,0));
        std::puts("PASS authenticated rejoin retains HP and ammunition, slot replacement starts fresh");
    }
    return 0;
}

int main(int argc, char** argv) {
    CHECK(argc == 3 || argc == 4);
    if (std::string_view(argv[2])=="edit" || std::string_view(argv[2])=="restore")
        return Changes(std::string("127.0.0.1:")+argv[1],std::string_view(argv[2])=="restore");
    if (std::string_view(argv[2])=="junction") return Junction(std::string("127.0.0.1:")+argv[1]);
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
