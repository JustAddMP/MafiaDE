#pragma once
#include "game/traffic_model.h"
#include "game/ped_model.h"
#include <algorithm>
#include <cmath>
#include <istream>
#include <iomanip>
#include "routes.h"
#include "world_state.h"
#include "game/police_model.h"
#include <sstream>

namespace ambient {
using namespace mc::game;
struct Body {
    Point pos;
    float radius;
    bool wanted = false;
    Point velocity{};
    uint8_t id=0;
};

// Motion follows surveyed roads. Agents decide from the same pre-step
// snapshot, then commit moves in stable actor order to resolve ties.
class Simulation {
    struct Actor {
        std::string model;
        float cruise = 0, speed = 0, distance = 0;
        size_t edge = 0;
        bool police = false, retired = false, disabled = false;
        uint8_t gait = 0, suspect = 0;
        bool backup=false, blocking=false;
        Point pos{}, dir{}, target{};
        float memory = 0, stopped = 0, yaw = 0;
        float power = 0, brake = 0;
        bool Walker() const { return model == "-"; }
        float Radius() const { return Walker() ? .35f : 2.2f; }
        Point Velocity() const { return Along({},dir,speed); }
        void Place(const Routes& routes) {
            pos = routes.At(edge,distance);
            dir = routes.edges[edge].dir;
        }
    };
    Routes routes;
    std::vector<Actor> actors;
    double pending = 0;
    static constexpr double step = 1.0/60;

    // Give each suspect one available pursuit unit before assigning backup.
    // Backup patrols use designated road vertices, never teleport or create
    // obstacles in the game. Keep the target only while reports are fresh.
    void Dispatch(const std::vector<Body>& players) {
        std::array<bool,mc::net::kMaxPlayers> covered{};
        for (auto& a:actors) a.suspect=0;
        for (int pass=0;pass<2;++pass) {
            for (auto& p:players) {
                if (!p.id || p.id>=covered.size() || !p.wanted || (pass && !covered[p.id])) continue;
                Point objective=Along(p.pos,p.velocity,.65f);
                if (pass) {
                    float closest=55.f;
                    bool found=false;
                    for (auto& point:blocks) {
                        float d=Distance(point,Along(p.pos,p.velocity,2.f));
                        if (d>=closest || Distance(point,p.pos)<6) continue;
                        closest=d;
                        objective=point;
                        found=true;
                    }
                    if (!found) continue;
                }
                float best=90;
                Actor* unit=nullptr;
                for (auto& a:actors) {
                    if (!a.police || a.retired || a.disabled || a.suspect || a.backup!=bool(pass)) continue;
                    float distance=Distance(p.pos,a.pos);
                    if (distance<best) { best=distance; unit=&a; }
                }
                if (!unit) continue;
                covered[p.id]=true;
                unit->suspect=p.id;
                unit->memory=6;
                unit->target=objective;
            }
        }
    }

    float Plan(Actor& a, const std::vector<Body>& players) {
        float gap = 100, nearest = a.police ? 90.f : 15.f;
        a.memory = std::max(0.f,a.memory-1.f/60);
        a.stopped = std::max(0.f,a.stopped-1.f/60);
        auto react = [&](Point p, Point v) {
            float d = Distance(a.pos,p);
            if (d>=nearest) return;
            nearest = d;
            a.target = Along(p,v,a.police ? .65f : 0);
            a.memory = a.police ? 6.f : 3.f;
        };
        auto sense = [&](Point pos, float radius, Point vel, bool yield) {
            Point delta = Offset(pos,a.pos);
            float along = Dot(delta,a.dir);
            float clearance = radius+a.Radius();
            if (along>0 && Distance(Along(a.pos,a.dir,along),pos)<clearance)
                gap = std::min(gap,along-clearance);
            // Closest approach within the next braking horizon. Cross traffic
            // yields to pedestrians, sirens, then the lower stable actor id.
            if (!yield || along<=0) return;
            Point relative = Offset(vel,Along({},a.dir,std::max(a.speed,1.f)));
            float t = -Dot(delta,relative)/std::max(.01f,Dot(relative,relative));
            if (t>0 && t<2.5f && Distance({},Along(delta,relative,t))<clearance+.3f)
                gap = std::min(gap,along-clearance);
        };
        for (auto& b : players) {
            sense(b.pos,b.radius,b.velocity,true);
            if (a.Walker() && b.wanted) react(b.pos,b.velocity);
            if (a.Walker() && b.radius>1 && Dot(b.velocity,b.velocity)>36 && Distance(a.pos,b.pos)<8)
                react(b.pos,b.velocity);
        }
        auto priority = [](const Actor& b) { return b.Walker()?2:(b.police?1:0); };
        for (auto& b : actors) if (!b.retired && &a!=&b) {
            bool yield = priority(a)<priority(b) || (priority(a)==priority(b) && &a>&b);
            sense(b.pos,b.Radius(),b.Velocity(),yield);
            if (a.Walker() && !b.Walker() && b.speed>6 && Distance(a.pos,b.pos)<8)
                react(b.pos,b.Velocity());
        }
        if (a.backup && !a.suspect) a.memory=0;
        a.blocking=false;
        if (a.backup && a.suspect) {
            auto delta=Offset(a.target,a.pos);
            float along=Dot(delta,a.dir);
            if (Distance(a.target,a.pos)<.5f) {
                gap=0;
                a.blocking=true;
            } else if (along>0 && along<=routes.edges[a.edge].length-a.distance+.01f &&
                       Distance(a.target,Along(a.pos,a.dir,along))<.1f) {
                gap=std::min(gap,along);
            }
        }
        float target = a.cruise;
        if (a.memory>0) target = std::min(a.Walker()?6.f:30.f,target*1.8f);
        float brake = a.Walker()?5.f:9.f;
        if (!a.Walker()) {
            auto& road = routes.edges[a.edge];
            float turn = std::clamp(Dot(a.dir,routes.edges[road.next].dir),-1.f,1.f);
            float corner = 3.f+27.f*std::pow(std::max(0.f,turn),4.f);
            target = std::min(target,std::sqrt(corner*corner+2*brake*(road.length-a.distance)));
        }
        target = std::min(target,std::sqrt(2*brake*std::max(0.f,gap-.25f)));
        float accel = a.Walker()?3.f:4.f;
        float speed = std::min(std::max(0.f,gap)*60,a.speed+std::clamp(target-a.speed,-brake/60,accel/60));
        if (a.stopped>0) speed = 0;
        a.power = std::clamp((speed-a.speed)*60/accel,0.f,1.f);
        a.brake = std::clamp((a.speed-speed)*60/brake,0.f,1.f);
        return speed;
    }
    void Tick(const std::vector<Body>& players) {
        Dispatch(players);
        std::array<float,traffic::kMaxSpawnsPerMessage> speeds{};
        for (size_t i=0;i<actors.size();++i) if (!actors[i].retired && !actors[i].disabled) speeds[i]=Plan(actors[i],players);
        for (size_t i=0;i<actors.size();++i) {
            auto& a = actors[i];
            if (a.retired || a.disabled) continue;
            auto edge = a.edge;
            float distance = a.distance+speeds[i]/60;
            if (distance>=routes.edges[edge].length) {
                distance -= routes.edges[edge].length;
                edge = routes.Choose(edge,a.target,a.memory>0);
            }
            auto next = routes.At(edge,distance);
            auto blocked = [&](Point pos, float radius) {
                float d = Distance(next,pos);
                return d<a.Radius()+radius && d<Distance(a.pos,pos);
            };
            bool contact = false;
            for (auto& b : players) contact |= blocked(b.pos,b.radius);
            for (auto& b : actors) if (!b.retired && &a!=&b) contact |= blocked(b.pos,b.Radius());
            if (contact) {
                a.stopped = .4f;
                a.speed = a.power = 0;
                a.brake = 1;
            } else {
                a.speed = speeds[i];
                a.edge = edge;
                a.distance = distance;
                a.Place(routes);
            }
            float turn = std::remainder(std::atan2(-a.dir.x,a.dir.y)-a.yaw,6.2831853f);
            float maxTurn = a.Walker()?.2f:.055f;
            a.yaw = std::remainder(a.yaw+std::clamp(turn,-maxTurn,maxTurn),6.2831853f);
            if (a.Walker()) a.gait = ped::GaitOf(a.speed,a.gait);
        }
    }
public:
    WorldState world;
    std::vector<Point> blocks;
    police::Chase Chase(uint8_t id,Point pos) const {
        police::Chase c;
        for (auto& a:actors) if (a.suspect==id && !a.retired && !a.disabled) {
            float d=Distance(a.pos,pos);
            if (!c.cops || d<c.nearest) c.nearest=d;
            ++c.cops;
        }
        c.active=c.cops>0;
        return c;
    }
    std::map<std::string,Point> objects;
    bool Traffic(uint16_t id) const {
        return id && id<=actors.size() && !actors[id-1].retired && !actors[id-1].Walker();
    }
    bool Nearby(uint16_t id, Point pos, float range, bool walker=false) const {
        if (!id || id>actors.size()) return false;
        auto& a=actors[id-1];
        return !a.retired && a.Walker()==walker && Distance(a.pos,pos)<=range;
    }
    Point Position(uint16_t id) const { return actors.at(id-1).pos; }
    bool Take(uint16_t id, const std::string& model) {
        if (!id || id>actors.size()) return false;
        auto& a=actors[id-1];
        if (a.retired || a.disabled || a.model!=model) return false;
        a.retired=true;
        world.damage.erase(id);
        world.removed.insert(id);
        return true;
    }
    void Disable(uint16_t id) {
        auto& a=actors.at(id-1);
        a.disabled=true;
        a.speed=a.memory=a.power=0;
        a.brake=1;
    }
    bool Load(std::istream& file) {
        Routes graph;
        std::map<std::string,Point> props;
        std::vector<Point> sites;
        std::vector<Actor> parsed;
        std::string line;
        while (std::getline(file,line)) {
            if (line.size()>8192) return false;
            std::istringstream in(line.substr(0,line.find('#')));
            std::string kind;
            if (!(in>>kind)) continue;
            if (kind=="roadblock") {
                Point pos;
                std::string extra;
                if (sites.size()>=32 || !(in>>pos.x>>pos.y>>pos.z) || in>>extra || !(Distance({},pos)<50000)) return false;
                sites.push_back(pos);
                continue;
            }
            if (kind=="object") {
                Point pos;
                std::string name,extra;
                if (props.size()>=64 || !(in>>name>>pos.x>>pos.y>>pos.z) || in>>extra ||
                    !boom::SafeName(name,64) || name=="-" || !(Distance({},pos)<50000) ||
                    !props.emplace(name,pos).second) return false;
                continue;
            }
            Actor a;
            bool lane = kind=="road" || kind=="walk";
            if (lane) {
                a.model = kind=="walk"?"-":"road";
                a.cruise = 1;
            } else if (parsed.size()>=traffic::kMaxSpawnsPerMessage || !(in>>a.cruise>>a.model)) return false;
            std::vector<Point> path;
            a.backup = kind=="backup";
            a.police = kind=="police" || a.backup;
            if (!lane && !a.police && kind!="car" && kind!="ped") return false;
            if (a.Walker()!=(kind=="ped" || kind=="walk") || a.model.size()>32 ||
                a.model.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")!=std::string::npos ||
                !(a.cruise>=.1f && a.cruise<=(a.Walker()?6.f:30.f))) return false;
            while (in>>std::ws && !in.eof()) {
                Point v;
                if (!(in>>v.x>>v.y>>v.z) || !(Distance({},v)<50000) || path.size()>=128) return false;
                path.push_back(v);
            }
            if (path.size()<3) return false;
            Point prev = path.back();
            for (auto v : path) {
                if (!(std::hypot(v.x-prev.x,v.y-prev.y)>=1)) return false;
                prev = v;
            }
            if (graph.edges.size()+path.size()>2048) return false;
            a.edge = graph.Add(path,a.Walker());
            if (lane) continue;
            a.Place(graph);
            a.yaw = std::atan2(-a.dir.x,a.dir.y);
            for (auto& b : parsed) if (Distance(a.pos,b.pos)<a.Radius()+b.Radius()) return false;
            parsed.push_back(std::move(a));
        }
        if (parsed.empty() || !file.eof() || file.bad()) return false;
        world = {};
        for (auto& site:sites) {
            bool found=false;
            for (size_t i=0;i<graph.edges.size();++i)
                if (!graph.edges[i].walker && Distance(site,graph.At(i,0))<.01f) found=true;
            if (!found) return false;
        }
        blocks=std::move(sites);
        objects=std::move(props);
        routes = std::move(graph);
        actors = std::move(parsed);
        pending = 0;
        return true;
    }
    // Persist lane progress, not world coordinates or a departing player's identity.
    void Save(std::ostream& out) const {
        out << actors.size() << ' ' << pending << '\n';
        for (auto& a : actors)
            out << a.edge << ' ' << a.distance << ' ' << a.speed << ' ' << a.yaw << ' ' << a.stopped << '\n';
        world.Save(out);
    }
    bool Restore(std::istream& in) {
        size_t count;
        double remainder;
        if (!(in>>count>>remainder) || count!=actors.size() || !(remainder>=0 && remainder<step)) return false;
        auto restored = actors;
        for (auto& a : restored) {
            if (!(in>>a.edge>>a.distance>>a.speed>>a.yaw>>a.stopped) || a.edge>=routes.edges.size()) return false;
            auto& road = routes.edges[a.edge];
            if (road.walker!=a.Walker() || !(a.distance>=0 && a.distance<road.length) ||
                !(a.speed>=0 && a.speed<=(a.Walker()?6.f:30.f)) ||
                !(std::abs(a.yaw)<=3.142f) || !(a.stopped>=0 && a.stopped<=.4f)) return false;
            a.Place(routes);
            a.memory = 0;
            a.target = {};
            a.gait = a.Walker()?ped::GaitOf(a.speed,0):0;
        }
        WorldState changes;
        if (!changes.Read(in,restored.size())) return false;
        for (auto& name:changes.destroyed) if (!objects.contains(name)) return false;
        for (auto id : changes.removed) restored[id-1].retired=true;
        for (auto& [id,d] : changes.damage) {
            auto& a=restored[id-1];
            if (a.Walker() || a.retired) return false;
            if (d.flags & car_damage::kExploded) {
                a.disabled=true;
                a.speed=0;
                a.brake=1;
            }
        }
        for (auto& a : restored) if (!a.retired) {
            for (auto& b : restored) {
                if (&a==&b) break;
                if (!b.retired && Distance(a.pos,b.pos)<a.Radius()+b.Radius()) return false;
            }
        }
        world=std::move(changes);
        actors = std::move(restored);
        pending = remainder;
        return true;
    }
    void Advance(double elapsed, const std::vector<Body>& players) {
        pending += std::clamp(elapsed,0.,.25);
        while (pending>=step) {
            Tick(players);
            pending -= step;
        }
    }
    void Snapshot(std::vector<traffic::SpawnInfo>& cars, std::vector<ped::PedSpawnInfo>& people) const {
        cars.clear();
        people.clear();
        uint16_t id = 0;
        for (auto& a : actors) {
            ++id;
            if (a.retired) continue;
            Point vel{a.dir.x*a.speed,a.dir.y*a.speed,a.dir.z*a.speed};
            float yaw = a.yaw;
            if (a.Walker()) {
                auto& p = people.emplace_back();
                p.net = p.st.net = id;
                p.st.pos = a.pos;
                p.st.vel = vel;
                p.st.heading[0] = -std::sin(yaw);
                p.st.heading[1] = std::cos(yaw);
                p.st.gait = a.gait;
                if (a.memory>0) p.st.flags |= ped::kPanic;
                if (a.gait>=2) p.st.flags |= ped::kRunning;
            } else {
                auto& c = cars.emplace_back();
                c.net = c.st.net = id;
                c.model = a.model;
                c.kind = a.police ? traffic::kPolice : traffic::kTraffic;
                c.st.pos = a.pos;
                c.st.vel = vel;
                c.st.rot[2] = -std::sin(yaw/2);
                c.st.rot[3] = std::cos(yaw/2);
                c.st.flags = traffic::kControls;
                if (a.blocking) c.st.flags |= traffic::kHandbrake;
                if (a.disabled) c.st.flags |= traffic::kNoDriver;
                c.st.power = a.power;
                c.st.brake = a.brake;
                if (a.memory>0 && a.police) c.st.flags |= traffic::kSiren;
            }
        }
    }
};
}
