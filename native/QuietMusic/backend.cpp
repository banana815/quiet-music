#include "backend.h"
#include "catalog_api.h"
#include <winhttp.h>
#include <shlobj.h>
#include <sddl.h>
#include <aclapi.h>
#include <filesystem>
#include <vector>
#include <stdexcept>
#include <algorithm>
#include <chrono>
#include <map>
#include <cwctype>

using nlohmann::json;
namespace {
struct Handle {
    HANDLE value = nullptr;
    ~Handle() { if(value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};
struct Http {
    HINTERNET value = nullptr;
    ~Http() { if(value) WinHttpCloseHandle(value); }
};
[[noreturn]] void Fail(const char* message) { throw std::runtime_error(message); }
std::string Utf8(const std::wstring& text) {
    if(text.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if(!n) Fail("搜索文字无效。");
    std::string result(n, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), result.data(), n, nullptr, nullptr);
    return result;
}
std::wstring Ascii(const std::string& value) {
    if(value.size() > 65536 || std::any_of(value.begin(), value.end(), [](unsigned char c){ return c < 32 || c > 126; }))
        Fail("账户令牌格式无效，请重新连接账户。");
    return {value.begin(), value.end()};
}
std::string Encode(const std::wstring& text) {
    const auto bytes = Utf8(text);
    std::string result;
    constexpr char hex[] = "0123456789ABCDEF";
    for(unsigned char c : bytes) {
        if((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') result += c;
        else { result += '%'; result += hex[c >> 4]; result += hex[c & 15]; }
    }
    return result;
}
std::wstring ExecutableDirectory() {
    std::vector<wchar_t> path(32768);
    const auto size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if(!size || size == path.size()) Fail("无法确定程序目录。");
    return std::filesystem::path(std::wstring(path.data(), size)).parent_path().wstring();
}
std::vector<wchar_t> ChildEnvironment() {
    // Go/libcurl do not read Windows' manual proxy settings themselves. Inherit
    // existing environment overrides; otherwise pass the user's proxy to this child only.
    std::map<std::wstring, std::wstring> entries;
    auto raw = GetEnvironmentStringsW();
    if(!raw) Fail("无法读取核心进程环境。");
    for(auto p = raw; *p; p += wcslen(p) + 1) {
        std::wstring entry(p);
        auto equal = entry.find(L'=', entry[0] == L'=' ? 1 : 0);
        if(equal == std::wstring::npos) continue;
        auto key = entry.substr(0, equal);
        std::transform(key.begin(), key.end(), key.begin(), [](wchar_t c){return static_cast<wchar_t>(towupper(c));});
        entries[key] = entry.substr(equal + 1);
    }
    FreeEnvironmentStringsW(raw);
    WINHTTP_CURRENT_USER_IE_PROXY_CONFIG proxy{};
    if(WinHttpGetIEProxyConfigForCurrentUser(&proxy)) {
        if(proxy.lpszProxy && !entries.contains(L"HTTPS_PROXY")) {
            std::wstring value(proxy.lpszProxy);
            if(value.find(L'=') != std::wstring::npos) {
                auto begin = value.find(L"https=");
                if(begin == std::wstring::npos) begin = value.find(L"http=");
                if(begin != std::wstring::npos) { begin = value.find(L'=', begin) + 1; value = value.substr(begin, value.find(L';', begin) - begin); }
                else value.clear();
            }
            if(!value.empty()) {
                if(value.find(L"://") == std::wstring::npos) value = L"http://" + value;
                entries[L"HTTPS_PROXY"] = value;
                if(!entries.contains(L"HTTP_PROXY")) entries[L"HTTP_PROXY"] = value;
            }
        }
        if(proxy.lpszProxy) GlobalFree(proxy.lpszProxy);
        if(proxy.lpszProxyBypass) GlobalFree(proxy.lpszProxyBypass);
        if(proxy.lpszAutoConfigUrl) GlobalFree(proxy.lpszAutoConfigUrl);
    }
    std::vector<wchar_t> block;
    for(const auto& [key, value] : entries) {
        auto entry = key + L"=" + value;
        block.insert(block.end(), entry.begin(), entry.end()); block.push_back(0);
    }
    block.push_back(0);
    return block;
}
std::wstring PrivateDataDirectory() {
    PWSTR local = nullptr;
    if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) Fail("无法打开本地账户目录。");
    std::wstring path = std::wstring(local) + L"\\QuietMusicNative";
    CoTaskMemFree(local);
    Handle token;
    if(!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token.value)) Fail("无法检查当前用户。");
    DWORD size = 0;
    GetTokenInformation(token.value, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> data(size);
    if(!GetTokenInformation(token.value, TokenUser, data.data(), size, &size)) Fail("无法检查当前用户。");
    LPWSTR sid = nullptr;
    if(!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(data.data())->User.Sid, &sid)) Fail("无法检查账户目录权限。");
    std::wstring rules = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;" + std::wstring(sid) + L")";
    LocalFree(sid);
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if(!ConvertStringSecurityDescriptorToSecurityDescriptorW(rules.c_str(), SDDL_REVISION_1, &descriptor, nullptr)) Fail("无法保护账户目录。");
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
    bool created = CreateDirectoryW(path.c_str(), &attributes) != FALSE || GetLastError() == ERROR_ALREADY_EXISTS;
    const auto flags = GetFileAttributesW(path.c_str());
    BOOL present = FALSE, defaulted = FALSE;
    PACL acl = nullptr;
    GetSecurityDescriptorDacl(descriptor, &present, &acl, &defaulted);
    DWORD secured = ERROR_ACCESS_DENIED;
    if(created && flags != INVALID_FILE_ATTRIBUTES && (flags & FILE_ATTRIBUTE_DIRECTORY) && !(flags & FILE_ATTRIBUTE_REPARSE_POINT))
        secured = SetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, acl, nullptr);
    LocalFree(descriptor);
    if(secured != ERROR_SUCCESS) Fail("无法保护账户目录，尚未启动播放核心。");
    return path;
}
std::string SafeError(const std::string& code) {
    if(code == "signIn") return "请先连接有 Apple Music 订阅的账户。";
    if(code == "setup") return "播放运行库未就绪，请点击“准备播放核心”。";
    if(code == "busy") return "正在连接账户，请完成或取消登录窗口。";
    if(code == "unsupported") return "核心不支持此曲目或 AAC 音质，不会改播试听。";
    if(code == "invalid") return "播放请求参数无效。";
    return "播放核心操作失败。请检查网络、账户订阅及曲目所在地区。";
}
}

json Backend::CheckAvailability() const {
    // Startup must not launch amcore, create a profile, or read account tokens.
    auto isFile = [](const std::wstring& path) {
        const DWORD attributes = GetFileAttributesW(path.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
    };
    const auto bundle = ExecutableDirectory() + L"\\backend";
    PWSTR local = nullptr;
    if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) Fail("无法检查本地账户目录。");
    const std::wstring session = std::wstring(local) + L"\\QuietMusicNative\\session\\";
    CoTaskMemFree(local);
    return {
        {"corePresent", isFile(bundle + L"\\amcore.exe")},
        {"helperPresent", isFile(bundle + L"\\native\\windows-amd64\\native-helper.exe")},
        {"sessionPresent", isFile(session + L"DEVELOPER_TOKEN") && isFile(session + L"MUSIC_TOKEN")}
    };
}

Backend::~Backend() {
    Shutdown();
    if(process_) { WaitForSingleObject(process_, 3000); CloseHandle(process_); }
    if(input_) CloseHandle(input_);
    if(output_) CloseHandle(output_);
    if(auto job = job_.exchange(nullptr)) CloseHandle(job);
}
void Backend::Shutdown() noexcept {
    stopped_ = true;
    if(auto request = activeRequest_.exchange(nullptr)) WinHttpCloseHandle(request);
    if(auto job = job_.load()) TerminateJobObject(job, 0);
}
void Backend::Start() {
    if(stopped_) Fail("播放器已关闭。");
    if(process_) return;
    auto folder = ExecutableDirectory() + L"\\backend";
    auto exe = folder + L"\\amcore.exe";
    if(GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) Fail("缺少 backend/amcore.exe。请使用完整的原生实验版便携包。");
    auto profile = PrivateDataDirectory();
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    Handle childIn, childOut, childError;
    if(!CreatePipe(&childIn.value, &input_, &security, 0) || !CreatePipe(&output_, &childOut.value, &security, 0)) Fail("无法创建播放通信管道。");
    SetHandleInformation(input_, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(output_, HANDLE_FLAG_INHERIT, 0);
    childError.value = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, 0, nullptr);
    if(childError.value == INVALID_HANDLE_VALUE) Fail("无法配置播放核心输出。");
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if(!job) Fail("无法创建播放任务。");
    job_ = job;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if(!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof(limit))) Fail("无法管理播放任务。");
    // Restrict handle inheritance to the three anonymous pipes, never other app handles.
    SIZE_T attributeBytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeBytes);
    std::vector<BYTE> attributes(attributeBytes);
    auto attributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
    if(!InitializeProcThreadAttributeList(attributeList, 1, 0, &attributeBytes)) Fail("无法配置核心进程。");
    HANDLE inherited[] = {childIn.value, childOut.value, childError.value};
    if(!UpdateProcThreadAttribute(attributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof(inherited), nullptr, nullptr)) {
        DeleteProcThreadAttributeList(attributeList); Fail("无法保护通信管道。");
    }
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    start.StartupInfo.wShowWindow = SW_HIDE;
    start.StartupInfo.hStdInput = childIn.value;
    start.StartupInfo.hStdOutput = childOut.value;
    start.StartupInfo.hStdError = childError.value;
    start.lpAttributeList = attributeList;
    std::wstring command = L"\"" + exe + L"\" --data-dir \"" + profile + L"\" --app-name \"Quiet Music Native\" --language zh-CN serve";
    auto environment = ChildEnvironment();
    PROCESS_INFORMATION info{};
    BOOL launched = CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, environment.data(), folder.c_str(), &start.StartupInfo, &info);
    DeleteProcThreadAttributeList(attributeList);
    if(!launched) Fail("无法启动播放核心，请确认便携包文件完整。");
    process_ = info.hProcess;
    if(!AssignProcessToJobObject(job, process_) || stopped_) {
        TerminateProcess(process_, 1); CloseHandle(info.hThread); Fail("无法管理播放核心生命周期。");
    }
    ResumeThread(info.hThread);
    CloseHandle(info.hThread);
    try {
        auto hello = Call("hello");
        if(catalog_api::Field(hello, "protocol") != 1) Fail("播放核心协议不兼容。");
    } catch(...) {
        Shutdown();
        throw;
    }
}
json Backend::Call(const std::string& method, const json& params) {
    if(!process_) Start();
    if(stopped_) Fail("播放器已关闭。");
    auto id = ++sequence_;
    auto message = json{{"id",id},{"method",method},{"params",params}}.dump() + "\n";
    DWORD written = 0;
    if(message.size() > 65536 || !WriteFile(input_, message.data(), static_cast<DWORD>(message.size()), &written, nullptr) || written != message.size())
        Fail("播放核心已断开，请重新启动程序。");
    const auto timeout = method == "auth" ? 540000ULL : method == "setup" ? 300000ULL : 30000ULL;
    const auto deadline = GetTickCount64() + timeout;
    while(!stopped_ && GetTickCount64() < deadline) {
        auto end = buffered_.find('\n');
        if(end != std::string::npos) {
            auto line = buffered_.substr(0, end);
            buffered_.erase(0, end + 1);
            auto result = json::parse(line, nullptr, false);
            if(result.is_discarded() || !result.is_object()) Fail("播放核心返回了无效响应。");
            if(catalog_api::Field(result, "id") != id) continue;
            if(!catalog_api::Field(result, "ok").is_boolean()) Fail("播放核心返回了无效响应。");
            if(!result["ok"].get<bool>()) throw std::runtime_error(SafeError(catalog_api::Text(catalog_api::Field(result,"error"),"code",64)));
            if(method == "auth" || method == "logout") storefront_.clear();
            return result.value("result", json());
        }
        DWORD available = 0;
        if(!PeekNamedPipe(output_, nullptr, 0, nullptr, &available, nullptr)) Fail("播放核心已退出，请重新启动程序。");
        if(available) {
            char data[8192]; DWORD count = 0;
            if(!ReadFile(output_, data, std::min<DWORD>(available, sizeof(data)), &count, nullptr) || !count) Fail("播放核心连接中断。");
            buffered_.append(data, count);
            if(buffered_.size() > 2 * 1024 * 1024) Fail("播放核心响应过大。");
        } else {
            if(WaitForSingleObject(process_, 0) == WAIT_OBJECT_0) Fail("播放核心已退出，请重新启动程序。");
            Sleep(15);
        }
    }
    if(stopped_) Fail("播放器已关闭。");
    Fail("播放核心响应超时，请稍后重试或重新启动程序。");
}
std::string Backend::GetApi(const std::wstring& path, const json& tokens) {
    if(stopped_) Fail("播放器已关闭。");
    if(std::any_of(path.begin(), path.end(), [](wchar_t c){return c > 127;})) catalog_api::Invalid();
    catalog_api::ValidateApiPath(Utf8(path));
    const auto developer = catalog_api::Text(tokens, "developerToken", 65536);
    const auto user = catalog_api::Text(tokens, "mediaUserToken", 65536);
    if(developer.empty() || user.empty()) Fail("账户授权无效，请重新连接账户。");
    // Authenticated traffic goes only to Apple's API, with no redirects or URL logging.
    Http session{WinHttpOpen(L"QuietMusicNative/0.2", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if(!session.value) Fail("无法初始化搜索网络。");
    WinHttpSetTimeouts(session.value, 5000, 10000, 15000, 15000);
    Http connection{WinHttpConnect(session.value, L"amp-api.music.apple.com", INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if(!connection.value) Fail("无法连接 Apple Music。");
    const auto request = WinHttpOpenRequest(connection.value, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if(!request) Fail("无法创建搜索请求。");
    activeRequest_ = request;
    struct RequestCleanup { std::atomic<void*>& handle; ~RequestCleanup() { if(auto h = handle.exchange(nullptr)) WinHttpCloseHandle(h); } } cleanup{activeRequest_};
    if(stopped_) Fail("播放器已关闭。");
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if(!WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy))) Fail("无法保护 Apple Music 请求。");
    auto headers = L"Authorization: Bearer " + Ascii(developer) +
        L"\r\nMusic-User-Token: " + Ascii(user) + L"\r\nOrigin: https://music.apple.com\r\nAccept: application/json\r\n";
    if(!WinHttpSendRequest(request, headers.c_str(), static_cast<DWORD>(headers.size()), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
       !WinHttpReceiveResponse(request, nullptr)) Fail("Apple Music 搜索网络不可用，请检查连接。");
    DWORD status = 0, size = sizeof(status);
    if(!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) Fail("无法读取搜索状态。");
    if(status == 401 || status == 403) Fail("账户授权失效或没有访问权限，请重新连接账户。");
    if(status == 429) Fail("搜索请求过于频繁，请稍后重试。");
    if(status != 200) Fail("Apple Music 暂时无法完成搜索。");
    std::string body;
    while(!stopped_) {
        char buffer[8192]; DWORD count = 0;
        if(!WinHttpReadData(request, buffer, sizeof(buffer), &count)) Fail("搜索响应中断。");
        if(!count) return body;
        body.append(buffer, count);
        if(body.size() > 3 * 1024 * 1024) Fail("搜索结果过大。");
    }
    Fail("播放器已关闭。");
}
void Backend::LoadStorefront(const json& tokens) {
    if(!storefront_.empty()) return;
    const auto response = catalog_api::Parse(GetApi(L"/v1/me/storefront", tokens));
    const auto& rows = catalog_api::Rows(response);
    if(rows.empty()) Fail("账户地区无效。");
    const auto region = catalog_api::Text(rows[0], "id", 2);
    if(!catalog_api::Storefront(region)) Fail("账户地区无效。");
    storefront_ = region;
}
json Backend::SearchCatalog(const std::wstring& term, const std::string& type, const std::string& next) {
    if(term.empty() || term.size() > 200) Fail("请输入 1 至 200 字的搜索内容。");
    if(type != "songs" && type != "albums" && type != "playlists") Fail("不支持的搜索类型。");
    if(!next.empty()) catalog_api::ValidateApiPath(next);
    const auto tokens = Call("session");
    LoadStorefront(tokens);
    const auto route = "/v1/catalog/" + storefront_ + "/search";
    const auto encoded = Encode(term);
    const auto path = next.empty() ? route + "?types=" + type + "&limit=25&term=" + encoded : catalog_api::ValidateNext(next, route);
    return catalog_api::Page(catalog_api::Parse(GetApi(Ascii(path), tokens)), type, route, true);
}
json Backend::LibraryPlaylists(const std::string& next) {
    const std::string route = "/v1/me/library/playlists";
    const auto path = next.empty() ? route + "?limit=100" : catalog_api::ValidateNext(next, route);
    const auto tokens = Call("session");
    return catalog_api::Page(catalog_api::Parse(GetApi(Ascii(path), tokens)), "library-playlists", route, false);
}
json Backend::CollectionTracks(const std::string& kind, const std::string& id) {
    // Validate the UI selection before starting a core or reading an account.
    (void)catalog_api::TrackPath(kind, id, "us");
    const auto tokens = Call("session");
    if(kind != "library-playlist") LoadStorefront(tokens);
    const auto initial = catalog_api::TrackPath(kind, id, storefront_);
    return catalog_api::AllTracks(initial, [&](const std::string& path) {
        return catalog_api::Parse(GetApi(Ascii(path), tokens));
    });
}
json Backend::Search(const std::wstring& term) {
    json songs = json::array();
    const auto page = SearchCatalog(term, "songs");
    for(const auto& row : page["items"])
        if(row["playable"].get<bool>()) songs.push_back(row);
    return songs;
}
