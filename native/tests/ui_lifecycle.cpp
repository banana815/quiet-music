// Real window/message lifecycle with an entirely in-memory Backend. No account,
// network, child process, visible window, notification icon or desktop activation.
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <algorithm>
#include <array>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <iostream>
#include <stdexcept>
#include "backend.h"

namespace fixture {
struct Desktop {
    bool icon = false, failAdd = false, failVersion = false;
    UINT interval = 0, menuCommand = 0;
    int adds = 0, deletes = 0, restores = 0, dialogs = 0;
} desktop;
BOOL WINAPI Notify(DWORD message, PNOTIFYICONDATAW) {
    if(message == NIM_ADD) {
        ++desktop.adds;
        if(desktop.failAdd) return FALSE;
        desktop.icon = true;
    }
    if(message == NIM_SETVERSION && desktop.failVersion) return FALSE;
    if(message == NIM_DELETE) { ++desktop.deletes; desktop.icon = false; }
    return TRUE;
}
BOOL WINAPI Show(HWND, int command) {
    if(command == SW_RESTORE) ++desktop.restores;
    return TRUE; // The real top-level HWND always remains invisible.
}
BOOL WINAPI Foreground(HWND) { return TRUE; }
BOOL WINAPI Cursor(LPPOINT point) { *point = {}; return TRUE; }
int WINAPI Dialog(HWND, LPCWSTR, LPCWSTR, UINT) { ++desktop.dialogs; return IDNO; }
BOOL WINAPI Menu(HMENU, UINT, int, int, int, HWND, const RECT*) {
    const UINT result = desktop.menuCommand;
    desktop.menuCommand = 0;
    return static_cast<BOOL>(result);
}
UINT_PTR WINAPI Timer(HWND, UINT_PTR id, UINT interval, TIMERPROC) { desktop.interval = interval; return id; }
BOOL WINAPI Kill(HWND, UINT_PTR) { desktop.interval = 0; return TRUE; }
struct Core {
    std::mutex mutex;
    std::condition_variable wake;
    nlohmann::json state{{"status","idle"},{"position",0},{"duration",180000},{"volume",50}};
    int availability = 0, searches = 0, plays = 0, shutdowns = 0;
    bool blockSearch = false, searchEntered = false, blockState = false, stateEntered = false;
    bool stopped = false;
    bool blockCollection = false, collectionEntered = false;
    int collections = 0;
    std::string lastKind, lastCollection;
    std::string lastTrack;
} core;
}

// Include the actual UI, not a copied state machine. All desktop-facing calls
// are intercepted after their system declarations have already been included.
#define Shell_NotifyIconW fixture::Notify
#define ShowWindow fixture::Show
#define SetForegroundWindow fixture::Foreground
#define GetCursorPos fixture::Cursor
#define MessageBoxW fixture::Dialog
#define TrackPopupMenu fixture::Menu
#define SetTimer fixture::Timer
#define KillTimer fixture::Kill
#define wWinMain UnusedApplicationEntry
#include "../QuietMusic/main.cpp"
#undef wWinMain
#undef KillTimer
#undef SetTimer
#undef TrackPopupMenu
#undef MessageBoxW
#undef GetCursorPos
#undef SetForegroundWindow
#undef ShowWindow
#undef Shell_NotifyIconW

// backend.cpp is deliberately NOT linked into this executable.
Backend::~Backend() { Shutdown(); }
void Backend::Start() {
    if(stopped_) throw std::runtime_error("Fake core is stopped");
}
nlohmann::json Backend::CheckAvailability() const {
    std::lock_guard lock(fixture::core.mutex);
    ++fixture::core.availability;
    return {{"corePresent",true},{"helperPresent",true},{"sessionPresent",false}};
}
nlohmann::json Backend::Search(const std::wstring& term) {
    std::unique_lock lock(fixture::core.mutex);
    auto& core = fixture::core;
    ++core.searches;
    core.searchEntered = true;
    core.wake.notify_all();
    core.wake.wait(lock, [&] { return !core.blockSearch || core.stopped; });
    if(core.stopped) throw std::runtime_error("Fake request cancelled");
    const auto first = term == L"updated search" ? "21" : "11";
    const auto second = term == L"updated search" ? "22" : "12";
    return nlohmann::json::array({
        {{"id",first},{"title",std::string("Track ") + first},{"artist","Fixture"},{"durationMs",180000}},
        {{"id",second},{"title",std::string("Track ") + second},{"artist","Fixture"},{"durationMs",180000}}});
}
nlohmann::json Backend::SearchCatalog(const std::wstring& term, const std::string& type, const std::string& next) {
    if(type == "songs") {
        auto items = Search(term);
        for(auto& item : items) { item["kind"] = "song"; item["playable"] = true; }
        return {{"items",items},{"next",""}};
    }
    if(term == L"error") throw std::runtime_error("Fixture catalog request failed");
    const bool album = type == "albums";
    const auto id = album ? (next.empty() ? "a1" : "a2") : "p1";
    return {{"items",nlohmann::json::array({{{"id",id},{"kind",album ? "album" : "playlist"},
        {"title",album ? "Fixture Album" : "Fixture Playlist"},{"artist","Fixture"},{"playable",false}}})},
        {"next",album && next.empty() ? "/next/albums" : ""}};
}
nlohmann::json Backend::LibraryPlaylists(const std::string& next) {
    return {{"items",nlohmann::json::array({{{"id",next.empty() ? "l1" : "l2"},{"kind","library-playlist"},
        {"title","My Fixture Playlist"},{"artist","Library"},{"playable",false}}})},
        {"next",next.empty() ? "/next/library" : ""}};
}
nlohmann::json Backend::CollectionTracks(const std::string& kind, const std::string& id) {
    std::unique_lock lock(fixture::core.mutex);
    auto& core = fixture::core;
    ++core.collections;
    core.collectionEntered = true;
    core.lastKind = kind; core.lastCollection = id;
    core.wake.notify_all();
    core.wake.wait(lock, [&] { return !core.blockCollection || core.stopped; });
    if(core.stopped) throw std::runtime_error("Fake collection cancelled");
    nlohmann::json unavailable{{"id",""},{"kind","song"},{"title","Unavailable"},
        {"artist","Fixture"},{"playable",false},{"unavailableReason","Fixture unavailable song"}};
    if(id == "a2") return nlohmann::json::array({unavailable});
    auto track = [](const char* value) { return nlohmann::json{{"id",value},{"kind","song"},
        {"title",std::string("Track ") + value},{"artist","Fixture"},{"durationMs",180000},{"playable",true}}; };
    if(kind == "album") return nlohmann::json::array({track("31"),unavailable,track("32")});
    return nlohmann::json::array({track(kind == "library-playlist" ? "51" : "41")});
}
nlohmann::json Backend::Call(const std::string& method, const nlohmann::json& params) {
    std::unique_lock lock(fixture::core.mutex);
    auto& core = fixture::core;
    if(method == "state") {
        core.stateEntered = true;
        core.wake.notify_all();
        core.wake.wait(lock, [&] { return !core.blockState || core.stopped; });
        if(core.stopped) throw std::runtime_error("Fake request cancelled");
        return core.state;
    }
    if(method == "play") {
        ++core.plays;
        core.lastTrack = params.at("trackId").get<std::string>();
        core.state["status"] = "playing";
        core.state["position"] = 1000;
        core.state["duration"] = 180000;
    }
    else if(method == "pause") core.state["status"] = "paused";
    else if(method == "resume") core.state["status"] = "playing";
    else if(method == "volume") core.state["volume"] = params.at("percent");
    else if(method == "seek") core.state["position"] = params.at("position");
    else throw std::runtime_error("Unexpected fake method; setup/auth are forbidden");
    return true;
}
void Backend::Shutdown() noexcept {
    if(stopped_.exchange(true)) return;
    std::lock_guard lock(fixture::core.mutex);
    fixture::core.stopped = true;
    ++fixture::core.shutdowns;
    fixture::core.wake.notify_all();
}

namespace {
void Check(bool ok, const char* message) { if(!ok) throw std::runtime_error(message); }
int dispatchedResults = 0;
void Pump() {
    MSG message{};
    while(PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        if(message.message == WM_QUIT) continue;
        if(message.message == ResultMessage) ++dispatchedResults;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}
template<class Predicate> void Until(Predicate predicate, const char* message) {
    const auto deadline = GetTickCount64() + 3000;
    do {
        Pump();
        if(predicate()) return;
        Sleep(5);
    } while(GetTickCount64() < deadline);
    throw std::runtime_error(message);
}
template<class Read> auto ReadCore(Read read) {
    std::lock_guard lock(fixture::core.mutex);
    return read(fixture::core);
}
int Children(HWND window) {
    int count = 0;
    EnumChildWindows(window, [](HWND, LPARAM value) -> BOOL { ++*reinterpret_cast<int*>(value); return TRUE; },
        reinterpret_cast<LPARAM>(&count));
    return count;
}
bool HasText(HWND window, const std::wstring& text) {
    for(HWND child = GetWindow(window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
        if(Text(child) == text) return true;
    return false;
}
void StateResult(HWND window, const char* status, long long position = 60000) {
    auto result = std::make_unique<Result>();
    result->action = Action::Poll;
    result->state = {{"status",status},{"position",position},{"duration",180000},{"volume",37}};
    {
        std::lock_guard lock(fixture::core.mutex);
        fixture::core.state = result->state;
    }
    SendMessageW(window, ResultMessage, 0, reinterpret_cast<LPARAM>(result.release()));
}
void Command(HWND window, int id) { SendMessageW(window, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), 0); }
void MenuCommand(HWND window, UINT command) {
    fixture::desktop.menuCommand = command;
    SendMessageW(window, TrayMessage, 0, MAKELPARAM(WM_CONTEXTMENU, TrayIconId));
}
struct WindowCleanup {
    HWND window;
    ~WindowCleanup() {
        if(IsWindow(window)) {
            SendMessageW(window, WM_ENDSESSION, TRUE, 0);
            const auto deadline = GetTickCount64() + 3000;
            while(IsWindow(window) && GetTickCount64() < deadline) { Pump(); Sleep(5); }
        }
    }
};

void BrowseAndQueue(HWND window) {
    auto count = [&] { return ListView_GetItemCount(GetDlgItem(window, SongList)); };
    auto row = [&](int index) {
        wchar_t text[160]{};
        ListView_GetItemText(GetDlgItem(window, SongList), index, 0, text, 160);
        return std::wstring(text);
    };
    auto select = [&](int index) {
        ListView_SetItemState(GetDlgItem(window, SongList), -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_SetItemState(GetDlgItem(window, SongList), index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    };
    auto change = [&](int destination) {
        SendMessageW(GetDlgItem(window, ViewSelector), CB_SETCURSEL, destination, 0);
        SendMessageW(window, WM_COMMAND, MAKEWPARAM(ViewSelector, CBN_SELCHANGE), 0);
    };
    auto finish = [&](int before) {
        Until([&] { return dispatchedResults > before && IsWindowEnabled(GetDlgItem(window, ViewSelector)); }, "Browse/play request did not finish");
    };
    auto click = [&](int id) { int before = dispatchedResults; Command(window,id); finish(before); };
    auto activate = [&] {
        int before = dispatchedResults;
        const HWND list = GetDlgItem(window,SongList);
        Check((SendMessageW(list,WM_GETDLGCODE,VK_RETURN,0) & DLGC_WANTMESSAGE)!=0, "List must retain Enter under dialog keyboard routing");
        SendMessageW(list,WM_KEYDOWN,VK_RETURN,0);
        finish(before);
    };
    StateResult(window,"paused");
    change(1);
    SetWindowTextW(GetDlgItem(window, SearchText), L"album search");
    click(SearchButton);
    Check(count() == 1 && IsWindowEnabled(GetDlgItem(window, MoreButton)), "Album search must expose its next page");
    SetWindowTextW(GetDlgItem(window, SearchText), L"error");
    click(MoreButton);
    Check(count() == 2 && !IsWindowEnabled(GetDlgItem(window, MoreButton)), "Load more must append albums and stop at the final page");
    click(SearchButton);
    Check(count()==2 && HasText(window,L"Fixture catalog request failed"), "Failed search must preserve existing results and show the actual error");
    select(0); activate();
    Check(count() == 3 && row(1) == L"Unavailable", "Collection must retain unavailable songs in track order");
    Check(ReadCore([](auto& core) { return core.lastKind; }) == "album", "Album must use collection API");
    Check(HasText(window,L"Track 12 — Fixture"), "Browsing an album must not replace current playback");
    select(1);
    const int beforeUnavailable = ReadCore([](auto& core) { return core.plays; });
    NMLVKEYDOWN key{}; key.hdr.idFrom=SongList; key.hdr.code=LVN_KEYDOWN; key.wVKey=VK_RETURN;
    SendMessageW(window,WM_NOTIFY,SongList,reinterpret_cast<LPARAM>(&key));
    Check(ReadCore([](auto& core) { return core.plays; }) == beforeUnavailable && HasText(window,L"Fixture unavailable song"),
        "Unavailable selection must report a reason without touching playback");
    click(PlayAllButton);
    Check(ReadCore([](auto& core) { return core.lastTrack; }) == "31" && HasText(window,L"已开始播放，跳过 1 首不可用歌曲。"),
        "Play all must filter unavailable songs and report the skip count");
    change(4);
    Check(count()==2 && row(0).find(L"Track 31") != std::wstring::npos && row(1)==L"Track 32", "Queue must contain playable album songs only");
    select(1); activate();
    Check(ReadCore([](auto& core) { return core.lastTrack; }) == "32", "Queue Enter must jump directly to selected song");
    select(1); Command(window,RemoveQueueButton);
    Check(count()==2, "Current song must not be removable");
    select(0); Command(window,RemoveQueueButton);
    Check(count()==1 && row(0).find(L"Track 32") != std::wstring::npos, "Removing a previous song must preserve current identity");
    change(1);
    Check(count()==3, "Returning to album view must preserve the open collection");
    Command(window,BackButton);
    Check(count()==2 && ListView_GetNextItem(GetDlgItem(window,SongList),-1,LVNI_SELECTED)==0, "Back must restore search page and selection");
    select(1); activate();
    const int plays = ReadCore([](auto& core) { return core.plays; });
    Command(window,PlayAllButton);
    Check(ReadCore([](auto& core) { return core.plays; })==plays && HasText(window,L"此列表没有可播放的歌曲，原播放队列保持不变。"),
        "An unavailable collection must keep the old queue intact");
    change(4); Check(count()==1 && row(0).find(L"Track 32") != std::wstring::npos, "Unplayable collection must not clear the queue");
    change(0); select(0); Command(window,AddQueueButton);
    change(4); Check(count()==2 && row(1)==L"Track 21", "Adding a browsed song must append without replacing current playback");
    Command(window,ClearQueueButton);
    Check(count()==1, "Clear upcoming must keep only current/previous entries");

    change(2); SetWindowTextW(GetDlgItem(window,SearchText),L"playlist search"); click(SearchButton);
    select(0); activate();
    Check(ReadCore([](auto& core) { return core.lastKind; })=="playlist" && row(0)==L"Track 41", "Catalog playlists must open tracks");
    select(0); activate();
    Check(ReadCore([](auto& core) { return core.lastTrack; })=="41", "Selected playlist track must start the collection queue");
    StateResult(window,"paused");
    int before = dispatchedResults; change(3); finish(before);
    Check(count()==1, "My playlists must load explicitly on navigation");
    click(MoreButton); Check(count()==2, "My playlists pagination must append");
    {
        std::lock_guard lock(fixture::core.mutex);
        fixture::core.blockCollection=true; fixture::core.collectionEntered=false;
    }
    select(0);
    SendMessageW(window,WM_NOTIFY,SongList,reinterpret_cast<LPARAM>(&key));
    Until([&] { return ReadCore([](auto& core) { return core.collectionEntered; }); }, "Library collection must reach worker");
    SendMessageW(window,WM_CLOSE,0,0);
    before=dispatchedResults;
    {
        std::lock_guard lock(fixture::core.mutex);
        fixture::core.blockCollection=false; fixture::core.wake.notify_all();
    }
    Until([&] { return dispatchedResults>before; }, "Background collection completion was lost");
    Check(Children(window)==0, "Collection response in background must not recreate controls");
    SendMessageW(window,RestoreMessage,0,0);
    Check(SendMessageW(GetDlgItem(window,ViewSelector),CB_GETCURSEL,0,0)==3 && count()==1 && row(0)==L"Track 51",
        "Restore must reconstruct library collection view and data");
    select(0); SendMessageW(window,WM_CLOSE,0,0); SendMessageW(window,RestoreMessage,0,0);
    Check(ListView_GetNextItem(GetDlgItem(window,SongList),-1,LVNI_SELECTED)==0 && count()==1,
        "Background restore must preserve collection selection");
    Command(window,BackButton); Check(count()==2, "Library collection Back must retain all loaded playlist pages");
    change(4); Check(count()==1 && row(0).find(L"Track 41")!=std::wstring::npos, "Library browsing must preserve the playlist playback queue");
}

void Exercise() {
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    Check(InitCommonControlsEx(&controls) != FALSE, "Initialize common controls");
    PlayerWindow player;
    Check(player.Create(GetModuleHandleW(nullptr)), "Create isolated hidden window");
    const HWND window = player.window;
    WindowCleanup cleanup{window};
    Until([&] { return IsWindowEnabled(GetDlgItem(window, SearchText)) != FALSE; }, "Initialization did not finish");
    const auto worker = player.worker.get_id();
    const int childCount = Children(window);
    Check(childCount >= 15 && !IsWindowVisible(window), "UI fixture must have controls but remain invisible");
    Check(fixture::desktop.interval == 0, "Idle must not poll");
    SetWindowTextW(GetDlgItem(window, SearchText), L"first search");
    Command(window, SearchButton);
    Until([&] { return ListView_GetItemCount(GetDlgItem(window, SongList)) == 2; }, "Search results were not rendered");
    ListView_SetItemState(GetDlgItem(window, SongList), 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    Command(window, PlayButton);
    Until([&] { return fixture::desktop.interval == 1000; }, "Foreground playing must poll every second");
    const DWORD foregroundGdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD foregroundUser = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    SendMessageW(window, WM_CLOSE, 0, 0);
    Check(IsWindow(window) && Children(window) == 0, "Closing must release controls but retain the message window");
    const DWORD backgroundGdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD backgroundUser = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    Check(foregroundGdi >= 2 && backgroundGdi <= foregroundGdi - 2,
        "Backgrounding must release fonts and control drawing resources");
    Check(fixture::desktop.icon && fixture::desktop.interval == 5000, "Background playing must retain tray and use five-second polling");
    Check(ReadCore([](auto& core) { return core.shutdowns; }) == 0, "Backgrounding must not stop the backend");
    SendMessageW(window, WM_CLOSE, 0, 0); // Repeated close must not erase preserved UI data.
    const int beforeRestore = dispatchedResults;
    SendMessageW(window, RestoreMessage, 0, 0);
    Until([&] { return dispatchedResults > beforeRestore; }, "Restore must refresh playing state");
    Check(Children(window) == childCount && Text(GetDlgItem(window, SearchText)) == L"first search", "Restore must reconstruct controls and preserve query");
    Check(ListView_GetNextItem(GetDlgItem(window, SongList), -1, LVNI_SELECTED) == 0, "Restore must preserve selected song");
    Check(player.worker.get_id() == worker && ReadCore([](auto& core) { return core.availability; }) == 1,
        "Restore must not restart the worker or initialize the backend again");

    SendMessageW(window, WM_SIZE, SIZE_MINIMIZED, 0);
    StateResult(window, "playing", 175001);
    Check(fixture::desktop.interval == 1000, "Near-end playback must poll every second");
    StateResult(window, "buffering");
    Check(fixture::desktop.interval == 1000, "Buffering must poll every second");
    for(const auto state : {"paused", "idle", "error"}) {
        StateResult(window, state);
        Check(fixture::desktop.interval == 0, "Paused, idle and error states must stop polling");
    }
    StateResult(window, "ended", 180000);
    Until([&] { return ReadCore([](auto& core) { return core.plays; }) == 2 && fixture::desktop.interval == 5000; },
        "Hidden end-of-track must advance the retained queue");
    Check(ReadCore([](auto& core) { return core.lastTrack; }) == "12" && Children(window) == 0,
        "Hidden result handling must retain queue identity without recreating controls");
    MenuCommand(window, TrayToggle);
    Until([&] { return fixture::desktop.interval == 0; }, "Tray pause did not reach worker");
    MenuCommand(window, TrayToggle);
    Until([&] { return fixture::desktop.interval == 5000; }, "Tray resume did not reach worker");

    const int beforeSearchRestore = dispatchedResults;
    SendMessageW(window, RestoreMessage, 0, 0);
    Until([&] { return dispatchedResults > beforeSearchRestore; }, "Restore before delayed search did not finish");
    {
        std::lock_guard lock(fixture::core.mutex);
        fixture::core.blockSearch = true;
        fixture::core.searchEntered = false;
    }
    SetWindowTextW(GetDlgItem(window, SearchText), L"updated search");
    Command(window, SearchButton);
    Until([&] { return ReadCore([](auto& core) { return core.searchEntered; }); }, "Delayed search did not reach worker");
    SendMessageW(window, WM_CLOSE, 0, 0);
    const int beforeResult = dispatchedResults;
    {
        std::lock_guard lock(fixture::core.mutex);
        fixture::core.blockSearch = false;
        fixture::core.wake.notify_all();
    }
    Until([&] { return dispatchedResults > beforeResult; }, "Hidden search result was lost");
    Check(Children(window) == 0, "Hidden search result must not recreate UI");
    StateResult(window, "paused");
    SendMessageW(window, RestoreMessage, 0, 0);
    Check(Text(GetDlgItem(window, SearchText)) == L"updated search", "Hidden search must retain query");
    wchar_t title[80]{};
    ListView_GetItemText(GetDlgItem(window, SongList), 0, 0, title, 80);
    Check(std::wstring(title) == L"Track 21", "Hidden search must update results");
    Check(HasText(window, L"Track 12 — Fixture"), "New search must not replace playback queue");
    Check(SendMessageW(GetDlgItem(window, SeekSlider), TBM_GETPOS, 0, 0) == 333 &&
        SendMessageW(GetDlgItem(window, VolumeSlider), TBM_GETPOS, 0, 0) == 37, "Restore must render saved position and volume");

    BrowseAndQueue(window);
    // Warm common-control caches once, then require no per-cycle GDI/USER growth.
    SendMessageW(window, WM_CLOSE, 0, 0);
    SendMessageW(window, RestoreMessage, 0, 0);
    Pump();
    const DWORD gdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    const DWORD user = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    for(int i = 0; i < 20; ++i) {
        SendMessageW(window, WM_CLOSE, 0, 0);
        Check(Children(window) == 0, "Repeated backgrounding must release all controls");
        SendMessageW(window, RestoreMessage, 0, 0);
        Pump();
        Check(Children(window) == childCount, "Restore must not duplicate controls");
    }
    Check(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) <= gdi + 2, "Repeated restore leaked GDI resources");
    Check(GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS) <= user + 2, "Repeated restore leaked USER resources");
    std::cout << "Isolated resource counts: controls-present GDI=" << foregroundGdi << " USER=" << foregroundUser
        << "; background GDI=" << backgroundGdi << " USER=" << backgroundUser
        << "; restored baseline GDI=" << gdi << " USER=" << user
        << "; after 20 cycles GDI=" << GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS)
        << " USER=" << GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS) << '\n';
    Check(player.worker.get_id() == worker && ReadCore([](auto& core) { return core.availability; }) == 1,
        "Repeated restore must retain the single worker");

    fixture::desktop.failAdd = true;
    SendMessageW(window, WM_CLOSE, 0, 0);
    Check(Children(window) == childCount && !fixture::desktop.icon, "Failed tray creation must retain recoverable UI");
    fixture::desktop.failAdd = false;
    fixture::desktop.failVersion = true;
    SendMessageW(window, WM_CLOSE, 0, 0);
    Check(Children(window) == childCount && !fixture::desktop.icon, "Failed tray version must remove partial icon and retain UI");
    fixture::desktop.failVersion = false;
    SendMessageW(window, WM_CLOSE, 0, 0);
    const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    const int adds = fixture::desktop.adds;
    fixture::desktop.icon = false; // Explorer lost all icons.
    SendMessageW(window, taskbarCreated, 0, 0);
    Check(fixture::desktop.icon && fixture::desktop.adds == adds + 1 && Children(window) == 0,
        "Explorer restart must recreate the icon while retaining background mode");
    fixture::desktop.icon = false;
    fixture::desktop.failAdd = true;
    SendMessageW(window, taskbarCreated, 0, 0);
    Check(Children(window) == childCount && !fixture::desktop.icon, "Failed Explorer recovery must restore the UI");
    fixture::desktop.failAdd = false;
    Check(SendMessageW(window, WM_QUERYENDSESSION, 0, 0) == TRUE, "Shutdown negotiation must be accepted");
    SendMessageW(window, WM_ENDSESSION, FALSE, 0);
    Check(ReadCore([](auto& core) { return core.shutdowns; }) == 0, "Cancelled Windows shutdown must not stop playback");

    StateResult(window, "playing");
    SendMessageW(window, WM_CLOSE, 0, 0);
    {
        std::lock_guard lock(fixture::core.mutex);
        fixture::core.blockState = true;
        fixture::core.stateEntered = false;
    }
    SendMessageW(window, WM_TIMER, PlaybackTimer, 0);
    Until([&] { return ReadCore([](auto& core) { return core.stateEntered; }); }, "Pending poll did not reach fake backend");
    MenuCommand(window, TrayExit);
    Until([&] { return !IsWindow(window); }, "True exit must cancel pending work and destroy the window");
    if(player.worker.joinable()) player.worker.join();
    Check(ReadCore([](auto& core) { return core.shutdowns; }) == 1, "True exit must shut down the backend once");
    Check(!fixture::desktop.icon && fixture::desktop.interval == 0 && fixture::desktop.dialogs == 0,
        "Exit must remove tray/timer without displaying dialogs");
}

void EndedDuringSearch() {
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    Check(InitCommonControlsEx(&controls) != FALSE, "Initialize common controls");
    PlayerWindow player;
    Check(player.Create(GetModuleHandleW(nullptr)), "Create isolated hidden window");
    const HWND window = player.window;
    WindowCleanup cleanup{window};
    Until([&] { return IsWindowEnabled(GetDlgItem(window, SearchText)) != FALSE; }, "Initialization did not finish");
    SetWindowTextW(GetDlgItem(window, SearchText), L"first search");
    Command(window, SearchButton);
    Until([&] { return ListView_GetItemCount(GetDlgItem(window, SongList)) == 2; }, "Search results were not rendered");
    ListView_SetItemState(GetDlgItem(window, SongList), 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    Command(window, PlayButton);
    Until([&] { return fixture::desktop.interval == 1000; }, "First song did not start");
    {
        std::lock_guard lock(fixture::core.mutex);
        fixture::core.blockSearch = true;
        fixture::core.searchEntered = false;
    }
    SetWindowTextW(GetDlgItem(window, SearchText), L"updated search");
    Command(window, SearchButton);
    Until([&] { return ReadCore([](auto& core) { return core.searchEntered; }); }, "Search did not enter fake backend");
    SendMessageW(window, WM_CLOSE, 0, 0);
    // A poll already in the UI queue may report completion while another
    // command is pending. That command's eventual result must resume the queue.
    StateResult(window, "ended", 180000);
    Check(fixture::desktop.interval == 0 && ReadCore([](auto& core) { return core.plays; }) == 1,
        "Completion must not race a command already in progress");
    {
        std::lock_guard lock(fixture::core.mutex);
        fixture::core.blockSearch = false;
        fixture::core.wake.notify_all();
    }
    Until([&] { return ReadCore([](auto& core) { return core.plays; }) == 2 && fixture::desktop.interval == 5000; },
        "Queue must advance after an in-flight search completes on an ended song");
    Check(ReadCore([](auto& core) { return core.lastTrack; }) == "12" && Children(window) == 0,
        "Background queue must retain original songs after concurrent search");
    MenuCommand(window, TrayExit);
    Until([&] { return !IsWindow(window); }, "True exit did not finish");
}
}

int main(int argc, char** argv) {
    try {
        if(argc == 2 && std::string(argv[1]) == "ended_busy") EndedDuringSearch();
        else Exercise();
        std::cout << "Isolated UI lifecycle passed\n";
        return 0;
    }
    catch(const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
