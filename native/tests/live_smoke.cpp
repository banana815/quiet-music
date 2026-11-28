// Explicit manual subscription regression. Never registered with CTest.
// Uses the saved account through the production Backend; never calls setup/auth.
#include "backend.h"
#include <tlhelp32.h>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

using nlohmann::json;
namespace {
void Check(bool ok, const char* message) {
    if(!ok) throw std::runtime_error(message);
}
struct Handle {
    HANDLE value = nullptr;
    ~Handle() { if(value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};
void RequireNoPlayerProcesses() {
    Handle snapshot{CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)};
    Check(snapshot.value != INVALID_HANDLE_VALUE, "Cannot inspect running processes; refusing account access");
    PROCESSENTRY32W process{};
    process.dwSize = sizeof(process);
    Check(Process32FirstW(snapshot.value, &process) != FALSE, "Cannot enumerate processes; refusing account access");
    do {
        if(process.th32ProcessID == GetCurrentProcessId()) continue;
        for(const auto name : {L"QuietMusicNative.exe", L"amcore.exe", L"native-helper.exe"}) {
            Check(_wcsicmp(process.szExeFile, name) != 0,
                "Close QuietMusicNative, amcore and native-helper before testing; the profile must be exclusive");
        }
    } while(Process32NextW(snapshot.value, &process));
    Check(GetLastError() == ERROR_NO_MORE_FILES, "Process enumeration failed; refusing account access");
}
json State(Backend& core) {
    const auto raw = core.Call("state");
    json safe = json::object();
    // Never log raw protocol responses, session tokens, URLs or SDK diagnostics.
    for(const auto key : {"status", "trackId", "position", "duration", "volume"})
        if(raw.contains(key)) safe[key] = raw[key];
    return safe;
}
void Log(const char* phase, const json& info) {
    std::cout << json{{"phase",phase},{"data",info}}.dump() << std::endl;
}
json AwaitPlaying(Backend& core, long long minimumPosition) {
    const auto deadline = GetTickCount64() + 90000;
    do {
        Sleep(1000);
        const auto state = State(core);
        Check(state.value("status", "") != "error", "Playback entered error state");
        if(state.value("status", "") == "playing" && state.value("position", 0LL) > minimumPosition)
            return state;
    } while(GetTickCount64() < deadline);
    throw std::runtime_error("Playback did not start or advance within 90 seconds");
}
void CatalogRegression(Backend& core) {
    for(const auto type : {"songs", "albums", "playlists"}) {
        const auto page = core.SearchCatalog(type == std::string("playlists") ? L"Chill" : L"Coldplay", type);
        Check(page.at("items").is_array() && !page.at("items").empty(), "Catalog category returned no results");
        Log("catalog_category", {{"kind",type},{"count",page.at("items").size()},{"hasMore",!page.value("next", "").empty()}});
        if(!page.value("next", "").empty()) {
            const auto next = core.SearchCatalog(type == std::string("playlists") ? L"Chill" : L"Coldplay", type, page.at("next"));
            Check(next.at("items").is_array() && !next.at("items").empty(), "Catalog next page was empty");
            Check(next.at("items").at(0).at("id") != page.at("items").at(0).at("id"), "Catalog next page repeated its first item");
            Log("catalog_next_page", {{"kind",type},{"count",next.at("items").size()}});
        }
        if(type != std::string("songs")) {
            const auto& first = page.at("items").at(0);
            const auto tracks = core.CollectionTracks(first.at("kind"), first.at("id"));
            Check(tracks.is_array() && !tracks.empty(), "Collection returned no tracks");
            size_t playable = 0;
            for(const auto& track : tracks) if(track.value("playable", false)) ++playable;
            Check(playable > 0, "Collection had no playable tracks");
            Log("collection_tracks", {{"kind",first.at("kind")},{"count",tracks.size()},{"playable",playable}});
        }
    }
    const auto library = core.LibraryPlaylists();
    Check(library.at("items").is_array(), "Library playlists were not an array");
    Log("library_playlists", {{"count",library.at("items").size()},{"hasMore",!library.value("next", "").empty()}});
    if(!library.value("next", "").empty()) {
        const auto next = core.LibraryPlaylists(library.at("next"));
        Check(next.at("items").is_array() && !next.at("items").empty(), "Library next page was empty");
        Log("library_next_page", {{"count",next.at("items").size()}});
    }
    if(!library.at("items").empty()) {
        const auto& first = library.at("items").at(0);
        const auto tracks = core.CollectionTracks(first.at("kind"), first.at("id"));
        Check(tracks.is_array(), "Library playlist tracks were not an array");
        size_t playable = 0;
        for(const auto& track : tracks) if(track.value("playable", false)) ++playable;
        // Empty or uploaded-only user playlists are valid and need not be playable.
        Log("library_playlist_tracks", {{"count",tracks.size()},{"playable",playable}});
    }
}
}

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    const bool catalogOnly = argc == 3 && std::string(argv[2]) == "--catalog-only";
    if((argc != 2 && !catalogOnly) || std::string(argv[1]) != "--use-saved-account") {
        std::cerr << "Manual test only. Close the player, then explicitly pass --use-saved-account [--catalog-only].\n";
        return 2;
    }
    try {
        // Hold the same named object as the GUI so it cannot open during this test.
        Handle guard{CreateMutexW(nullptr, FALSE, L"Local\\QuietMusicNative.SingleInstance")};
        const auto mutexError = GetLastError();
        Check(guard.value != nullptr, "Cannot reserve the player profile");
        Check(mutexError != ERROR_ALREADY_EXISTS, "QuietMusic is already running; close it before testing");
        RequireNoPlayerProcesses();
        Backend core;
        core.Start();
        const auto doctor = core.Call("doctor");
        Check(doctor.value("helperPresent", false) && doctor.value("sessionPresent", false),
            "An already prepared runtime and saved subscribed account are required; no automatic setup or sign-in");
        if(catalogOnly) {
            CatalogRegression(core);
            core.Shutdown();
            Log("catalog_passed", {{"audioPlayback",false},{"credentialsLogged",false}});
            return 0;
        }
        const auto songs = core.Search(L"Coldplay Yellow");
        Check(!songs.empty(), "Catalog returned no songs");
        Check(songs[0].value("durationMs", 0LL) > 120000, "Choose a full song over two minutes");
        Log("catalog", {{"count",songs.size()},{"trackId",songs[0].at("id")},
            {"durationMs",songs[0].at("durationMs")}});
        core.Call("volume", {{"percent",0}});
        core.Call("play", {{"trackId",songs[0].at("id")},{"position",0},{"quality","aac"}});
        auto state = AwaitPlaying(core, 1000);
        Check(state.value("duration", 0LL) > 120000, "Backend did not report full song duration");
        Log("playing", state);
        Sleep(22000);
        auto before = State(core);
        Check(before.value("status", "") == "playing" &&
            before.value("position", 0LL) > state.value("position", 0LL) + 15000, "Playback did not advance");
        core.Call("seek", {{"position",90000},{"quality","aac"}});
        state = AwaitPlaying(core, 90500);
        Log("seek_90_seconds", state);
        core.Call("pause");
        Sleep(500);
        before = State(core);
        Sleep(5000);
        state = State(core);
        Check(state.value("status", "") == "paused", "Pause failed");
        Check(std::abs(state.value("position", 0LL) - before.value("position", 0LL)) < 500,
            "Position advanced while paused");
        Log("paused", state);
        core.Call("resume");
        state = AwaitPlaying(core, before.value("position", 0LL) + 1000);
        Log("resumed", state);
        core.Call("stop");
        state = State(core);
        Check(state.value("status", "") == "idle", "Stop failed");
        Log("stopped", state);
        core.Shutdown();
        Log("passed", {{"muted",true},{"seekMs",90000}});
        return 0;
    } catch(const std::exception& error) {
        Log("failed", {{"message",error.what()}});
        return 1;
    }
}
