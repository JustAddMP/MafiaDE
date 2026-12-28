#include "game/dedicated_client.h"

#include "dedicated_client_lua.h"
#include "game/characters.h"
#include "game/lua.h"
#include "game/player_sync.h"
#include "game/world_provider.h"
#include "render/overlay.h"
#include "dll/coop_ui.h"
#include "dll/ui_input.h"
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <deque>
#include <mutex>

namespace mc::game::DedicatedClient {
namespace {

// Render thread. Core attaches the module before Session::Host/Join, so
// check the current role at delivery, including after reconnects.
std::deque<std::string> _messages;
using Clock = std::chrono::steady_clock;
Clock::time_point _until;
std::string _notice;

// The game thread samples these after PlayerSync. A newer health assignment
// supersedes one waiting for the world to load. Never hold this lock across
// a Lua call or a call back into PlayerSync (which itself reads Model()).
std::mutex _mu;
bool _dedicated = false;
world_sync::Election _election;
float _presenceIn = 0;
bool _inWorld = false;
std::string _model, _weapon, _command;
bool _typing = false, _keyDown = false;

void CommandInput(net::Session& session) {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    const bool focused = pid == GetCurrentProcessId() && !CoopUi::PanelOpen();
    const bool down = focused && (GetAsyncKeyState(VK_F6) & 0x8000);
    if (down && !_keyDown && !_typing && !ui_input::Blocking()) {
        _typing = true;
        _command = "/";
        ui_input::SetCapture(true);
    }
    _keyDown = down;
    if (!_typing) return;
    bool close = !focused;
    ui_input::Event e;
    while (!close && ui_input::PopEvent(&e)) {
        if (e.type == ui_input::Event::Key) {
            if (e.code == VK_ESCAPE) close = true;
            if (e.code == VK_BACK && _command.size() > 1) _command.pop_back();
            if (e.code == VK_RETURN) {
                net::ByteWriter w;
                w.Str(_command);
                if (_command.size() > 1) session.SendToHost(0x010C, w.Span(), net::Reliability::Reliable);
                close = true;
            }
        } else if (e.type == ui_input::Event::Char && e.code >= 32 && e.code < 127 && _command.size() < 128) {
            _command.push_back(static_cast<char>(e.code));
        }
    }
    if (close) {
        _typing = false;
        if (!CoopUi::PanelOpen()) ui_input::SetCapture(false);
    }
}
int _health = -1;
uint64_t _revision = 0;

bool OnHello(net::PlayerId from, net::ByteReader& r) {
    if (from != net::kHostPlayer || r.U8() != 1 || !r.Ok() || !r.AtEnd() || !_election.Announce()) return false;
    std::lock_guard lock(_mu);
    _dedicated = true;
    return true;
}

void OnCommand(net::PlayerId from, net::ByteReader& r) {
    if (from != net::kHostPlayer) return;
    std::unique_lock lock(_mu);
    if (!_dedicated) return;
    const auto op = r.U8();
    switch (op) {
    case 1: {
        auto text = r.Str(256);
        if (!r.Ok() || !r.AtEnd() || text.empty() || _messages.size() >= 16) return;
        if (std::any_of(text.begin(), text.end(), [](unsigned char c) { return c < 32 || c == 127; })) return;
        _messages.push_back(std::move(text));
        break;
    }
    case 2:
    case 3: {
        const int hp = op == 3 ? 100 : r.U8();
        if (!r.Ok() || !r.AtEnd() || hp > 100) return;
        _health = hp;
        ++_revision;
        break;
    }
    case 5: {
        auto weapon = r.Str(32);
        if (!r.Ok() || !r.AtEnd() || (weapon != "p_mast_a_v1" && weapon != "rev_alf_a_v1" &&
            weapon != "smg_trench_a_v1" && weapon != "sg_barker_a_v1")) return;
        _weapon = weapon;
        break;
    }
    case 4: {
        auto model = r.Str(96);
        if (!r.Ok() || !r.AtEnd() || !characters::Find(model, nullptr, nullptr) || model == _model) return;
        _model = std::move(model);
        lock.unlock();
        PlayerSync::ModelChanged();
        break;
    }
    }
}

void GameTick(lua_State* L, float) {
    int health;
    std::string weapon;
    uint64_t revision;
    {
        std::lock_guard lock(_mu);
        if (!_dedicated) return;
        health = _health;
        weapon = _weapon;
        revision = _revision;
    }
    const int top = lua::GetTop(L);
    lua::GetGlobal(L, "MafiaCoop");
    if (lua::TypeOf(L, -1) == lua::TTable) {
        lua::GetField(L, -1, "DedicatedTick");
        std::string err;
        if (lua::TypeOf(L, -1) == lua::TNil) {
            lua::Pop(L, 1);
            if (!lua::DoString(L, kDedicatedClientLua, sizeof kDedicatedClientLua - 1, "dedicated_client", 0, &err)) {
                lua::ReportError("dedicated", "load", err);
                lua::SetTop(L, top);
                return;
            }
            lua::GetField(L, -1, "DedicatedTick");
        }
        if (lua::PushNumber(L, static_cast<float>(health))) {
            lua::PushString(L, weapon);
            if (!lua::PCall(L, 2, 1, &err)) {
                lua::ReportError("dedicated", "tick", err);
            } else if (lua::ToNumber(L, -1) == 1) {
                std::lock_guard lock(_mu);
                if (_weapon == weapon) _weapon.clear();
                if (revision == _revision) _health = -1;
            }
        }
    }
    lua::SetTop(L, top);
}

}  // namespace

void Install() { lua::AddTickCallback(&GameTick); }

void Attach(net::Session& session, Refresh refresh) {
    Reset();
    const auto apply = [&session, refresh] {
        world_sync::source = _election.id;
        ++world_sync::revision;
        refresh(session);
    };
    session.On(0x0109, [&session, apply](net::PlayerId from, net::ByteReader& r) {
        if (session.IsActive() && !session.IsHost() && OnHello(from, r)) apply();
    });
    session.On(world_sync::kProvider, [&session, apply](net::PlayerId from, net::ByteReader& r) {
        if (session.IsActive() && !session.IsHost() && _election.Read(from, r)) apply();
    });
    session.On(0x0108, [&session](net::PlayerId from, net::ByteReader& r) {
        if (session.IsActive() && !session.IsHost()) OnCommand(from, r);
    });
}

void Tick(net::Session& session, float dt) {
    if (!_election.Dedicated() || !session.IsActive()) return;
    CommandInput(session);
    const bool inWorld = PlayerSync::InWorld() && PlayerSync::SaveId().starts_with("freeroam");
    _presenceIn -= dt;
    if (_presenceIn > 0 && inWorld == _inWorld) return;
    const uint8_t ready[] = {static_cast<uint8_t>(inWorld)};
    if (session.SendToHost(world_sync::kPresence, ready, net::Reliability::Reliable)) {
        _presenceIn = 2;
        _inWorld = inWorld;
    }
}

void Reset() {
    _election = {};
    _presenceIn = 0;
    _inWorld = false;
    world_sync::source = net::kHostPlayer;
    ++world_sync::revision;
    _messages.clear();
    _notice.clear();
    _until = {};
    std::lock_guard lock(_mu);
    _dedicated = false;
    _model.clear();
    _weapon.clear();
    if (_typing && !CoopUi::PanelOpen()) ui_input::SetCapture(false);
    _typing = false;
    _health = -1;
    ++_revision;
}

std::string Model() {
    std::lock_guard lock(_mu);
    return _model;
}

std::string Notice(float width, float px) {
    if (_typing) return _command + "_";
    const auto now = Clock::now();
    if (now >= _until) {
        if (_messages.empty() || !PlayerSync::InWorld()) return {};
        auto& text = _messages.front();
        size_t end = text.size();
        while (end > 1 && render::DrawList::TextWidth(text.substr(0, end), px) > width) {
            --end;
            while (end && (text[end] & 0xc0) == 0x80) --end;
        }
        _notice = text.substr(0, end);
        text.erase(0, end);
        if (text.empty() || !end) _messages.pop_front();
        _until = now + std::chrono::seconds(4);
    }
    return _notice;
}

}  // namespace mc::game::DedicatedClient
