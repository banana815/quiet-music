#pragma once
#include <windows.h>
#include <atomic>
#include <string>
#include "json.hpp"

// Start/Call/Search run on one UI-owned worker. Shutdown may cancel from the UI.
class Backend {
public:
    Backend() = default;
    ~Backend();
    Backend(const Backend&) = delete;
    Backend& operator=(const Backend&) = delete;
    void Start();
    nlohmann::json CheckAvailability() const;
    nlohmann::json Call(const std::string& method, const nlohmann::json& params = nlohmann::json::object());
    nlohmann::json Search(const std::wstring& term);
    void Shutdown() noexcept;
private:
    std::atomic<bool> stopped_{false};
    std::atomic<HANDLE> job_{nullptr};
    std::atomic<void*> activeRequest_{nullptr};
    HANDLE input_ = nullptr, output_ = nullptr, process_ = nullptr;
    std::string buffered_;
    std::string storefront_;
    long long sequence_ = 0;
    std::string GetApi(const std::wstring& path, const nlohmann::json& tokens);
};
