#pragma once
#include "game/traffic_model.h"
#include "game/ped_model.h"
#include <algorithm>
#include <cmath>
#include <istream>
#include <sstream>

namespace ambient {
using namespace mc::game;
using Point = traffic::Vec3;
struct Body {
    Point pos;
    float radius;
    bool wanted = false;
};

inline float Distance(Point a, Point b) {
    return std::hypot(a.x-b.x, a.y-b.y, a.z-b.z);
}

// Motion is constrained to surveyed loops. No road or height queries into a retail process.
class Simulation {
    struct Actor {
        std::vector<Point> path;
        std::string model;
        float cruise = 0, speed = 0;
        size_t segment = 0;
        bool police = false, alert = false;
        uint8_t gait = 0;
        Point pos, dir;
        bool Walker() const { return model == "-"; }
        float Radius() const { return Walker() ? .35f : 2.2f; }
        Point Next() const { return path[(segment+1)%path.size()]; }
        void Face() {
            auto a = path[segment], b = Next();
            float d = Distance(a,b);
            dir = {(b.x-a.x)/d,(b.y-a.y)/d,(b.z-a.z)/d};
        }
        Point Ahead(float d) const { return {pos.x+d*dir.x,pos.y+d*dir.y,pos.z+d*dir.z}; }
        void Move(float d) {
            float left = Distance(pos, Next());
            if (d >= left) {
                pos = Next();
                segment = (segment+1)%path.size();
                Face();
                d -= left;
            }
            pos = Ahead(d);
        }
    };
    std::vector<Actor> actors;
    double pending = 0;
    static constexpr double step = 1.0/60;

    void Tick(const std::vector<Body>& players) {
        for (auto& a : actors) {
            a.alert = false;
            float gap = 100;
            auto sense = [&](Point pos, float radius) {
                float along = (pos.x-a.pos.x)*a.dir.x+(pos.y-a.pos.y)*a.dir.y+(pos.z-a.pos.z)*a.dir.z;
                float r = radius+a.Radius();
                if (along > 0 && Distance(a.Ahead(along),pos) < r)
                    gap = std::min(gap,along-r);
            };
            for (auto& b : players) {
                sense(b.pos,b.radius);
                if (b.wanted && Distance(a.pos,b.pos) < (a.police ? 90 : 15)) a.alert = true;
            }
            for (auto& b : actors) if (&a != &b) {
                sense(b.pos,b.Radius());
                if (a.Walker() && !b.Walker() && b.speed > 6 && Distance(a.pos,b.pos)<8) a.alert = true;
            }
            float accel = a.Walker() ? 3.f : 4.f, brake = a.Walker() ? 5.f : 9.f;
            float target = a.cruise;
            if (a.alert && (a.police || a.Walker())) target = std::min(a.Walker()?6.f:30.f,target*1.8f);
            target = std::min(target,std::sqrt(2*brake*std::max(0.f,gap-.25f)));
            a.speed += std::clamp(target-a.speed,-brake/60,accel/60);
            float travel = std::min(a.speed/60,std::max(0.f,gap));
            // Reject a step into another footprint, including just beyond a bend.
            auto old = a.pos;
            auto segment = a.segment;
            a.Move(travel);
            auto blocked = [&](Point pos, float radius) {
                float d = Distance(a.pos,pos);
                return d < a.Radius()+radius && d < Distance(old,pos);
            };
            bool contact = false;
            for (auto& b : players) contact |= blocked(b.pos,b.radius);
            for (auto& b : actors) if (&a != &b) contact |= blocked(b.pos,b.Radius());
            if (contact) {
                a.pos = old;
                a.segment = segment;
                a.Face();
                a.speed = 0;
            }
            if (a.Walker()) a.gait = ped::GaitOf(a.speed,a.gait);
        }
    }
public:
    bool Load(std::istream& file) {
        std::vector<Actor> parsed;
        std::string line;
        while (std::getline(file,line)) {
            if (line.size()>8192) return false;
            std::istringstream in(line.substr(0,line.find('#')));
            std::string kind;
            if (!(in>>kind)) continue;
            Actor a;
            if (parsed.size()>=traffic::kMaxSpawnsPerMessage || !(in>>a.cruise>>a.model)) return false;
            a.police = kind=="police";
            if (!a.police && kind!="car" && kind!="ped") return false;
            if (a.Walker()!=(kind=="ped") || a.model.size()>32 ||
                a.model.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")!=std::string::npos ||
                !(a.cruise>=.1f && a.cruise<=(a.Walker()?6.f:30.f))) return false;
            while (in>>std::ws && !in.eof()) {
                Point v;
                if (!(in>>v.x>>v.y>>v.z) || !(Distance({},v)<50000) || a.path.size()>=128) return false;
                a.path.push_back(v);
            }
            if (a.path.size()<3) return false;
            Point prev = a.path.back();
            for (auto v : a.path) {
                if (!(std::hypot(v.x-prev.x,v.y-prev.y)>=1)) return false;
                prev = v;
            }
            a.pos = a.path.front();
            for (auto& b : parsed) if (Distance(a.pos,b.pos)<a.Radius()+b.Radius()) return false;
            a.Face();
            parsed.push_back(std::move(a));
        }
        if (parsed.empty() || !file.eof() || file.bad()) return false;
        actors = std::move(parsed);
        pending = 0;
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
            Point vel{a.dir.x*a.speed,a.dir.y*a.speed,a.dir.z*a.speed};
            float yaw = std::atan2(-a.dir.x,a.dir.y);
            if (a.Walker()) {
                auto& p = people.emplace_back();
                p.net = p.st.net = id;
                p.st.pos = a.pos;
                p.st.vel = vel;
                p.st.heading[0] = -std::sin(yaw);
                p.st.heading[1] = std::cos(yaw);
                p.st.gait = a.gait;
                if (a.alert) p.st.flags |= ped::kPanic;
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
                if (a.alert && a.police) c.st.flags |= traffic::kSiren;
            }
        }
    }
};
}
