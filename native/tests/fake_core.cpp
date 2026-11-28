#include <windows.h>
#include <iostream>
#include <string>
#include <vector>
#include "json.hpp"

using nlohmann::json;
namespace {
std::wstring Environment(const wchar_t* name) {
    const auto count = GetEnvironmentVariableW(name, nullptr, 0);
    if(!count) return {};
    std::vector<wchar_t> value(count);
    GetEnvironmentVariableW(name, value.data(), count);
    return value.data();
}
void Reply(long long id, const json& result) {
    std::cout << json{{"id",id},{"ok",true},{"result",result}}.dump() << std::endl;
}
void Error(long long id, const char* code) {
    // Deliberately untrusted diagnostic text must never reach the frontend.
    std::cout << json{{"id",id},{"ok",false},{"error",{
        {"code",code},{"message","UNTRUSTED_BACKEND_DIAGNOSTIC"},
        {"details",{{"arbitrary","never display this raw payload"}}}}}}.dump() << std::endl;
}
}

int main() {
    const auto mode = Environment(L"QUIET_MUSIC_FAKE_MODE");
    // Test-only, pagefile-backed PID acknowledgement. This does not touch the
    // real session directory or leave a PID file behind.
    const auto mappingName = Environment(L"QUIET_MUSIC_FAKE_PID_MAPPING");
    if(!mappingName.empty()) {
        const auto mapping = OpenFileMappingW(FILE_MAP_WRITE, FALSE, mappingName.c_str());
        if(!mapping) return 4;
        auto pid = static_cast<volatile LONG*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(LONG)));
        if(!pid) { CloseHandle(mapping); return 5; }
        InterlockedExchange(pid, static_cast<LONG>(GetCurrentProcessId()));
        UnmapViewOfFile(const_cast<LONG*>(pid));
        CloseHandle(mapping);
    }
    std::string line;
    while(std::getline(std::cin, line)) {
        const auto request = json::parse(line, nullptr, false);
        if(!request.is_object()) return 2;
        const auto id = request.value("id", 0LL);
        const auto method = request.value("method", "");
        if(method == "hello") {
            Reply(id, {{"protocol",mode == L"incompatible" ? 2 : 1}});
            continue;
        }
        if(method == "session") { Error(id, "signIn"); continue; }
        if(method == "wait") {
            const auto eventName = Environment(L"QUIET_MUSIC_TEST_READY_EVENT");
            const auto ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, eventName.c_str());
            if(!ready) return 3;
            SetEvent(ready);
            CloseHandle(ready);
            Sleep(INFINITE);
            return 0;
        }
        if(mode == L"safe_error") { Error(id, "unknown_untrusted_error_code"); continue; }
        if(mode == L"wrong_id") Reply(id + 500, {{"value","wrong response"}});
        if(mode == L"malformed") { std::cout << "this is not JSON" << std::endl; continue; }
        if(mode == L"oversized") {
            // No newline: the frontend must bound a growing JSON Lines frame.
            std::cout << std::string(2 * 1024 * 1024 + 8192, 'x') << std::flush;
            continue;
        }
        Reply(id, {{"state","paused"},{"pid",GetCurrentProcessId()},
                   {"echo",request.value("params",json::object())}});
    }
    return 0;
}
