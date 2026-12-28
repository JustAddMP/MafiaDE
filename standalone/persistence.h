#pragma once

#include <windows.h>
#include "game/world_env.h"
#include "simulation.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <string_view>

namespace persistence {

// A checkpoint is local state for one server. Only the routes and clock
// configuration determine its identity. Nothing here is a network credential.
class Store {
    using Env = mc::game::worldenv::Env;
    using Path = std::filesystem::path;
    static constexpr size_t maxBytes = 64 * 1024;
    Path path;
    HANDLE lock = INVALID_HANDLE_VALUE;
    std::string prefix;
    std::future<bool> writing;

    // FNV-1a detects accidental changes. It is not an authentication mechanism.
    static uint64_t Hash(std::string_view bytes, uint64_t h = 14695981039346656037ull) {
        for (unsigned char c : bytes) h = (h ^ c) * 1099511628211ull;
        return h;
    }
    static bool Identify(const wchar_t* key, std::string& id) {
        const auto file = _wgetenv(key);
        if (!file) {
            id += "- ";
            return true;
        }
        std::ifstream in(Path(file), std::ios::binary);
        if (!in) return false;
        char block[8192];
        auto h = Hash({});
        while (in) {
            in.read(block, sizeof block);
            h = Hash({block, static_cast<size_t>(in.gcount())}, h);
        }
        if (!in.eof() || in.bad()) return false;
        id += std::to_string(h) + " ";
        return true;
    }
    bool Restore(const std::string& data, Env& clock, ambient::Simulation& sim) const {
        const auto split = data.find('\n');
        if (split == std::string::npos) return false;
        const auto body = data.substr(split + 1);
        if (data.substr(0, split) != prefix + std::to_string(Hash(body))) return false;
        std::istringstream in(body);
        in.imbue(std::locale::classic());
        float hour;
        auto next = sim;
        if (!(in >> hour) || !(hour >= 0 && hour < 24) || !next.Restore(in) || in.fail()) return false;
        in >> std::ws;
        if (!in.eof() || in.bad()) return false;
        // Commit both parts only after validating the entire payload.
        sim = std::move(next);
        clock.t = hour;
        return true;
    }
    bool Replace(const std::string& data) const {
        if (data.size() > maxBytes) return false;
        // Never truncate the current checkpoint or an unrelated temporary file.
        auto temp = path.native() + L".tmp." + std::to_wstring(GetCurrentProcessId()) +
                    L"." + std::to_wstring(GetTickCount64());
        HANDLE out = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        if (out == INVALID_HANDLE_VALUE) return false;
        DWORD n = 0;
        const bool flushed = WriteFile(out, data.data(), static_cast<DWORD>(data.size()), &n, nullptr)
                             && n == data.size() && FlushFileBuffers(out);
        const bool closed = CloseHandle(out) != 0;
        if (flushed && closed && MoveFileExW(temp.c_str(), path.c_str(),
                                              MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        DeleteFileW(temp.c_str());
        return false;
    }

public:
    Store() = default;
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;
    ~Store() {
        if (writing.valid()) writing.wait();
        if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
    }

    // Call once after the simulation and world configuration have been loaded.
    bool Load(Env& clock, ambient::Simulation& sim) {
        if (lock != INVALID_HANDLE_VALUE) return false;
        const auto file = _wgetenv(L"JUSTADDMP_STATE");
        if (!file) return true;
        if (!*file) return false;
        const Path target(file);
        const auto guard = target.native() + L".lock";
        lock = CreateFileW(guard.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
        if (lock == INVALID_HANDLE_VALUE) return false;
        prefix = "JAMP-WORLD 1 ";
        if (!Identify(L"JUSTADDMP_WORLD", prefix) || !Identify(L"JUSTADDMP_ROUTES", prefix)) return false;

        HANDLE input = CreateFileW(target.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (input == INVALID_HANDLE_VALUE) {
            if (GetLastError() != ERROR_FILE_NOT_FOUND) return false;
        } else {
            LARGE_INTEGER size{};
            const bool valid = GetFileType(input) == FILE_TYPE_DISK && GetFileSizeEx(input, &size)
                               && size.QuadPart > 0 && size.QuadPart <= static_cast<LONGLONG>(maxBytes);
            std::string data(valid ? static_cast<size_t>(size.QuadPart) : 0, '\0');
            DWORD n = 0;
            const bool read = valid && ReadFile(input, data.data(), static_cast<DWORD>(data.size()), &n, nullptr)
                              && n == data.size();
            CloseHandle(input);
            if (!read || !Restore(data, clock, sim)) return false;
        }
        path = target;
        return true;
    }

    // Pass the clock evaluated at this checkpoint, never its start-of-session sample.
    // Frame thread serializes a bounded immutable snapshot. A single writer
    // handles disk latency. Never queue stale frames behind a slow drive.
    bool Busy() const { return writing.valid(); }
    bool Finished() const {
        return Busy() && writing.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }
    bool Join() {
        if (!Busy()) return true;
        try { return writing.get(); }
        catch (const std::exception&) { return false; }
    }
    bool Save(const Env& clock, const ambient::Simulation& sim, bool background=false) {
        if (Busy()) return false;
        if (path.empty()) return lock == INVALID_HANDLE_VALUE;
        if (!(clock.t >= 0 && clock.t <= 24)) return false;
        std::ostringstream out;
        out.imbue(std::locale::classic());
        // A wrapped double just below midnight can round to 24 as a float.
        out << std::setprecision(std::numeric_limits<double>::max_digits10)
            << (clock.t == 24 ? 0.f : clock.t) << '\n';
        sim.Save(out);
        if (!out) return false;
        const auto body = out.str();
        auto bytes = prefix + std::to_string(Hash(body)) + "\n" + body;
        if (!background) return Replace(bytes);
        try {
            writing = std::async(std::launch::async,[this, data=std::move(bytes)] { return Replace(data); });
            return true;
        } catch (const std::exception&) { return false; }
    }
};

}  // namespace persistence
