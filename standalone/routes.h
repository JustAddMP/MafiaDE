#pragma once
#include "game/traffic_model.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <queue>

namespace ambient {
using Point = mc::game::traffic::Vec3;
inline float Distance(Point a, Point b) {
    return std::hypot(a.x-b.x, a.y-b.y, a.z-b.z);
}
inline Point Offset(Point a, Point b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
inline float Dot(Point a, Point b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
inline Point Along(Point a, Point dir, float d) {
    return {a.x+d*dir.x,a.y+d*dir.y,a.z+d*dir.z};
}

// Roads and footpaths form separate directed graphs. Only explicit shared
// vertices create junctions. Two lines crossing on a map need not connect.
class Routes {
    struct Node {
        Point pos;
        std::vector<size_t> exits;
    };
    std::map<std::array<float,4>,size_t> ids;
    std::vector<Node> nodes;
    size_t Vertex(Point p, bool walker) {
        auto [it,created] = ids.emplace(std::array<float,4>{p.x,p.y,p.z,walker?1.f:0.f},nodes.size());
        if (created) nodes.push_back({p,{}});
        return it->second;
    }
public:
    struct Edge {
        size_t start, end, next;
        Point dir;
        float length;
        bool walker;
    };
    std::vector<Edge> edges;
    size_t Add(const std::vector<Point>& path, bool walker) {
        size_t first = edges.size();
        for (size_t i=0; i<path.size(); ++i) {
            size_t next = (i+1)%path.size();
            auto a = path[i], b = path[next];
            auto start = Vertex(a,walker), end = Vertex(b,walker);
            float length = Distance(a,b);
            nodes[start].exits.push_back(edges.size());
            edges.push_back({start,end,first+next,Along({},Offset(b,a),1/length),length,walker});
        }
        return first;
    }
    Point At(size_t id, float d) const {
        auto& e = edges[id];
        return Along(nodes[e.start].pos,e.dir,d);
    }

    // Patrol cars take the shortest route to the closest reachable point
    // on the road network. Walkers pick the exit leading away from danger.
    size_t Choose(size_t edge, Point target, bool alert) const {
        auto& e = edges[edge];
        auto& exits = nodes[e.end].exits;
        if (!alert || exits.size()==1) return e.next;
        size_t choice = e.next;
        if (e.walker) {
            float best = -1;
            for (auto id : exits) {
                float d = Distance(At(id,std::min(8.f,edges[id].length)),target);
                if (d>best) { choice=id; best=d; }
            }
            return choice;
        }
        using Step = std::pair<float,size_t>;
        std::priority_queue<Step,std::vector<Step>,std::greater<Step>> todo;
        std::vector<float> cost(nodes.size(),std::numeric_limits<float>::infinity());
        std::vector<size_t> first(nodes.size());
        cost[e.end] = 0;
        todo.emplace(0.f,e.end);
        float nearest = Distance(nodes[e.end].pos,target), travel = 0;
        while (!todo.empty()) {
            auto [at,n] = todo.top();
            todo.pop();
            if (at>cost[n]) continue;
            for (auto id : nodes[n].exits) {
                auto& road = edges[id];
                size_t turn = n==e.end ? id : first[n];
                float along = std::clamp(Dot(Offset(target,nodes[n].pos),road.dir),0.f,road.length);
                float miss = Distance(At(id,along),target);
                if (miss<nearest || (miss==nearest && at+along<travel)) {
                    nearest=miss; travel=at+along; choice=turn;
                }
                float next = at+road.length;
                if (next>=cost[road.end]) continue;
                cost[road.end]=next;
                first[road.end]=turn;
                todo.emplace(next,road.end);
            }
        }
        return choice;
    }
};
}
