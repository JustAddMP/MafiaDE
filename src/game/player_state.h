#pragma once
// Shared by the authority and player presenter. Keep validation identical on both paths.
#include "game/car_signals.h"
#include "game/player_actions.h"
#include "game/snapshot_codec.h"
#include "net/remote_motion.h"

#include <cmath>
#include <cstdint>
#include <string>

namespace mc::game::player_wire {
namespace motion = net::motion;

// 4 (0.13.0): flags bit5 in the air, bit6 in cover; the driver's controls in the vehicle block. Two parts came
// later without a version change: the car signals byte at the end of the vehicle block (lights, indicators, horn,
// siren, beacon; game/car_signals.h) and the action block (u8 seq, u8 kind: player_actions.h) that ends every state.
// A state without both reads as "unknown" signals and "no action"; a state with only one of them (a build that had
// one feature but not the other) is misread in a car, which the modVersion handshake rules out. Older readers stop
// before them. The pose block (u8 bits [, u32 body]: player_actions.h, traversal) follows the action block, also
// optional: a state without it reads as "no pose", older readers stop before it.
// v5 quantises vectors independently in every packet. No baseline is needed after loss.
constexpr uint8_t kStateVersion = 5;
enum Flags : uint8_t { kInVehicle = 1, kCrouch = 2, kSprint = 4, kAim = 8, kReload = 16, kInAir = 32, kCover = 64 };

struct PlayerState {
    float pos[3] = {};
    float head[2] = {0, 1};
    float vel[3] = {};
    uint8_t mode = 0;  // 0 idle, 1 walk, 2 run, 3 sprint
    uint8_t flags = 0;
    uint8_t health = 0;
    std::string weapon;  // "" = none
    uint8_t shots = 0;         // shots fired so far (wraps at 256); a change = new shots
    float aim[3] = {0, 1, 0};  // aim direction (camera), unit vector
    // vehicle (flags & kInVehicle)
    std::string model;
    uint8_t seat = 0;
    uint8_t keyOwner = 0;  // car key = (keyOwner, vehId): the first driver's id and the car's GUID on his game
    uint32_t vehId = 0;
    float cpos[3] = {};
    float quat[4] = {0, 0, 0, 1};
    float cvel[3] = {};
    // the driver's controls (seat 0; ctlValid false when his game could not read them)
    bool ctlValid = false;
    float steer = 0;      // steering wish -1..1 (right positive as the game stores it)
    float power = 0;      // throttle 0..1
    float brake = 0;      // 0..1
    float handbrake = 0;  // 0..1
    int8_t gear = 0;      // GetGear(): < 0 reverse (as far as known)
    // visible one-shot actions (punches, throws ...): counter + latest kind, after everything else (player_actions.h)
    actions::State act;
    actions::Pose pose;   // what he keeps doing: sneaking, carrying a body, on a ladder (after the action block)
    uint8_t signals = 0;  // car_signals bits (kValid unset = his game could not read them; then the copy is left alone)
};

inline void Write(net::ByteWriter& w, const PlayerState& s, uint32_t timeMs) {
    w.U8(kStateVersion);
    w.U32(timeMs);
    for (float v : s.pos) snapshot::Scalar(w, v, 256, 1e6f);
    snapshot::Direction(w, s.head[0]);
    snapshot::Direction(w, s.head[1]);
    for (float v : s.vel) snapshot::Scalar(w, v, 128, 1e3f);
    w.U8(s.mode);
    w.U8(s.flags);
    w.U8(s.health);
    w.Str(s.weapon);
    w.U8(s.shots);
    for (float v : s.aim) snapshot::Direction(w, v);
    if (s.flags & kInVehicle) {
        w.Str(s.model);
        w.U8(s.seat);
        w.U8(s.keyOwner);
        w.U32(s.vehId);
        for (float v : s.cpos) snapshot::Scalar(w, v, 256, 1e6f);
        for (float v : s.quat) snapshot::Direction(w, v);
        for (float v : s.cvel) snapshot::Scalar(w, v, 128, 1e3f);
        w.U8(s.ctlValid ? 1 : 0);
        w.U8(static_cast<uint8_t>(motion::PackSnorm8(s.steer)));
        w.U8(motion::PackUnorm8(s.power));
        w.U8(motion::PackUnorm8(s.brake));
        w.U8(motion::PackUnorm8(s.handbrake));
        w.U8(static_cast<uint8_t>(s.gear));
        car_signals::Write(w, s.signals);  // last: see kStateVersion
    }
    actions::Write(w, s.act);
    actions::WritePose(w, s.pose);
}

// A remote string that becomes one whitespace-separated field of a Lua command line: printable ASCII, no spaces.
// Anything else could split the field or start a new command line (a weapon "x\nH ..." would forge a hit).
inline bool Token(const std::string& s) {
    for (unsigned char c : s)
        if (c <= 0x20 || c >= 0x7F) return false;
    return true;
}

constexpr float kMaxCoord = 1e6f;  // metres; the map is a few km across
constexpr float kMaxSpeed = 1e3f;  // m/s

inline bool InRange(const float* v, int n, float lim) {
    for (int i = 0; i < n; ++i)
        if (!(std::fabs(v[i]) <= lim)) return false;
    return true;
}

inline bool Read(net::ByteReader& r, PlayerState& s, uint32_t& timeMs) {
    if (r.U8() != kStateVersion) return false;
    timeMs = r.U32();
    for (float& v : s.pos) v = r.VarI32() / 256.0f;
    s.head[0] = snapshot::Direction(r);
    s.head[1] = snapshot::Direction(r);
    for (float& v : s.vel) v = r.VarI32() / 128.0f;
    s.mode = r.U8();
    s.flags = r.U8();
    s.health = r.U8();
    s.weapon = r.Str(32);
    s.shots = r.U8();
    for (float& v : s.aim) v = snapshot::Direction(r);
    if (s.flags & kInVehicle) {
        s.model = r.Str(48);
        s.seat = r.U8();
        s.keyOwner = r.U8();
        s.vehId = r.U32();
        for (float& v : s.cpos) v = r.VarI32() / 256.0f;
        for (float& v : s.quat) v = snapshot::Direction(r);
        for (float& v : s.cvel) v = r.VarI32() / 128.0f;
        s.ctlValid = (r.U8() & 1) != 0;
        s.steer = motion::UnpackSnorm8(static_cast<int8_t>(r.U8()));
        s.power = motion::UnpackUnorm8(r.U8());
        s.brake = motion::UnpackUnorm8(r.U8());
        s.handbrake = motion::UnpackUnorm8(r.U8());
        s.gear = static_cast<int8_t>(r.U8());
        s.signals = car_signals::Read(r);
    }
    actions::Read(r, s.act);  // optional: a state from a build without the action block has none
    actions::ReadPose(r, s.pose);  // optional too (traversal)
    if (!r.Ok()) return false;
    // Everything below ends up in a Lua command line ("T ..."): one %S+ field per string, and numbers small enough
    // that the line fits its buffer. NaN fails every !(|v| <= lim) check.
    if (!Token(s.weapon) || !InRange(s.pos, 3, kMaxCoord) || !InRange(s.head, 2, 2) || !InRange(s.vel, 3, kMaxSpeed) ||
        !InRange(s.aim, 3, 1.5f))
        return false;
    if ((s.flags & kInVehicle) && (!Token(s.model) || !InRange(s.cpos, 3, kMaxCoord) || !InRange(s.quat, 4, 2) ||
                                   !InRange(s.cvel, 3, kMaxSpeed)))
        return false;
    return true;
}

}  // namespace mc::game::player_wire
