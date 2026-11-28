#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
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
#include "backend.h"

#pragma comment(lib, "comctl32.lib")

namespace {
using nlohmann::json;
constexpr UINT ResultMessage = WM_APP + 1;
constexpr UINT StoppedMessage = WM_APP + 2;
constexpr UINT TrayMessage = WM_APP + 3;
constexpr UINT RestoreMessage = WM_APP + 4;
constexpr UINT_PTR PlaybackTimer = 1;
constexpr UINT TrayIconId = 1;
constexpr UINT SystemExit = 0x1010;
enum TrayCommand { TrayRestore = 300, TrayToggle, TrayPrevious, TrayNext, TrayExit };
enum ControlId { SearchText = 100, SearchButton, SongList, PreviousButton,
    PlayButton, NextButton, VolumeSlider, SeekSlider, AccountButton, SetupButton,
    ViewSelector, BackButton, PlayAllButton, MoreButton, AddQueueButton, RemoveQueueButton, ClearQueueButton };
enum class Action { Initialize, Search, Library, Collection, Play, Toggle, Seek, Volume, Poll, Setup, Account };

std::wstring Wide(const std::string& value) {
    if (value.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (!count) return L"无法显示文字";
    std::wstring result(count, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(), count);
    return result;
}
std::wstring Clock(long long milliseconds) {
    const auto seconds = std::max(0LL, milliseconds) / 1000;
    const auto minutes = seconds / 60;
    const auto remainder = seconds % 60;
    return std::to_wstring(minutes) + L":" + (remainder < 10 ? L"0" : L"") + std::to_wstring(remainder);
}
std::wstring Text(HWND control) {
    std::wstring value(GetWindowTextLengthW(control) + 1, L'\0');
    const auto length = GetWindowTextW(control, value.data(), static_cast<int>(value.size()));
    value.resize(length);
    const auto first = value.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return {};
    return value.substr(first, value.find_last_not_of(L" \t\r\n") - first + 1);
}
struct Song {
    std::string id;
    std::wstring title, artist;
    long long duration = 0;
    std::string kind = "song";
    bool playable = true;
    std::wstring unavailableReason;
};
struct BrowsePage {
    std::vector<Song> items;
    std::wstring input, term, title;
    std::string next;
    int selected = -1;
    bool loaded = false;
};
struct Job {
    Action action;
    std::wstring term;
    json params = json::object();
    std::string method;
    int songIndex = -1;
    bool replaceQueue = false;
    int view = 0, skipped = 0;
    bool append = false;
    std::wstring title;
};
struct Result {
    Action action;
    json data;
    json state;
    std::wstring error;
    int songIndex = -1;
    bool replaceQueue = false;
    int view = 0, skipped = 0;
    bool append = false;
    std::wstring term, title;
};

class PlayerWindow {
public:
    HWND window = nullptr;
    Backend backend;
    std::thread worker;

    bool Create(HINSTANCE instance) {
        dpi = GetDpiForSystem();
        WNDCLASSEXW cls{ sizeof(cls) };
        cls.hInstance = instance;
        cls.lpfnWndProc = WindowProcedure;
        cls.lpszClassName = L"QuietMusicNativeWindow";
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        cls.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        if (!RegisterClassExW(&cls)) return false;
        window = CreateWindowExW(0, cls.lpszClassName, L"QuietMusic · 原生实验版",
            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
            Scale(800), Scale(580), nullptr, nullptr, instance, this);
        return window != nullptr;
    }
    ~PlayerWindow() {
        RemoveTray();
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        backend.Shutdown();
        available.notify_one();
        if (worker.joinable()) worker.join();
        if (font) DeleteObject(font);
        if (headingFont) DeleteObject(headingFont);
    }

private:
    HWND heading = nullptr, search = nullptr, searchButton = nullptr, list = nullptr;
    HWND previous = nullptr, play = nullptr, next = nullptr, volume = nullptr;
    HWND seek = nullptr, timeLabel = nullptr, nowPlaying = nullptr, status = nullptr;
    HWND account = nullptr, setup = nullptr, volumeLabel = nullptr;
    HWND viewSelector = nullptr, viewTitle = nullptr, backButton = nullptr, playAll = nullptr;
    HWND more = nullptr, addQueue = nullptr, removeQueue = nullptr, clearQueue = nullptr;
    HFONT font = nullptr, headingFont = nullptr;
    UINT dpi = 96;
    std::mutex mutex;
    std::condition_variable available;
    std::deque<Job> jobs;
    bool stopping = false;
    bool closing = false, busy = false, pollPending = false, draggingSeek = false, draggingVolume = false;
    bool authConsent = false, setupConsent = false, playbackTimerRunning = false;
    bool background = false, trayPresent = false, trayNoticeShown = false;
    UINT timerInterval = 0;
    UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    std::wstring statusText, trayTip;
    std::array<BrowsePage, 4> pages, collections;
    std::array<bool, 4> collectionOpen{};
    int view = 0, queueSelection = -1;
    std::vector<Song> queue, pendingQueue;
    int currentIndex = -1;
    std::string playbackStatus = "idle";
    long long position = 0, duration = 0;
    int volumePercent = 50;

    BrowsePage& Page() { return collectionOpen[view] ? collections[view] : pages[view]; }
    const std::vector<Song>& Items() { return view == 4 ? queue : Page().items; }
    int& Selection() { return view == 4 ? queueSelection : Page().selected; }
    bool IsCollection() const { return view < 4 && collectionOpen[view]; }
    bool CanPlay(const Song& song) const { return song.kind == "song" && song.playable && !song.id.empty(); }
    void SaveView() {
        if (list) Selection() = ListView_GetNextItem(list, -1, LVNI_SELECTED);
        if (view < 3 && search) pages[view].input = Text(search);
    }

    int Scale(int value) const { return MulDiv(value, dpi, 96); }
    void SetStatus(const std::wstring& value) {
        statusText = value;
        if (status) SetWindowTextW(status, value.c_str());
    }
    HWND Control(const wchar_t* cls, const wchar_t* text, DWORD style, int id) {
        HWND control = CreateWindowExW(lstrcmpW(cls, WC_EDITW) == 0 ? WS_EX_CLIENTEDGE : 0, cls, text,
            WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        return control;
    }
    void Fonts() {
        if (font) DeleteObject(font);
        if (headingFont) DeleteObject(headingFont);
        font = CreateFontW(-Scale(15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH, L"Segoe UI");
        headingFont = CreateFontW(-Scale(21), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH, L"Segoe UI");
        for (HWND child = GetWindow(window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(child == heading ? headingFont : font), TRUE);
    }
    void Initialize() {
        dpi = GetDpiForWindow(window);
        if (HMENU systemMenu = GetSystemMenu(window, FALSE)) {
            AppendMenuW(systemMenu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(systemMenu, MF_STRING, SystemExit, L"退出（停止播放）(&Q)");
        }
        CreateControls();
        worker = std::thread([this] { Work(); });
        Submit({ Action::Initialize }, L"正在检查播放核心…");
    }
    void CreateControls() {
        Fonts();
        heading = Control(WC_STATICW, L"QuietMusic", SS_LEFT, -1);
        SendMessageW(heading, WM_SETFONT, reinterpret_cast<WPARAM>(headingFont), TRUE);
        setup = Control(WC_BUTTONW, L"准备播放核心", WS_TABSTOP | BS_PUSHBUTTON, SetupButton);
        account = Control(WC_BUTTONW, L"连接账户", WS_TABSTOP | BS_PUSHBUTTON, AccountButton);
        viewSelector = Control(WC_COMBOBOXW, L"浏览类型", WS_TABSTOP | CBS_DROPDOWNLIST, ViewSelector);
        for (const auto* name : { L"歌曲", L"专辑", L"歌单", L"我的歌单", L"播放队列" })
            SendMessageW(viewSelector, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
        search = Control(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, SearchText);
        SendMessageW(search, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"输入歌曲或歌手，按 Enter 搜索"));
        SendMessageW(search, EM_SETLIMITTEXT, 200, 0);
        SetWindowSubclass(search, SearchProcedure, 1, reinterpret_cast<DWORD_PTR>(this));
        searchButton = Control(WC_BUTTONW, L"搜索", WS_TABSTOP | BS_PUSHBUTTON, SearchButton);
        viewTitle = Control(WC_STATICW, L"", SS_LEFT | SS_ENDELLIPSIS, -1);
        backButton = Control(WC_BUTTONW, L"返回", WS_TABSTOP, BackButton);
        playAll = Control(WC_BUTTONW, L"全部播放", WS_TABSTOP, PlayAllButton);
        more = Control(WC_BUTTONW, L"加载更多", WS_TABSTOP, MoreButton);
        addQueue = Control(WC_BUTTONW, L"加入所选", WS_TABSTOP, AddQueueButton);
        removeQueue = Control(WC_BUTTONW, L"移出所选", WS_TABSTOP, RemoveQueueButton);
        clearQueue = Control(WC_BUTTONW, L"清空待播", WS_TABSTOP, ClearQueueButton);
        list = Control(WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS, SongList);
        SetWindowSubclass(list, ListProcedure, 2, reinterpret_cast<DWORD_PTR>(this));
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        const wchar_t* names[] = { L"名称", L"歌手 / 创建者", L"时长 / 状态" };
        for (int column = 0; column < 3; ++column) {
            LVCOLUMNW value{};
            value.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
            value.pszText = const_cast<wchar_t*>(names[column]);
            value.cx = Scale(100);
            value.fmt = column == 2 ? LVCFMT_RIGHT : LVCFMT_LEFT;
            ListView_InsertColumn(list, column, &value);
        }
        nowPlaying = Control(WC_STATICW, L"双击歌曲播放，双击专辑或歌单查看曲目", SS_LEFT | SS_ENDELLIPSIS, -1);
        seek = Control(TRACKBAR_CLASSW, L"播放进度", WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, SeekSlider);
        SendMessageW(seek, TBM_SETRANGE, TRUE, MAKELPARAM(0, 1000));
        timeLabel = Control(WC_STATICW, L"0:00 / 0:00", SS_RIGHT, -1);
        previous = Control(WC_BUTTONW, L"上一首", WS_TABSTOP, PreviousButton);
        play = Control(WC_BUTTONW, L"播放", WS_TABSTOP, PlayButton);
        next = Control(WC_BUTTONW, L"下一首", WS_TABSTOP, NextButton);
        volumeLabel = Control(WC_STATICW, L"音量", SS_RIGHT, -1);
        volume = Control(TRACKBAR_CLASSW, L"音量", WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, VolumeSlider);
        SendMessageW(volume, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
        SendMessageW(volume, TBM_SETPOS, TRUE, volumePercent);
        status = Control(WC_STATICW, L"正在检查播放核心…", SS_LEFT | SS_ENDELLIPSIS, -1);
        ConfigureView();
        Layout();
    }
    void ReleaseControls() {
        SaveView();
        draggingSeek = draggingVolume = false;
        while (HWND child = GetWindow(window, GW_CHILD)) DestroyWindow(child);
        heading = search = searchButton = list = previous = play = next = volume = nullptr;
        seek = timeLabel = nowPlaying = status = account = setup = volumeLabel = nullptr;
        viewSelector = viewTitle = backButton = playAll = more = addQueue = removeQueue = clearQueue = nullptr;
        if (font) { DeleteObject(font); font = nullptr; }
        if (headingFont) { DeleteObject(headingFont); headingFont = nullptr; }
    }
    NOTIFYICONDATAW TrayData() const {
        NOTIFYICONDATAW data{ sizeof(data) };
        data.hWnd = window;
        data.uID = TrayIconId;
        return data;
    }
    bool AddTray() {
        if (trayPresent) return true;
        auto data = TrayData();
        data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
        data.uCallbackMessage = TrayMessage;
        data.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        wcscpy_s(data.szTip, L"QuietMusic · 后台播放");
        if (!Shell_NotifyIconW(NIM_ADD, &data)) return false;
        data.uVersion = NOTIFYICON_VERSION_4;
        if (!Shell_NotifyIconW(NIM_SETVERSION, &data)) {
            Shell_NotifyIconW(NIM_DELETE, &data);
            return false;
        }
        trayPresent = true;
        trayTip.clear();
        UpdateTray();
        return true;
    }
    void RemoveTray() {
        if (!trayPresent) return;
        auto data = TrayData();
        Shell_NotifyIconW(NIM_DELETE, &data);
        trayPresent = false;
        trayTip.clear();
    }
    void UpdateTray() {
        if (!trayPresent) return;
        std::wstring tip = L"QuietMusic · ";
        tip += playbackStatus == "playing" ? L"正在播放" : playbackStatus == "paused" ? L"已暂停" :
            playbackStatus == "buffering" ? L"正在缓冲" : playbackStatus == "error" ? L"播放失败" : L"后台运行";
        if (currentIndex >= 0 && currentIndex < static_cast<int>(queue.size())) tip += L" · " + queue[currentIndex].title;
        tip.resize(std::min<size_t>(tip.size(), 127));
        if (tip == trayTip) return;
        auto data = TrayData();
        data.uFlags = NIF_TIP | NIF_SHOWTIP;
        wcscpy_s(data.szTip, tip.c_str());
        if (Shell_NotifyIconW(NIM_MODIFY, &data)) trayTip = std::move(tip);
    }
    void Background() {
        if (closing || background) return;
        if (!AddTray()) {
            ShowWindow(window, SW_RESTORE);
            SetStatus(L"系统托盘暂不可用，已保留窗口。按 Alt+F4 可重试；系统菜单可退出程序。");
            return;
        }
        background = true;
        ShowWindow(window, SW_HIDE);
        ReleaseControls();
        UpdateTimer();
        if (!trayNoticeShown) {
            auto data = TrayData();
            data.uFlags = NIF_INFO;
            data.dwInfoFlags = NIIF_INFO;
            wcscpy_s(data.szInfoTitle, L"QuietMusic 已转入后台");
            wcscpy_s(data.szInfo, L"音乐会继续播放。点击托盘图标恢复窗口，右键可暂停、切歌或退出。");
            Shell_NotifyIconW(NIM_MODIFY, &data);
            trayNoticeShown = true;
        }
    }
    void Restore() {
        if (closing) return;
        if (background) {
            background = false;
            CreateControls();
            RenderSongs();
            RenderState();
            SetStatus(statusText);
            EnableControls();
        }
        ShowWindow(window, SW_RESTORE);
        RemoveTray();
        SetForegroundWindow(window);
        UpdateTimer();
        if (!busy && !pollPending && (playbackStatus == "playing" || playbackStatus == "buffering")) Submit({ Action::Poll });
    }
    void TrayMenu() {
        if (closing) return;
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        AppendMenuW(menu, MF_STRING, TrayRestore, L"显示窗口");
        const UINT enabled = busy ? MF_GRAYED : MF_ENABLED;
        AppendMenuW(menu, MF_STRING | enabled | (currentIndex < 0 ? MF_GRAYED : MF_ENABLED), TrayToggle,
            playbackStatus == "playing" || playbackStatus == "buffering" ? L"暂停" : L"播放");
        AppendMenuW(menu, MF_STRING | enabled | (currentIndex <= 0 ? MF_GRAYED : MF_ENABLED), TrayPrevious, L"上一首");
        AppendMenuW(menu, MF_STRING | enabled | (currentIndex < 0 || currentIndex + 1 >= static_cast<int>(queue.size()) ? MF_GRAYED : MF_ENABLED), TrayNext, L"下一首");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, TrayExit, L"退出（停止播放）");
        POINT point{};
        GetCursorPos(&point);
        SetForegroundWindow(window);
        const UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
            point.x, point.y, 0, window, nullptr);
        DestroyMenu(menu);
        PostMessageW(window, WM_NULL, 0, 0);
        switch (command) {
        case TrayRestore: Restore(); break;
        case TrayToggle: TogglePlayback(); break;
        case TrayPrevious: PlayAt(currentIndex - 1); break;
        case TrayNext: PlayAt(currentIndex + 1); break;
        case TrayExit: Close(); break;
        default: { auto data = TrayData(); Shell_NotifyIconW(NIM_SETFOCUS, &data); break; }
        }
    }
    void Layout() {
        if (!status) return;
        RECT rect{};
        GetClientRect(window, &rect);
        const int width = rect.right, height = rect.bottom;
        const int margin = Scale(16), gap = Scale(8);
        auto move = [](HWND child, int x, int y, int w, int h) {
            MoveWindow(child, x, y, std::max(1, w), std::max(1, h), TRUE);
        };
        move(heading, margin, Scale(16), Scale(210), Scale(30));
        move(setup, width - margin - Scale(248), Scale(14), Scale(140), Scale(30));
        move(account, width - margin - Scale(100), Scale(14), Scale(100), Scale(30));
        move(viewSelector, margin, Scale(58), Scale(130), Scale(220));
        move(search, margin + Scale(138), Scale(58), width - 2 * margin - gap - Scale(218), Scale(31));
        move(searchButton, width - margin - Scale(80), Scale(58), Scale(80), Scale(31));
        move(viewTitle, margin, Scale(101), width - 2 * margin, Scale(24));
        int actionX = margin;
        auto action = [&](HWND control, bool visible, int w) {
            ShowWindow(control, visible ? SW_SHOWNA : SW_HIDE);
            if (visible) { move(control, actionX, Scale(130), Scale(w), Scale(30)); actionX += Scale(w + 8); }
        };
        action(backButton, IsCollection(), 65);
        action(playAll, view == 0 || view == 4 || IsCollection(), 92);
        action(addQueue, view != 4 && (view == 0 || IsCollection()), 92);
        action(more, view < 4 && !IsCollection(), 92);
        action(removeQueue, view == 4, 92);
        action(clearQueue, view == 4, 92);
        const int listBottom = height - Scale(146);
        move(list, margin, Scale(171), width - 2 * margin, listBottom - Scale(171));
        const int columnWidth = width - 2 * margin - Scale(26);
        ListView_SetColumnWidth(list, 0, columnWidth * 50 / 100);
        ListView_SetColumnWidth(list, 1, columnWidth * 35 / 100);
        ListView_SetColumnWidth(list, 2, columnWidth - columnWidth * 50 / 100 - columnWidth * 35 / 100);
        move(nowPlaying, margin, listBottom + Scale(10), width - 2 * margin, Scale(23));
        move(seek, margin - Scale(3), listBottom + Scale(37), width - 2 * margin - Scale(125), Scale(25));
        move(timeLabel, width - margin - Scale(123), listBottom + Scale(40), Scale(123), Scale(23));
        move(previous, margin, height - Scale(73), Scale(82), Scale(32));
        move(play, margin + Scale(90), height - Scale(73), Scale(82), Scale(32));
        move(next, margin + Scale(180), height - Scale(73), Scale(82), Scale(32));
        move(volumeLabel, width - margin - Scale(210), height - Scale(66), Scale(42), Scale(23));
        move(volume, width - margin - Scale(160), height - Scale(70), Scale(164), Scale(27));
        move(status, margin, height - Scale(27), width - 2 * margin, Scale(23));
    }
    void EnableControls() {
        if (!status) return;
        const bool enabled = !busy && !closing;
        EnableWindow(viewSelector, enabled);
        EnableWindow(search, enabled && view < 3);
        EnableWindow(searchButton, enabled && (view == 3 || (view < 3 && !Text(search).empty())));
        const bool playable = std::any_of(Items().begin(), Items().end(), [this](const auto& song) { return CanPlay(song); });
        const int selected = list ? ListView_GetNextItem(list, -1, LVNI_SELECTED) : Selection();
        const bool hasSelected = selected >= 0 && selected < static_cast<int>(Items().size());
        EnableWindow(backButton, enabled && IsCollection());
        EnableWindow(playAll, enabled && playable);
        EnableWindow(addQueue, enabled && view != 4 && hasSelected && CanPlay(Items()[selected]));
        EnableWindow(more, enabled && view < 4 && !IsCollection() && !pages[view].next.empty());
        EnableWindow(removeQueue, enabled && view == 4 && hasSelected && selected != currentIndex);
        EnableWindow(clearQueue, enabled && !queue.empty() && currentIndex + 1 < static_cast<int>(queue.size()));
        EnableWindow(list, enabled);
        EnableWindow(account, enabled);
        EnableWindow(setup, enabled);
        EnableWindow(play, enabled && (playable || currentIndex >= 0));
        EnableWindow(previous, enabled && currentIndex > 0);
        EnableWindow(next, enabled && currentIndex >= 0 && currentIndex + 1 < static_cast<int>(queue.size()));
        EnableWindow(volume, enabled);
        EnableWindow(seek, enabled && duration > 0 && (playbackStatus == "playing" || playbackStatus == "paused"));
        SetWindowTextW(play, playbackStatus == "playing" || playbackStatus == "buffering" ? L"暂停" : L"播放");
    }
    void UpdateTimer() {
        const bool needed = !closing && (playbackStatus == "playing" || playbackStatus == "buffering");
        const UINT interval = background && playbackStatus == "playing" && duration - position > 5000 ? 5000 : 1000;
        if (needed && (!playbackTimerRunning || timerInterval != interval)) {
            playbackTimerRunning = SetTimer(window, PlaybackTimer, interval, nullptr) != 0;
            timerInterval = playbackTimerRunning ? interval : 0;
        }
        else if (!needed && playbackTimerRunning) {
            KillTimer(window, PlaybackTimer);
            playbackTimerRunning = false;
            timerInterval = 0;
        }
    }
    void Submit(Job job, const std::wstring& message = {}) {
        if (closing) return;
        if (job.action == Action::Poll) pollPending = true;
        else {
            if (busy) return;
            busy = true;
            if (!message.empty()) SetStatus(message);
            EnableControls();
        }
        {
            std::lock_guard lock(mutex);
            jobs.push_back(std::move(job));
        }
        available.notify_one();
    }
    void Work() {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex);
                available.wait(lock, [this] { return stopping || !jobs.empty(); });
                if (stopping) break;
                job = std::move(jobs.front());
                jobs.pop_front();
            }
            auto result = std::make_unique<Result>();
            result->action = job.action;
            result->songIndex = job.songIndex;
            result->replaceQueue = job.replaceQueue;
            result->view = job.view;
            result->append = job.append;
            result->term = job.term;
            result->title = job.title;
            result->skipped = job.skipped;
            try {
                if (job.action == Action::Initialize) {
                    result->data = backend.CheckAvailability();
                    result->state = { { "status", "idle" }, { "position", 0 }, { "duration", 0 }, { "volume", 50 } };
                }
                else {
                backend.Start();
                switch (job.action) {
                case Action::Search: result->data = backend.SearchCatalog(job.term, job.params.at("type"), job.params.value("next", "")); break;
                case Action::Library: result->data = backend.LibraryPlaylists(job.params.value("next", "")); break;
                case Action::Collection: result->data = backend.CollectionTracks(job.params.at("kind"), job.params.at("id")); break;
                case Action::Setup: result->data = backend.Call("setup"); break;
                case Action::Account: result->data = backend.Call("auth"); break;
                case Action::Play: result->data = backend.Call("play", job.params); break;
                case Action::Toggle: result->data = backend.Call(job.method); break;
                case Action::Seek: result->data = backend.Call("seek", job.params); break;
                case Action::Volume: result->data = backend.Call("volume", job.params); break;
                default: break;
                }
                // Commands get one fresh state. Idle/paused never cause periodic backend work.
                result->state = backend.Call("state");
                }
            }
            catch (const std::exception& error) { result->error = Wide(error.what()); }
            catch (...) { result->error = L"播放操作失败，请重试。"; }
            if (PostMessageW(window, ResultMessage, 0, reinterpret_cast<LPARAM>(result.get()))) result.release();
        }
        PostMessageW(window, StoppedMessage, 0, 0);
    }
    void ConfigureView() {
        if (!viewSelector) return;
        SendMessageW(viewSelector, CB_SETCURSEL, view, 0);
        SetWindowTextW(search, view < 3 ? pages[view].input.c_str() : L"");
        SetWindowTextW(searchButton, view == 3 ? L"刷新" : L"搜索");
        const wchar_t* hints[] = { L"输入歌曲或歌手，按 Enter 搜索", L"输入专辑或歌手，按 Enter 搜索", L"输入歌单名称，按 Enter 搜索" };
        SendMessageW(search, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(view < 3 ? hints[view] : L""));
        UpdateViewTitle();
    }
    void UpdateViewTitle() {
        if (!viewTitle) return;
        const wchar_t* names[] = { L"歌曲", L"专辑", L"歌单", L"我的歌单", L"播放队列" };
        std::wstring title = names[view];
        if (IsCollection()) title = Page().title;
        else if (view < 3 && !pages[view].term.empty()) title += L" · " + pages[view].term;
        title += L"（" + std::to_wstring(Items().size()) + L" 项）";
        SetWindowTextW(viewTitle, title.c_str());
    }
    void ChangeView(int destination) {
        if (busy || closing || destination < 0 || destination > 4) return;
        SaveView();
        view = destination;
        ConfigureView();
        RenderSongs();
        Layout();
        EnableControls();
        if (view == 3 && !pages[3].loaded) SearchSongs();
        else SetStatus(view == 4 ? L"双击队列中的歌曲可跳转播放。移除只影响本机队列。" :
            IsCollection() ? L"双击歌曲从所选位置播放，或点击全部播放。" : L"双击歌曲播放；双击专辑或歌单查看全部曲目。");
    }
    void Back() {
        if (busy || closing || !IsCollection()) return;
        SaveView();
        collectionOpen[view] = false;
        ConfigureView(); RenderSongs(); Layout(); EnableControls();
    }
    void SearchSongs(bool append = false) {
        if (busy || closing) return;
        if (view == 4) return;
        const auto term = append ? pages[view].term : Text(search);
        if (view < 3 && term.empty()) { SetFocus(search); return; }
        if (append && pages[view].next.empty()) return;
        SaveView();
        Job job{ view == 3 ? Action::Library : Action::Search };
        job.term = term;
        job.view = view;
        job.append = append;
        const char* types[] = { "songs", "albums", "playlists", "playlists" };
        job.params = { { "type", types[view] }, { "next", append ? pages[view].next : "" } };
        Submit(std::move(job), view == 3 ? L"正在载入我的歌单…" : append ? L"正在载入更多结果…" : L"正在搜索…");
    }
    std::vector<Song> ParseItems(const json& data) {
        std::vector<Song> songs;
        for (const auto& item : data) {
            songs.push_back({ item.value("id", ""), Wide(item.value("title", "")),
                Wide(item.value("artist", "")), item.value("durationMs", 0LL), item.value("kind", "song"),
                item.value("playable", false), Wide(item.value("unavailableReason", "")) });
        }
        return songs;
    }
    void DisplayBrowse(Result& result) {
        auto songs = ParseItems(result.action == Action::Collection ? result.data : result.data.at("items"));
        auto& page = result.action == Action::Collection ? collections[result.view] : pages[result.view];
        if (result.append) {
            // Search pagination can repeat an item at a moving page boundary.
            for (auto& song : songs) {
                if (song.id.empty() || std::none_of(page.items.begin(), page.items.end(), [&](const auto& old) { return old.id == song.id && old.kind == song.kind; }))
                    page.items.push_back(std::move(song));
            }
        }
        else { page.items = std::move(songs); page.selected = -1; }
        page.loaded = true;
        page.term = result.term;
        page.title = result.title;
        page.next = result.action == Action::Collection ? "" : result.data.value("next", "");
        collectionOpen[result.view] = result.action == Action::Collection;
        if (view != result.view) return;
        ConfigureView();
        RenderSongs();
        Layout();
        SetStatus(page.items.empty() ? (view == 3 && !IsCollection() ? L"资料库中没有歌单。可在 Apple Music 中创建或添加歌单后刷新。" :
            IsCollection() ? L"此专辑或歌单中没有曲目。" : L"没有找到结果，请换个关键词。") :
            IsCollection() ? L"已载入全部曲目。不可用歌曲会在整单播放时跳过。" : L"双击歌曲播放，或双击专辑、歌单查看曲目。");
        if (IsCollection() && !page.items.empty() && std::none_of(page.items.begin(), page.items.end(), [this](const auto& song) { return CanPlay(song); }))
            SetStatus(L"此列表没有可播放的歌曲，原播放队列保持不变。");
    }
    void RenderSongs() {
        if (!list) return;
        const auto& items = Items();
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        ListView_DeleteAllItems(list);
        for (int index = 0; index < static_cast<int>(items.size()); ++index) {
            const auto& song = items[index];
            std::wstring title = (view == 4 && index == currentIndex ? L"▶ " : L"") + song.title;
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = index;
            item.pszText = title.data();
            ListView_InsertItem(list, &item);
            ListView_SetItemText(list, index, 1, const_cast<wchar_t*>(song.artist.c_str()));
            auto length = song.kind != "song" ? L"查看曲目" : CanPlay(song) ? Clock(song.duration) : L"不可播放";
            ListView_SetItemText(list, index, 2, length.data());
        }
        const int selected = Selection();
        if (selected >= 0 && selected < static_cast<int>(items.size())) {
            ListView_SetItemState(list, selected, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(list, selected, FALSE);
        }
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(list, nullptr, TRUE);
        UpdateViewTitle();
    }
    void PlayAt(int index, bool newQueue = false) {
        if (busy || closing) return;
        const auto& songs = newQueue ? Items() : queue;
        if (index < 0 || index >= static_cast<int>(songs.size())) return;
        if (!CanPlay(songs[index])) { SetStatus(songs[index].unavailableReason.empty() ? L"此曲目暂不可播放。" : songs[index].unavailableReason); return; }
        int target = index, skipped = 0;
        if (newQueue) {
            pendingQueue.clear();
            for (int i = 0; i < static_cast<int>(songs.size()); ++i) {
                if (CanPlay(songs[i])) { if (i == index) target = static_cast<int>(pendingQueue.size()); pendingQueue.push_back(songs[i]); }
                else ++skipped;
            }
        }
        Job job{ Action::Play };
        job.songIndex = target;
        job.replaceQueue = newQueue;
        job.skipped = skipped;
        job.params = { { "trackId", songs[index].id }, { "position", 0 }, { "quality", "aac" } };
        Submit(std::move(job), L"正在载入歌曲…");
    }
    void PlaySelected() {
        if (busy || closing || !list) return;
        const int index = ListView_GetNextItem(list, -1, LVNI_SELECTED);
        if (index < 0 || index >= static_cast<int>(Items().size())) { SetStatus(L"请先选择列表中的项目。"); return; }
        const auto& song = Items()[index];
        if (song.kind == "song") PlayAt(index, view != 4);
        else {
            SaveView();
            Job job{ Action::Collection };
            job.view = view;
            job.title = song.title;
            job.params = { { "kind", song.kind }, { "id", song.id } };
            Submit(std::move(job), L"正在载入全部曲目…");
        }
    }
    void PlayEverything() {
        if (busy || closing) return;
        const auto& items = Items();
        for (int i = 0; i < static_cast<int>(items.size()); ++i) if (CanPlay(items[i])) { PlayAt(i, view != 4); return; }
        SetStatus(L"此列表没有可播放的歌曲，原播放队列保持不变。");
    }
    void AddSelected() {
        if (busy || closing || view == 4 || !list) return;
        const int index = ListView_GetNextItem(list, -1, LVNI_SELECTED);
        if (index < 0 || index >= static_cast<int>(Items().size()) || !CanPlay(Items()[index])) return;
        queue.push_back(Items()[index]);
        SetStatus(L"已加入播放队列。");
        EnableControls();
    }
    void RemoveSelected() {
        if (busy || closing || view != 4 || !list) return;
        const int index = ListView_GetNextItem(list, -1, LVNI_SELECTED);
        if (index < 0 || index == currentIndex || index >= static_cast<int>(queue.size())) return;
        queue.erase(queue.begin() + index);
        if (index < currentIndex) --currentIndex;
        queueSelection = std::min(index, static_cast<int>(queue.size()) - 1);
        RenderSongs(); EnableControls();
        SetStatus(L"已从本机队列移除，不影响 Apple Music 歌单。");
    }
    void ClearUpcoming() {
        if (busy || closing || view != 4) return;
        queue.resize(currentIndex >= 0 ? static_cast<size_t>(currentIndex + 1) : 0);
        queueSelection = currentIndex;
        RenderSongs(); EnableControls();
        SetStatus(L"已清空待播歌曲，当前播放不受影响。");
    }
    void TogglePlayback() {
        if (playbackStatus == "playing" || playbackStatus == "buffering" || playbackStatus == "paused") {
            Job job{ Action::Toggle };
            job.method = playbackStatus == "paused" ? "resume" : "pause";
            Submit(std::move(job), L"正在切换播放状态…");
        }
        else if (currentIndex >= 0) PlayAt(currentIndex);
        else PlaySelected();
    }
    void DisplayState(const json& state) {
        if (!state.is_object()) return;
        const auto previousStatus = playbackStatus;
        playbackStatus = state.value("status", "idle");
        position = std::max(0LL, state.value("position", 0LL));
        duration = std::max(0LL, state.value("duration", 0LL));
        volumePercent = std::clamp(state.value("volume", 50), 0, 100);
        UpdateTimer();
        UpdateTray();
        RenderState();
        if (playbackStatus == previousStatus) return;
        if (playbackStatus == "error") SetStatus(L"播放失败，请检查账户订阅、网络和曲目地区。可重新选择歌曲。 ");
        else if (playbackStatus == "buffering") SetStatus(L"正在缓冲…");
        else if (playbackStatus == "playing") SetStatus(L"正在播放");
        else if (playbackStatus == "paused") SetStatus(L"已暂停");
        else if (playbackStatus == "ended") SetStatus(L"播放结束");
    }
    void RenderState() {
        if (!status) return;
        if (currentIndex >= 0 && currentIndex < static_cast<int>(queue.size())) {
            const auto caption = queue[currentIndex].title + L" — " + queue[currentIndex].artist;
            SetWindowTextW(nowPlaying, caption.c_str());
        }
        if (!draggingSeek) {
            const int progress = duration > 0 ? static_cast<int>(std::clamp(position * 1000 / duration, 0LL, 1000LL)) : 0;
            SendMessageW(seek, TBM_SETPOS, TRUE, progress);
            const auto times = Clock(position) + L" / " + Clock(duration);
            SetWindowTextW(timeLabel, times.c_str());
        }
        if (!draggingVolume) SendMessageW(volume, TBM_SETPOS, TRUE, volumePercent);
    }
    void HandleResult(Result& result) {
        if (result.action == Action::Poll) pollPending = false;
        else busy = false;
        if (closing) return;
        if (!result.error.empty()) {
            // Failed periodic checks must stop, not retry forever in the background.
            if (result.action == Action::Poll) playbackStatus = "error";
            UpdateTimer();
            UpdateTray();
            SetStatus(result.error);
        }
        else {
            try {
                if (result.action == Action::Play) {
                    if (result.replaceQueue) queue = std::move(pendingQueue);
                    currentIndex = result.songIndex;
                    if (view == 4) { SaveView(); RenderSongs(); }
                }
                DisplayState(result.state);
                if (result.action == Action::Search || result.action == Action::Library || result.action == Action::Collection) DisplayBrowse(result);
                else if (result.action == Action::Play && result.skipped > 0)
                    SetStatus(L"已开始播放，跳过 " + std::to_wstring(result.skipped) + L" 首不可用歌曲。");
                else if (result.action == Action::Initialize && playbackStatus == "idle") {
                    const bool helperPresent = result.data.value("helperPresent", false);
                    const bool sessionPresent = result.data.value("sessionPresent", false);
                    // Availability only checks local file attributes, never account contents.
                    if (!result.data.value("corePresent", false)) SetStatus(L"缺少 backend/amcore.exe，请使用完整的原生版便携包。");
                    else if (helperPresent && sessionPresent) SetStatus(L"账户信息已保存，输入歌曲或歌手开始搜索。");
                    else if (sessionPresent) SetStatus(L"检测到已保存的账户，请先准备播放核心。");
                    else if (helperPresent) SetStatus(L"检测到播放核心文件，请连接有 Apple Music 订阅的账户。");
                    else SetStatus(L"请先准备播放核心并连接账户，然后搜索歌曲。");
                }
                else if (result.action == Action::Setup) SetStatus(L"播放核心已准备完成。请连接有订阅的 Apple 账户。");
                else if (result.action == Action::Account) SetStatus(L"账户操作已完成，可搜索歌曲。完整播放需要有效订阅。");
                // A song can end while a search/volume command is in flight. Its
                // completion must also advance the queue after the final poll stopped.
                if (playbackStatus == "ended" && !busy && currentIndex >= 0 && currentIndex + 1 < static_cast<int>(queue.size()))
                    PlayAt(currentIndex + 1);
            }
            catch (...) { playbackStatus = "error"; UpdateTimer(); SetStatus(L"播放核心返回了无法识别的数据，请更新应用。 "); }
        }
        EnableControls();
    }
    void ConnectAccount() {
        if (busy || closing) return;
        // The upstream auth operation can perform setup automatically.
        if (!ConfirmRuntime()) return;
        if (!authConsent) {
            const int answer = MessageBoxW(window,
                L"将打开第三方播放核心提供的本地登录窗口。\n\n"
                L"这不是 Apple 官方网页或官方支持的播放器。输入的 Apple 账户凭据将由第三方核心处理。"
                L"此集成仍处于实验阶段；完整播放需要有效订阅。\n\n"
                L"是否继续打开登录窗口？选择“否”不会连接账户。",
                L"连接账户前请确认", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
            if (answer != IDYES) return;
            authConsent = true;
        }
        Submit({ Action::Account }, L"请在核心的登录窗口中完成或取消账户连接…");
    }
    void PrepareCore() {
        if (busy || closing) return;
        if (!ConfirmRuntime()) return;
        Submit({ Action::Setup }, L"正在下载并准备播放运行库，请稍候…");
    }
    bool ConfirmRuntime() {
        if (setupConsent) return true;
        if (MessageBoxW(window,
            L"播放核心将从第三方 GitHub 镜像下载并安装 Apple 专有运行库。\n\n"
            L"这些镜像并非 Apple 官方 SDK 或官方下载渠道，本项目无法保证第三方文件的授权与可信度。"
            L"连接账户也可能自动触发运行库下载。仅在你了解并接受该来源时继续。\n\n是否允许下载并准备运行库？",
            L"准备实验性播放核心", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return false;
        setupConsent = true;
        return true;
    }
    void Slider(HWND control, int notification) {
        if (busy || closing) return;
        if (control == seek) {
            const auto requested = static_cast<long long>(SendMessageW(seek, TBM_GETPOS, 0, 0)) * duration / 1000;
            if (notification == TB_THUMBTRACK) {
                draggingSeek = true;
                const auto times = Clock(requested) + L" / " + Clock(duration);
                SetWindowTextW(timeLabel, times.c_str());
                return;
            }
            draggingSeek = false;
            if (duration <= 0) return;
            Job job{ Action::Seek };
            job.params = { { "position", requested }, { "quality", "aac" } };
            Submit(std::move(job), L"正在调整播放进度…");
        }
        else if (control == volume) {
            if (notification == TB_THUMBTRACK) { draggingVolume = true; return; }
            draggingVolume = false;
            Job job{ Action::Volume };
            job.params = { { "percent", static_cast<int>(SendMessageW(volume, TBM_GETPOS, 0, 0)) } };
            Submit(std::move(job));
        }
    }
    void Close() {
        if (closing) return;
        closing = true;
        RemoveTray();
        UpdateTimer();
        SetStatus(L"正在关闭播放核心…");
        EnableControls();
        {
            std::lock_guard lock(mutex);
            stopping = true;
            jobs.clear();
        }
        // Cancellation is immediate; the UI keeps pumping until the worker acknowledges exit.
        backend.Shutdown();
        available.notify_one();
    }
    static LRESULT CALLBACK SearchProcedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam,
        UINT_PTR, DWORD_PTR reference) {
        if (message == WM_GETDLGCODE && wparam == VK_RETURN) return DLGC_WANTMESSAGE;
        if (message == WM_KEYDOWN && wparam == VK_RETURN) {
            reinterpret_cast<PlayerWindow*>(reference)->SearchSongs();
            return 0;
        }
        if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, SearchProcedure, 1);
        return DefSubclassProc(hwnd, message, wparam, lparam);
    }
    static LRESULT CALLBACK ListProcedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam,
        UINT_PTR, DWORD_PTR reference) {
        if (message == WM_GETDLGCODE && wparam == VK_RETURN) return DLGC_WANTMESSAGE;
        if (message == WM_KEYDOWN && wparam == VK_RETURN) {
            reinterpret_cast<PlayerWindow*>(reference)->PlaySelected();
            return 0;
        }
        if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, ListProcedure, 2);
        return DefSubclassProc(hwnd, message, wparam, lparam);
    }
    static LRESULT CALLBACK WindowProcedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
        auto* self = reinterpret_cast<PlayerWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<PlayerWindow*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
            self->window = hwnd;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(hwnd, message, wparam, lparam);
        if (self->taskbarCreated && message == self->taskbarCreated && self->background && !self->closing) {
            self->trayPresent = false;
            if (!self->AddTray()) self->Restore();
            return 0;
        }
        switch (message) {
        case WM_CREATE: self->Initialize(); return 0;
        case WM_SIZE:
            if (wparam == SIZE_MINIMIZED) self->Background();
            else if (!self->background) self->Layout();
            return 0;
        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(lparam)->ptMinTrackSize = { self->Scale(700), self->Scale(500) };
            return 0;
        case WM_DPICHANGED: {
            self->dpi = HIWORD(wparam);
            if (!self->background) self->Fonts();
            const auto* rect = reinterpret_cast<RECT*>(lparam);
            SetWindowPos(hwnd, nullptr, rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
            self->Layout();
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wparam) == ViewSelector && HIWORD(wparam) == CBN_SELCHANGE)
                self->ChangeView(static_cast<int>(SendMessageW(self->viewSelector, CB_GETCURSEL, 0, 0)));
            if (LOWORD(wparam) == SearchText && HIWORD(wparam) == EN_CHANGE) self->EnableControls();
            if (HIWORD(wparam) == BN_CLICKED) switch (LOWORD(wparam)) {
            case SearchButton: self->SearchSongs(); break;
            case BackButton: self->Back(); break;
            case PlayAllButton: self->PlayEverything(); break;
            case MoreButton: self->SearchSongs(true); break;
            case AddQueueButton: self->AddSelected(); break;
            case RemoveQueueButton: self->RemoveSelected(); break;
            case ClearQueueButton: self->ClearUpcoming(); break;
            case PreviousButton: self->PlayAt(self->currentIndex - 1); break;
            case PlayButton: self->TogglePlayback(); break;
            case NextButton: self->PlayAt(self->currentIndex + 1); break;
            case AccountButton: self->ConnectAccount(); break;
            case SetupButton: self->PrepareCore(); break;
            }
            return 0;
        case WM_NOTIFY: {
            const auto* notification = reinterpret_cast<NMHDR*>(lparam);
            if (notification->idFrom == SongList) {
                if (notification->code == NM_DBLCLK) self->PlaySelected();
                if (notification->code == LVN_KEYDOWN && reinterpret_cast<NMLVKEYDOWN*>(lparam)->wVKey == VK_RETURN) self->PlaySelected();
                if (notification->code == LVN_ITEMCHANGED) self->EnableControls();
                if (notification->code == LVN_GETEMPTYMARKUP) {
                    auto* markup = reinterpret_cast<NMLVEMPTYMARKUP*>(lparam);
                    markup->dwFlags = EMF_CENTERED;
                    const auto* prompt = self->view == 4 ? L"队列为空。双击歌曲播放，或将所选歌曲加入队列。" :
                        self->IsCollection() ? L"此专辑或歌单中没有曲目。" : self->view == 3 ? L"暂无歌单。点击刷新载入我的歌单。" :
                        L"输入关键词，按 Enter 或点击搜索。";
                    wcsncpy_s(markup->szMarkup, prompt, _TRUNCATE);
                    return TRUE;
                }
            }
            return 0;
        }
        case WM_SYSCOMMAND:
            if ((wparam & 0xFFF0) == SystemExit) { self->Close(); return 0; }
            break;
        case WM_HSCROLL: self->Slider(reinterpret_cast<HWND>(lparam), LOWORD(wparam)); return 0;
        case WM_TIMER:
            if (wparam == PlaybackTimer && !self->busy && !self->pollPending && !self->closing &&
                (self->playbackStatus == "playing" || self->playbackStatus == "buffering")) self->Submit({ Action::Poll });
            return 0;
        case ResultMessage: {
            std::unique_ptr<Result> result(reinterpret_cast<Result*>(lparam));
            self->HandleResult(*result);
            return 0;
        }
        case RestoreMessage: self->Restore(); return 0;
        case TrayMessage:
            if (HIWORD(lparam) != TrayIconId) return 0;
            if (LOWORD(lparam) == NIN_SELECT || LOWORD(lparam) == NIN_KEYSELECT) self->Restore();
            else if (LOWORD(lparam) == WM_CONTEXTMENU) self->TrayMenu();
            return 0;
        case WM_CLOSE: self->Background(); return 0;
        case WM_QUERYENDSESSION: return TRUE;
        case WM_ENDSESSION: if (wparam) self->Close(); return 0;
        case StoppedMessage: DestroyWindow(hwnd); return 0;
        case WM_DESTROY: self->RemoveTray(); PostQuitMessage(0); return 0;
        }
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
};
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    struct InstanceGuard {
        HANDLE handle = CreateMutexW(nullptr, FALSE, L"Local\\QuietMusicNative.SingleInstance");
        ~InstanceGuard() { if (handle) CloseHandle(handle); }
    } guard;
    if (!guard.handle) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = nullptr;
        for (int attempt = 0; attempt < 20 && !existing; ++attempt) {
            existing = FindWindowW(L"QuietMusicNativeWindow", nullptr);
            if (!existing) Sleep(50);
        }
        if (existing) {
            DWORD owner = 0;
            GetWindowThreadProcessId(existing, &owner);
            AllowSetForegroundWindow(owner);
            PostMessageW(existing, RestoreMessage, 0, 0);
        }
        return 0;
    }
    INITCOMMONCONTROLSEX controls{ sizeof(controls), ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&controls);
    try {
        PlayerWindow player;
        if (!player.Create(instance)) {
            MessageBoxW(nullptr, L"无法创建播放器窗口。", L"QuietMusic", MB_OK | MB_ICONERROR);
            return 1;
        }
        ShowWindow(player.window, show);
        UpdateWindow(player.window);
        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            if (!IsDialogMessageW(player.window, &message)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        }
        return 0;
    }
    catch (...) {
        MessageBoxW(nullptr, L"播放器启动失败，请确认程序文件完整。", L"QuietMusic", MB_OK | MB_ICONERROR);
        return 1;
    }
}
