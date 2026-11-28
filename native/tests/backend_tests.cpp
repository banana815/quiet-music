#include "backend.h"
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string>

using nlohmann::json;
using namespace std::chrono_literals;
namespace {
void Check(bool condition, const char* message) {
    if(!condition) throw std::runtime_error(message);
}
template<class Action> std::string Failure(Action action) {
    try { action(); }
    catch(const std::exception& error) { return error.what(); }
    throw std::runtime_error("Expected operation to fail");
}
struct Handle {
    HANDLE value = nullptr;
    ~Handle() { if(value) CloseHandle(value); }
};
void Mode(const std::string& name) {
    const std::wstring value(name.begin(), name.end());
    Check(SetEnvironmentVariableW(L"QUIET_MUSIC_FAKE_MODE",value.c_str()) != FALSE, "Set fake mode");
}
void Roundtrip() {
    Backend backend;
    backend.Start();
    const json parameters{{"volume",0},{"term","测试歌曲"},{"position",123456789}};
    const auto state = backend.Call("state", parameters);
    Check(state.at("state") == "paused", "Receive state from the fake core");
    Check(state.at("echo") == parameters, "Preserve Unicode, numeric values and zero volume");
    Check(backend.Call("state").at("pid") == state.at("pid"), "Reuse a single child process across calls");
}
void SafeError() {
    Backend backend;
    const auto error = Failure([&] { backend.Call("state"); });
    Check(error == "播放核心操作失败。请检查网络、账户订阅及曲目所在地区。", "Translate unknown core errors safely");
    Check(error.find("UNTRUSTED") == std::string::npos, "Never forward raw child diagnostics");
}
void NoAccount() {
    Backend backend;
    Check(Failure([&] { backend.Search(L""); }) == "请输入 1 至 200 字的搜索内容。", "Reject an empty query before requesting credentials");
    Check(Failure([&] { backend.Search(std::wstring(201,L'x')); }) == "请输入 1 至 200 字的搜索内容。", "Bound query length");
    Check(Failure([&] { backend.Search(L"Coldplay"); }) == "请先连接有 Apple Music 订阅的账户。", "Stop unauthenticated search at session response; no network or fallback previews");
}
void WrongId() {
    Backend backend;
    Check(backend.Call("state").at("state") == "paused", "Ignore a response for another request ID");
    Check(backend.Call("state").at("state") == "paused", "Maintain stream alignment after wrong IDs");
}
void Malformed() {
    Backend backend;
    Check(Failure([&] { backend.Call("state"); }) == "播放核心返回了无效响应。", "Reject malformed JSON Lines response");
}
void Oversized() {
    Backend backend;
    Check(Failure([&] { backend.Call("state"); }) == "播放核心响应过大。", "Bound a child response even without a newline");
}
void Shutdown() {
    Backend backend;
    const auto pid = backend.Call("state").at("pid").get<DWORD>();
    Handle child{OpenProcess(SYNCHRONIZE, FALSE, pid)};
    Check(child.value != nullptr, "Observe the owned fake process");
    const auto eventName = L"Local\\QuietMusicBackendTest.Ready." + std::to_wstring(GetCurrentProcessId());
    Handle ready{CreateEventW(nullptr, TRUE, FALSE, eventName.c_str())};
    Check(ready.value != nullptr, "Create fake request acknowledgement");
    Check(SetEnvironmentVariableW(L"QUIET_MUSIC_TEST_READY_EVENT",eventName.c_str()) != FALSE, "Set fake event");
    // The child already exists. Send the event name as an explicit test command
    // is unnecessary: restart this test's backend after setting its environment.
    backend.Shutdown();
    Check(WaitForSingleObject(child.value, 2000) == WAIT_OBJECT_0, "First owned fake process terminates");
    Backend pending;
    const auto pendingPid = pending.Call("state").at("pid").get<DWORD>();
    Handle pendingChild{OpenProcess(SYNCHRONIZE,FALSE,pendingPid)};
    Check(pendingChild.value != nullptr, "Observe pending request child");
    auto request = std::async(std::launch::async, [&] { return Failure([&] { pending.Call("wait"); }); });
    if(WaitForSingleObject(ready.value, 3000) != WAIT_OBJECT_0) {
        pending.Shutdown();
        request.wait();
        throw std::runtime_error("Fake core did not receive the pending request");
    }
    const auto start = std::chrono::steady_clock::now();
    pending.Shutdown();
    Check(request.wait_for(2s) == std::future_status::ready, "Shutdown cancels pending request promptly");
    Check(!request.get().empty(), "Pending request reports cancellation");
    Check(WaitForSingleObject(pendingChild.value, 2000) == WAIT_OBJECT_0, "Shutdown kills the owned fake core");
    Check(std::chrono::steady_clock::now() - start < 3s, "Shutdown is bounded");
    pending.Shutdown(); // Idempotent, including after child exit.
    Check(Failure([&] { pending.Start(); }) == "播放器已关闭。", "Cannot restart a closed backend");
    SetEnvironmentVariableW(L"QUIET_MUSIC_TEST_READY_EVENT",nullptr);
}
void Incompatible() {
    const auto mappingName = L"Local\\QuietMusicBackendTest.Pid." + std::to_wstring(GetCurrentProcessId());
    Handle mapping{CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(LONG), mappingName.c_str())};
    Check(mapping.value != nullptr, "Create fake core PID acknowledgement");
    struct Mapping {
        volatile LONG* value;
        ~Mapping() { if(value) UnmapViewOfFile(const_cast<LONG*>(value)); }
    } pid{static_cast<volatile LONG*>(MapViewOfFile(mapping.value, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(LONG)))};
    Check(pid.value != nullptr, "Map fake core PID acknowledgement");
    Check(SetEnvironmentVariableW(L"QUIET_MUSIC_FAKE_PID_MAPPING",mappingName.c_str()) != FALSE, "Set fake PID mapping");
    Backend backend;
    Check(Failure([&] { backend.Start(); }) == "播放核心协议不兼容。", "Reject incompatible hello version");
    Check(Failure([&] { backend.Call("state"); }) == "播放器已关闭。", "A subsequent call cannot bypass the failed version gate");
    const auto childPid = static_cast<DWORD>(InterlockedCompareExchange(pid.value, 0, 0));
    Check(childPid != 0, "The fake core acknowledged its process ID");
    Handle child{OpenProcess(SYNCHRONIZE, FALSE, childPid)};
    if(child.value) Check(WaitForSingleObject(child.value, 2000) == WAIT_OBJECT_0, "Protocol failure terminates the owned child before backend destruction");
    else Check(GetLastError() == ERROR_INVALID_PARAMETER, "Only an already-exited child may be absent");
    SetEnvironmentVariableW(L"QUIET_MUSIC_FAKE_PID_MAPPING",nullptr);
}
}

int main(int argc, char** argv) {
    if(argc != 2) return 2;
    const std::string scenario = argv[1];
    try {
        Mode(scenario);
        if(scenario == "roundtrip") Roundtrip();
        else if(scenario == "safe_error") SafeError();
        else if(scenario == "no_account") NoAccount();
        else if(scenario == "wrong_id") WrongId();
        else if(scenario == "malformed") Malformed();
        else if(scenario == "oversized") Oversized();
        else if(scenario == "shutdown") Shutdown();
        else if(scenario == "incompatible") Incompatible();
        else return 2;
        std::cout << "PASS " << scenario << '\n';
        return 0;
    } catch(const std::exception& error) {
        std::cerr << "FAIL " << scenario << ": " << error.what() << '\n';
        return 1;
    }
}
