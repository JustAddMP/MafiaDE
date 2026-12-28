#pragma once
#include "game/door_model.h"
#include "game/explosion_model.h"
#include "game/parked_cars.h"
#include "game/car_damage.h"
#include "game/player_state.h"
#include <algorithm>
#include <map>
#include <set>
#include <sstream>

namespace ambient {
using namespace mc::game;

// State owned by a Free Ride room. Keys identify cars, never account rights.
struct WorldState {
    static constexpr size_t maxCars = 96;
    std::map<parked::Key,parked::Car> cars;
    std::vector<doors::SnapEntry> changes;
    std::set<uint16_t> removed;
    std::set<std::string> destroyed;
    std::map<uint16_t,car_damage::Update> damage;

    static bool ValidCar(const parked::Car& c) {
        float norm=0;
        for (int i=3;i<7;++i) norm+=c.t[i]*c.t[i];
        return c.owner<mc::net::kMaxPlayers && c.guid && parked::Valid(c) &&
            player_wire::Token(c.model) && norm>.5f && norm<1.5f && !(c.flags & ~parked::kWrecked);
    }
    void Park(const parked::Car& c) {
        if (!ValidCar(c)) return;
        cars[{c.owner,c.guid}]=c;
        if (cars.size()>maxCars) cars.erase(cars.begin());
    }
    std::vector<parked::Car> Parked() const {
        std::vector<parked::Car> result;
        for (auto& [key,c] : cars) if (!(c.flags&parked::kWrecked)) result.push_back(c);
        return result;
    }

    // Guest reports describe an interaction, not a replacement door table.
    // Correct a conflicting local animation with a world-originated Set.
    bool Apply(doors::Event& e) {
        using namespace doors;
        auto found=std::find_if(changes.begin(),changes.end(),[&](auto& v){return Same(v.door,e.door);});
        uint8_t before=found==changes.end()?0:found->state;
        if (found!=changes.end()) e.door=found->door;
        if (e.act==Act::Set || e.act==Act::None || (e.act==Act::Open && (before&kLocked))) {
            e.by=kWorld;
            e.state=before;
            e.act=Act::Set;
            return false;
        }
        auto after=StateAfter(e.act,before,e.state);
        if (e.act==Act::Lockpick && (e.state&kOpen)) after=kOpen;
        if (after!=e.state) e.by=kWorld;
        e.state=after;
        if (found!=changes.end()) changes.erase(found);
        if (changes.size()>=kMaxSnapshot) changes.erase(changes.begin());
        changes.push_back({e.door,after});
        return true;
    }

    // Merge partial damage monotonically. A witness cannot repair a car,
    // change its layout or replace an earlier report with a clean snapshot.
    bool Damage(const car_damage::Update& update) {
        using namespace car_damage;
        const auto id=static_cast<uint16_t>(update.ref.id);
        if (update.ref.kind!=CarRef::kTraffic || update.ref.id!=id || !id || update.repaired ||
            removed.contains(id) || (!update.partCount && update.wheels.empty() && !update.flags)) return false;
        auto old=damage.find(id);
        auto next=update;
        if (old!=damage.end()) {
            auto& prev=old->second;
            if (prev.layout!=update.layout || prev.epoch!=update.epoch ||
                prev.partCount!=update.partCount ||
                (!prev.wheels.empty() && !update.wheels.empty() && prev.wheels.size()!=update.wheels.size())) return false;
            next=prev;
        }
        std::map<uint8_t,uint8_t> parts;
        for (auto [i,d] : next.parts) parts[i]=std::max(parts[i],d);
        for (auto [i,d] : update.parts) parts[i]=std::max(parts[i],d);
        next.parts.assign(parts.begin(),parts.end());
        if (next.wheels.empty()) next.wheels=update.wheels;
        for (size_t i=0;i<update.wheels.size();++i) next.wheels[i]=std::max(next.wheels[i],update.wheels[i]);
        if ((update.flags&kBurning) && !(next.flags&kBurning)) next.burnLeft=update.burnLeft;
        next.flags |= update.flags;
        if (next.flags&kExploded) { next.flags=kExploded; next.burnLeft=0; }
        else if (next.flags&kBurning) next.burnLeft=std::clamp(next.burnLeft,.01f,60.f);
        next.full=true;
        if (old!=damage.end() && Write(old->second)==Write(next)) return false;
        damage[id]=std::move(next);
        return true;
    }

    // Reuse the bounded network codecs inside a printable checkpoint section.
    void Save(std::ostream& out) const {
        mc::net::ByteWriter w;
        doors::WriteSnapshot(w,changes);
        w.U8(static_cast<uint8_t>(cars.size()));
        for (auto& [key,c] : cars) parked::Write(w,{c});
        w.U8(static_cast<uint8_t>(removed.size()));
        for (auto id : removed) w.U16(id);
        w.U8(static_cast<uint8_t>(damage.size()));
        for (auto& [id,d] : damage) {
            auto body=car_damage::Write(d);
            w.U16(static_cast<uint16_t>(body.size()));
            w.Bytes(body);
        }
        w.U8(static_cast<uint8_t>(destroyed.size()));
        for (auto& name:destroyed) w.Str(name);
        out << "WORLD2 ";
        constexpr char hex[]="0123456789abcdef";
        for (auto v : w.Span()) out << hex[v>>4] << hex[v&15];
        out << '\n';
    }
    bool Read(std::istream& in, size_t count) {
        in>>std::ws;
        if (in.eof()) return true; // initial route-only checkpoints
        std::string tag,text;
        if (!(in>>tag>>text) || tag!="WORLD2" || text.size()%2 || text.size()>60000) return false;
        std::vector<uint8_t> bytes;
        constexpr std::string_view hex="0123456789abcdef";
        for (size_t i=0;i<text.size();i+=2) {
            auto a=hex.find(text[i]), b=hex.find(text[i+1]);
            if (a>=16 || b>=16) return false;
            bytes.push_back(static_cast<uint8_t>(16*a+b));
        }
        mc::net::ByteReader r(bytes);
        if (!doors::ReadSnapshot(r,changes)) return false;
        auto n=r.U8();
        if (n>maxCars) return false;
        for (int i=0;i<n;++i) {
            std::vector<parked::Car> batch;
            if (!parked::Read(r,batch) || batch.size()!=1 || !ValidCar(batch.front())) return false;
            Park(batch.front());
        }
        if (cars.size()!=n) return false;
        n=r.U8();
        for (int i=0;i<n;++i) {
            auto id=r.U16();
            if (!id || id>count || !removed.insert(id).second) return false;
        }
        n=r.U8();
        for (int i=0;i<n;++i) {
            auto len=r.U16();
            if (len>600 || len>r.Remaining()) return false;
            std::vector<uint8_t> data(len);
            car_damage::Update d;
            if (!r.Bytes(data.data(),len) || !car_damage::Read(data.data(),len,d) ||
                d.ref.id>count || !Damage(d)) return false;
        }
        if (!r.Ok() || damage.size()!=n) return false;
        if (r.AtEnd()) return true;
        n=r.U8();
        if (n>64) return false;
        for (int i=0;i<n;++i) {
            auto name=r.Str(64);
            if (!boom::SafeName(name,64) || !destroyed.insert(name).second) return false;
        }
        return r.Ok() && r.AtEnd();
    }
};
}
