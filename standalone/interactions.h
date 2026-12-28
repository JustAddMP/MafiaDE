#pragma once
#include <chrono>
#include "simulation.h"
#include "game/server_rules.h"
#include "game/world_provider.h"

namespace ambient {
using namespace mc::net;
using namespace mc::game;

// Only accepted player samples establish proximity and driving rights.
class Interactions {
    struct Peer {
        bool ready=false, haveSeq=false;
        uint16_t doorSeq=0, copy=0;
        double sampled=-1e9, nextDoor=0, nextSnapshot=0, nextDamage=0, nextDeath=0;
        double until=0, left=-1e9;
        Point pos{};
        parked::Car car{}, previous{};
        parked::Key claim{};
    };
    Peer peers[kMaxPlayers];
    Simulation& sim;
    Session& session;

    static parked::Key Key(const parked::Car& c) { return {c.owner,c.guid}; }
    static Point At(const parked::Car& c) { return {c.t[0],c.t[1],c.t[2]}; }
    void Cars(PlayerId to, const std::vector<parked::Car>& cars) {
        for (auto& list : parked::Split(cars)) {
            ByteWriter w;
            parked::Write(w,list);
            session.SendTo(to,parked::kMsgParkedCars,w.Span(),Reliability::Reliable);
        }
    }
    void Hide(PlayerId to, const std::string& name) {
        const auto& pos=sim.objects.at(name);
        ByteWriter w;
        w.Str(name);
        w.F32(pos.x); w.F32(pos.y); w.F32(pos.z);
        session.SendTo(to,boom::kMsgDestroyed,w.Span(),Reliability::Reliable);
    }
    void Doors(PlayerId to) {
        if (sim.world.changes.empty()) return;
        ByteWriter w;
        doors::WriteSnapshot(w,sim.world.changes);
        session.SendTo(to,doors::kMsgSnapshot,w.Span(),Reliability::Reliable);
    }
    void Release(Peer& g, double now) {
        if (!g.car.guid) return;
        g.previous=g.car;
        g.left=now;
        g.car={};
        if (sim.world.cars.contains(Key(g.previous))) return;
        sim.world.Park(g.previous);
        for (PlayerId i=1;i<kMaxPlayers;++i)
            if (peers[i].ready && &peers[i]!=&g) Cars(i,{g.previous});
    }
    void Handover(Peer& g, double now) {
        if (!g.copy || !g.ready || now>g.until || g.claim!=Key(g.car) || now-g.sampled>.75) return;
        if (!sim.Nearby(g.copy,g.pos,10) || !sim.Nearby(g.copy,At(g.car),10)) return;
        if (sim.Take(g.copy,g.car.model)) {
            auto gone=traffic::PackDespawns({g.copy});
            session.Broadcast(traffic::kMsgDespawn,gone,Reliability::Reliable);
        }
        g.copy=0;
    }
public:
    Interactions(Simulation& simulation, Session& s) : sim(simulation), session(s) {}
    void Ready(PlayerId id, bool ready, bool routes) {
        auto& g=peers[id];
        if (ready && !g.ready) {
            Cars(id,sim.world.Parked());
            if (routes) {
                Doors(id);
                for (auto& name:sim.world.destroyed) Hide(id,name);
            }
        }
        g.ready=ready;
    }
    void Drop(PlayerId id, double now) {
        Release(peers[id],now);
        peers[id]={};
    }
    void Sample(PlayerId id, std::span<const uint8_t> data, double now) {
        auto& g=peers[id];
        ByteReader r(data);
        player_wire::PlayerState s;
        uint32_t stamp;
        if (!player_wire::Read(r,s,stamp)) return;
        g.pos={s.pos[0],s.pos[1],s.pos[2]};
        g.sampled=s.health?now:-1e9;
        parked::Car c;
        if (s.health && (s.flags&player_wire::kInVehicle) && !s.seat) {
            c.owner=s.keyOwner;
            c.guid=s.vehId;
            c.model=s.model;
            std::copy_n(s.cpos,3,c.t);
            std::copy_n(s.quat,4,c.t+3);
            if (!WorldState::ValidCar(c) || Distance(g.pos,At(c))>10) return;
        }
        if (Key(g.car)!=Key(c)) Release(g,now);
        if (c.guid) {
            sim.world.cars.erase(Key(c));
            g.car=std::move(c);
            Handover(g,now);
        }
    }
    bool Park(PlayerId id, std::span<const uint8_t> data, double now) {
        auto& g=peers[id];
        ByteReader r(data);
        parked::Car c;
        c.owner=r.U8();
        c.guid=r.U32();
        c.model=r.Str(48);
        for (float& v:c.t) v=r.F32();
        c.flags=r.U8();
        if (!r.Ok() || !r.AtEnd() || !WorldState::ValidCar(c)) return false;
        bool current=Key(c)==Key(g.car);
        if (!current && (now-g.left>3 || Key(c)!=Key(g.previous))) return false;
        auto& accepted=current?g.car:g.previous;
        if (c.model!=accepted.model || Distance(At(c),At(accepted))>20) return false;
        sim.world.Park(c);
        return true;
    }
    void Fires(double elapsed) {
        for (auto& [id,u]:sim.world.damage) {
            if (!(u.flags&car_damage::kBurning)) continue;
            u.burnLeft-=static_cast<float>(elapsed);
            if (u.burnLeft>0) continue;
            u.flags=car_damage::kExploded;
            u.burnLeft=0;
            sim.Disable(id);
            auto pos=sim.Position(id);
            boom::CarBlast event{boom::CarWhat::Traffic,std::to_string(id),{pos.x,pos.y,pos.z}};
            session.Broadcast(boom::kMsgCarExploded,boom::PackCarBlast(event),Reliability::Reliable);
            session.Broadcast(car_damage::kMsgDamage,car_damage::Write(u),Reliability::Reliable);
        }
    }
    void Attach() {
        session.On(boom::kMsgExplosion,[this](PlayerId id,ByteReader& r) {
            auto& g=peers[id];
            boom::Explosion e;
            if (!g.ready || Now()-g.sampled>.75 || !boom::ReadExplosion(r,e) || !r.AtEnd() ||
                e.kind!=boom::Kind::Object) return;
            auto found=sim.objects.find(e.object);
            if (found==sim.objects.end() || Distance(found->second,g.pos)>120 ||
                Distance(found->second,{e.pos.x,e.pos.y,e.pos.z})>4) return;
            if (sim.world.destroyed.insert(e.object).second)
                for (PlayerId i=1;i<kMaxPlayers;++i) if (peers[i].ready) Hide(i,e.object);
        });
        session.On(doors::kMsgSnapRequest,[this](PlayerId id,ByteReader& r) {
            doors::SnapRequest q;
            auto& g=peers[id];
            if (!g.ready || g.nextSnapshot>Now() || !doors::ReadRequest(r,q) || !r.AtEnd()) return;
            g.nextSnapshot=Now()+1;
            Doors(id);
        });
        session.On(doors::kMsgEvent,[this](PlayerId id,ByteReader& r) {
            doors::Event e;
            auto& g=peers[id];
            double now=Now();
            if (!g.ready || now-g.sampled>.75 || now<g.nextDoor || !doors::ReadEvent(r,e) || !r.AtEnd()) return;
            if (g.haveSeq && static_cast<int16_t>(e.seq-g.doorSeq)<=0) return;
            auto pos=e.door.pos;
            if (Distance({pos.x,pos.y,pos.z},g.pos)>8) return;
            e.from={g.pos.x,g.pos.y,g.pos.z};
            e.by=id;
            g.doorSeq=e.seq;
            g.haveSeq=true;
            g.nextDoor=now+.04;
            bool accepted=sim.world.Apply(e);
            ByteWriter w;
            doors::WriteEvent(w,e);
            if (accepted) session.Broadcast(doors::kMsgApply,w.Span(),Reliability::Reliable);
            else session.SendTo(id,doors::kMsgApply,w.Span(),Reliability::Reliable);
        });
        session.On(ped::kMsgKill,[this](PlayerId id,ByteReader& r) {
            uint16_t net;
            auto& g=peers[id];
            double now=Now();
            if (!g.ready || now-g.sampled>.75 || now<g.nextDeath || !ped::ReadKill(r,net) || !r.AtEnd() ||
                !sim.Nearby(net,g.pos,80,true)) return;
            auto pos=sim.Position(net);
            if (!sim.Take(net,"-")) return;
            g.nextDeath=now+.1;
            session.Broadcast(ped::kMsgDeath,ped::PackDeath(net,pos),Reliability::Reliable);
        });
        session.On(traffic::kMsgTaken,[this](PlayerId id,ByteReader& r) {
            auto copy=r.U16();
            auto owner=r.U8();
            auto guid=r.U32();
            auto& g=peers[id];
            if (!g.ready || !r.Ok() || !r.AtEnd() || !copy || owner>=kMaxPlayers || !guid) return;
            g.copy=copy;
            g.claim={owner,guid};
            g.until=Now()+1;
            Handover(g,Now());
        });
        session.On(car_damage::kMsgReport,[this](PlayerId id,ByteReader& r) {
            auto& g=peers[id];
            auto now=Now();
            if (!g.ready || now-g.sampled>.75 || now<g.nextDamage || r.Remaining()>600) return;
            std::vector<uint8_t> buf(r.Remaining());
            car_damage::Update u;
            if (!r.Bytes(buf.data(),buf.size()) || !car_damage::Read(buf.data(),buf.size(),u)) return;
            auto net=static_cast<uint16_t>(u.ref.id);
            // A witness can report a fire but only the authority can finish it.
            if (u.flags & car_damage::kExploded) return;
            if (!sim.Nearby(net,g.pos,85) || !sim.world.Damage(u)) return;
            g.nextDamage=now+.04;
            auto& merged=sim.world.damage.at(net);
            if (merged.flags & car_damage::kExploded) sim.Disable(net);
            session.Broadcast(car_damage::kMsgDamage,car_damage::Write(merged),Reliability::Reliable);
        });
        session.On(car_damage::kMsgRequest,[this](PlayerId id,ByteReader& r) {
            if (!peers[id].ready || r.U8()!=car_damage::CarRef::kTraffic) return;
            auto net=r.U16();
            if (!r.Ok() || !sim.Traffic(net)) return;
            car_damage::Update clean;
            clean.ref={car_damage::CarRef::kTraffic,0,net};
            clean.full=true;
            if (!r.AtEnd()) {
                clean.layout=r.U32();
                clean.partCount=r.U8();
                auto wheels=r.U8();
                if (!r.Ok() || !r.AtEnd() || clean.partCount>car_damage::kMaxParts ||
                    wheels>car_damage::kMaxWheels) return;
                clean.wheels.resize(wheels);
            }
            auto found=sim.world.damage.find(net);
            auto& result=found==sim.world.damage.end()?clean:found->second;
            session.SendTo(id,car_damage::kMsgDamage,car_damage::Write(result),Reliability::Reliable);
        });
    }
private:
    static double Now() {
        using namespace std::chrono;
        return duration<double>(steady_clock::now().time_since_epoch()).count();
    }
};
}
