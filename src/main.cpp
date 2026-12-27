// Copyright (c) 2026 Skitzelles - part of Game Vault, https://github.com/skitzellez/xbox-game-vault
// PolyForm Noncommercial License 1.0.0: not for sale, and this notice stays in every copy.
//
// Game Vault · Web: a web browser for the Xbox in the console's WebView2, played with the controller. It opens
// gamevault-web:?url=<http or https address>; started on its own it opens Game Vault's WEB menu. The controller is read here and sent as real key and mouse
// events (DevTools Input); pages also see it as a standard gamepad (kInject). View switches pointer and game controls.
// View + Menu held (or Menu + LB + RB, 2 s) goes back to Game Vault.

#include <windows.h>
#include <d2d1_1.h>
#include <windows.graphics.interop.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.ApplicationModel.Activation.h>
#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Gaming.Input.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <winrt/Microsoft.Web.WebView2.Core.h>
#include <deque>
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <delayimp.h>
#include <thread>
#include <string>

using namespace winrt;
using namespace Windows::ApplicationModel::Activation;
using namespace Windows::ApplicationModel::Core;
using namespace Windows::Foundation;
using namespace Windows::Gaming::Input;
using namespace Windows::Storage;
using namespace Windows::UI::Core;
using namespace Microsoft::Web::WebView2::Core;

namespace {


// In every frame before the page's own scripts: the pointer and notices (top frame), and the controller as a gamepad
// (navigator.getGamepads), passed down to frames because the app can only reach the top one.
const wchar_t kInject[] = LR"JS((function () {
  if (window.__gvWeb) return;
  // verification frames run untouched: changing the browser's built-ins inside them makes the check fail
  if (location.hostname === "challenges.cloudflare.com") return;
  window.__gvWeb = true;
  const isTop = window === window.top;
  const host = window.chrome && window.chrome.webview;
  const mk = () => ({ pressed: false, touched: false, value: 0 });
  const pad = { id: "Xbox Controller (STANDARD GAMEPAD)", index: 0, connected: false, mapping: "standard", timestamp: 0,
                axes: [0, 0, 0, 0], buttons: Array.from({ length: 17 }, mk), vibrationActuator: null };
  let told = false;
  function apply(p) {
    pad.axes = p.a;
    p.v.forEach((v, i) => { const b = pad.buttons[i]; b.value = v; b.pressed = b.touched = v > 0.3; });
    pad.timestamp = performance.now();
    if (!pad.connected) {
      pad.connected = true;
      const e = new Event("gamepadconnected");
      e.gamepad = pad;
      window.dispatchEvent(e);
    }
    for (let i = 0; i < window.frames.length; i++) {
      try { window.frames[i].postMessage({ gvPad: p }, "*"); } catch (e) { }
    }
  }
  // The console's pointer lock cannot be relied on, and a stick is not a mouse: pages see a lock of our own, and the
  // right stick arrives as ordinary mouse movement on the locked element.
  let locked = null;
  const lockEvent = () => {
    document.dispatchEvent(new Event("pointerlockchange"));
    if (isTop && host) host.postMessage(locked ? "gv-lock-on" : "gv-lock-off");
  };
  Object.defineProperty(Document.prototype, "pointerLockElement", { configurable: true, get: () => locked });
  Element.prototype.requestPointerLock = function () { locked = this; lockEvent(); return Promise.resolve(); };
  Document.prototype.exitPointerLock = function () { locked = null; lockEvent(); };
  function look(dx, dy) {
    if (!locked) {
      const c = document.querySelector("canvas");
      if (!c) return;
      c.requestPointerLock();
    }
    locked.dispatchEvent(new MouseEvent("mousemove", { bubbles: true, cancelable: true, movementX: dx, movementY: dy,
                                                       clientX: innerWidth / 2, clientY: innerHeight / 2 }));
  }
  Object.defineProperty(Navigator.prototype, "getGamepads", { configurable: true, value: function () {
    if (!told && isTop && host) { told = true; host.postMessage("page reads gamepads"); }
    return pad.connected ? [pad, null, null, null] : [null, null, null, null];
  } });
  window.addEventListener("message", e => { if (e.data && e.data.gvPad) apply(e.data.gvPad); });
)JS"
    LR"JS(
  // The console's keyboard sends every letter as a composition of its own. Slate message boxes (Discord) lose every
  // second one, so there the box gets ordinary typed text instead: what the composition changed in the page is taken
  // back and the finished text is typed in.
  {
    let ed = null, seen = null, range = null, changes = [];
    const opts = { subtree: true, childList: true, characterData: true, characterDataOldValue: true };
    const slate = e => e.target && e.target.closest ? e.target.closest("[data-slate-editor]") : null;
    const undo = list => {
      for (const m of list.reverse()) {
        if (m.type === "characterData") { m.target.data = m.oldValue; continue; }
        for (const n of m.addedNodes) if (n.parentNode === m.target) m.target.removeChild(n);
        const next = m.nextSibling && m.nextSibling.parentNode === m.target ? m.nextSibling : null;
        for (const n of m.removedNodes) m.target.insertBefore(n, next);
      }
    };
    // as a real keyboard does it: the box is asked first, and what it leaves to the browser the browser types
    const put = (box, text) => {
      const sel = getSelection();
      if (!text && sel.isCollapsed) return;
      const ask = new InputEvent("beforeinput", { inputType: text ? "insertText" : "deleteContentBackward",
                                                  data: text || null, bubbles: true, cancelable: true, composed: true });
      try {
        const r = new StaticRange(sel.getRangeAt(0));
        Object.defineProperty(ask, "getTargetRanges", { value: () => [r] });
      } catch (x) { }
      if (box.dispatchEvent(ask)) document.execCommand(text ? "insertText" : "delete", false, text || null);
    };
    // and some letters come as a key press only, their text never arrives: those are typed from the key
    // (Shift comes as a press of its own just before, and the key after it does not show it)
    let due = null, timer = 0, shiftAt = -1;
    const plain = "1234567890-=[]\\;',./`", shifted = '!@#$%^&*()_+{}|:"<>?~';
    const upper = k => { const i = plain.indexOf(k); return i < 0 ? k.toUpperCase() : shifted[i]; };
    const settle = type => {
      clearTimeout(timer);
      const d = due;
      due = null;
      if (type && d && d.box.isConnected && d.box.contains(document.activeElement)) put(d.box, d.key);
    };
    window.addEventListener("keydown", e => {
      settle(true);
      if (e.key === "Shift") { shiftAt = performance.now(); return; }
      const shift = shiftAt >= 0 && performance.now() - shiftAt < 150;
      shiftAt = -1;
      const box = slate(e);
      if (!box || !e.isTrusted || e.key.length !== 1 || e.ctrlKey || e.altKey || e.metaKey) return;
      due = { box, key: shift ? upper(e.key) : e.key };
      timer = setTimeout(() => settle(true), 80);
    }, true);
    window.addEventListener("compositionstart", e => {
      settle(false);
      if (!(ed = slate(e))) return;
      e.stopImmediatePropagation();
      range = null;
      changes = [];
      if (seen) seen.disconnect();
      seen = new MutationObserver(l => { changes.push(...l); });
      seen.observe(ed, opts);
    }, true);
    window.addEventListener("compositionupdate", e => { if (ed) e.stopImmediatePropagation(); }, true);
    for (const n of ["beforeinput", "input"]) window.addEventListener(n, e => {
      if (e.isTrusted) settle(false);
      if (!ed || !e.isTrusted) return;
      if (n === "beforeinput" && !range) range = e.getTargetRanges()[0] || null;
      e.stopImmediatePropagation();
    }, true);
    window.addEventListener("compositionend", e => {
      if (!ed) return;   // (the browser marks this one as not trusted)
      e.stopImmediatePropagation();
      const box = ed, at = range;
      const from = at && [at.startContainer, at.startOffset, at.endContainer, at.endOffset];
      undo(changes.concat(seen.takeRecords()));
      seen.disconnect();
      ed = seen = range = null;
      changes = [];
      try { if (from) getSelection().setBaseAndExtent(...from); } catch (x) { }
      put(box, e.data);
    }, true);
  }
  if (!isTop || !host) return;
  window.addEventListener("error", e => host.postMessage("error: " + e.message));
  window.addEventListener("unhandledrejection", e => host.postMessage("rejected: " + e.reason));
  // which typing box the player is in (its kind only, never what is typed), to read freezes around the keyboard
  document.addEventListener("focusin", e => {
    const t = e.target;
    if (t && (t.tagName === "INPUT" || t.tagName === "TEXTAREA" || t.isContentEditable))
      host.postMessage("typing box: " + t.tagName.toLowerCase() + " " + (t.type || "") + " " + (t.autocomplete || ""));
  }, true);
  let cursor = null, toast = null, shownAt = 0, toastTimer = 0, looks = 0, frames = 0, said = 0;
  // what the page reports goes to the log (a few), and every 10 s whether it is still drawing
  const error = console.error.bind(console);
  console.error = (...a) => { error(...a); if (said++ < 40) host.postMessage("console: " + a.join(" ").slice(0, 250)); };
  const tick = () => { frames++; requestAnimationFrame(tick); };
  requestAnimationFrame(tick);
  setInterval(() => {
    host.postMessage("alive: frames " + frames + " looks " + looks + " focus " + document.hasFocus() + " " +
                     document.visibilityState + " lock " + !!locked);
    frames = 0; looks = 0;
  }, 10000);
  function layer(css) {
    const d = document.createElement("div");
    d.style.cssText = "position:fixed;z-index:2147483647;pointer-events:none;" + css;
    document.documentElement.appendChild(d);
    return d;
  }
  host.addEventListener("message", e => {
    const m = e.data;
    if (m.p) { apply(m.p); return; }
    if (m.look) { look(m.look[0], m.look[1]); looks++; return; }
    if (typeof m.cx === "number") {
      if (!cursor || !cursor.isConnected) {
        cursor = layer("left:0;top:0;width:0;height:0;border-left:13px solid #fff;border-top:13px solid #fff;" +
                       "border-right:13px solid transparent;border-bottom:13px solid transparent;" +
                       "filter:drop-shadow(0 0 2px #000)");
      }
      cursor.style.display = "block";
      cursor.style.transform = "translate(" + m.cx + "px," + m.cy + "px)";
      shownAt = performance.now();
    } else if (m.hide && cursor) {
      cursor.style.display = "none";
    } else if (m.toast) {
      if (!toast || !toast.isConnected) {
        toast = layer("left:50%;bottom:48px;transform:translateX(-50%);padding:14px 26px;border-radius:10px;" +
                      "background:rgba(0,0,0,.85);color:#fff;font:24px sans-serif;white-space:nowrap");
      }
      toast.textContent = m.toast;
      toast.style.display = "block";
      clearTimeout(toastTimer);
      toastTimer = setTimeout(() => { toast.style.display = "none"; }, 5000);
    }
  });
  setInterval(() => {
    if (cursor && cursor.style.display === "block" && performance.now() - shownAt > 6000) cursor.style.display = "none";
  }, 1000);
})();)JS";

std::wstring g_logPath;

// A launcher in the package may start this app from this module (WebTopMain, beside wWinMain) and pass this table.
struct WebBaseApi {
    uint32_t size, version;
    void (*log)(const wchar_t* line);
    const char* (*av_version_info)();
    const wchar_t* local_folder;
    uint8_t* top_base;
    uint64_t top_size;
    const wchar_t* top_version;
    const wchar_t* top_from;
    void (*mark_good)();
    void (*set_crash_filter)(long (*filter)(void* exception_pointers));
};
const WebBaseApi* g_base = nullptr;

// how the last run ended (LocalState\run_state.txt): running, closed, suspended or crashed
void RunState(const char* state)
{
    try {
        std::wstring path = std::wstring(ApplicationData::Current().LocalFolder().Path()) + L"\\run_state.txt";
        HANDLE f = CreateFile2(path.c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD w = 0;
            WriteFile(f, state, (DWORD)strlen(state), &w, nullptr);
            FlushFileBuffers(f);
            CloseHandle(f);
        }
    } catch (...) {
    }
}

void Log(const std::wstring& line)
{
    static bool fresh = true;
    static size_t total = 0;
    if (total > 256 * 1024) return;   // pages can say a lot: the log stays small
    total += line.size();
    if (g_logPath.empty()) g_logPath = std::wstring(ApplicationData::Current().LocalFolder().Path()) + L"\\web.log";
    FILE* f = _wfopen(g_logPath.c_str(), fresh ? L"wb" : L"ab");
    fresh = false;
    if (!f) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::string utf8 = to_string(line);
    fprintf(f, "%02d:%02d:%02d.%03d %s\r\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, utf8.c_str());
    fclose(f);
}

// the site part of a web address: game.example.com and example.com count as one site (last two names of the host)
std::wstring SiteOf(const std::wstring& url)
{
    size_t start = url.find(L"://");
    if (start == std::wstring::npos) return L"";
    start += 3;
    size_t end = url.find_first_of(L"/?#:", start);
    std::wstring host = url.substr(start, end == std::wstring::npos ? end : end - start);
    std::transform(host.begin(), host.end(), host.begin(), ::towlower);
    size_t last = host.rfind(L'.');
    if (last == std::wstring::npos || last == 0) return host;
    size_t prev = host.rfind(L'.', last - 1);
    return prev == std::wstring::npos ? host : host.substr(prev + 1);
}

// LocalState\web_test.txt, words: noinject nocdp softgpu (browser tests, no file = normal)
bool TestFlag(const char* name)
{
    static std::string flags = [] {
        std::string s;
        std::wstring p = std::wstring(ApplicationData::Current().LocalFolder().Path()) + L"\\web_test.txt";
        if (FILE* f = _wfopen(p.c_str(), L"rb")) {
            char b[256];
            size_t n = fread(b, 1, sizeof(b), f);
            s.assign(b, n);
            fclose(f);
        }
        return s;
    }();
    return flags.find(name) != std::string::npos;
}

// only web addresses: a page must not start other apps through their link types (ms-*:, gamevault:, file:)
bool IsWeb(const std::wstring& u)
{
    return _wcsnicmp(u.c_str(), L"https://", 8) == 0 || _wcsnicmp(u.c_str(), L"http://", 7) == 0 ||
           _wcsicmp(u.c_str(), L"about:blank") == 0;
}

struct Key { uint32_t bit; const wchar_t* key; const wchar_t* code; int vk; const wchar_t* text; };

// the controller's own bits: Menu 1, View 2, A 4, B 8, X 16, Y 32, D-pad 64/128/256/512, LB 1024, RB 2048
// pointer controls: D-pad = arrows, Menu = Enter
const Key kBrowse[] = {
    {64, L"ArrowUp", L"ArrowUp", 38, nullptr},      {128, L"ArrowDown", L"ArrowDown", 40, nullptr},
    {256, L"ArrowLeft", L"ArrowLeft", 37, nullptr}, {512, L"ArrowRight", L"ArrowRight", 39, nullptr},
    {1, L"Enter", L"Enter", 13, L"\\r"},
};
// game controls on any site, as the Flash app: stick/D-pad = arrows, A Space, B X, X Z, Y C, Menu Enter, LB Shift, RB Ctrl
const Key kGame[] = {
    {64, L"ArrowUp", L"ArrowUp", 38, nullptr},      {128, L"ArrowDown", L"ArrowDown", 40, nullptr},
    {256, L"ArrowLeft", L"ArrowLeft", 37, nullptr}, {512, L"ArrowRight", L"ArrowRight", 39, nullptr},
    {4, L" ", L"Space", 32, L" "},                  {8, L"x", L"KeyX", 88, L"x"},
    {16, L"z", L"KeyZ", 90, L"z"},                  {32, L"c", L"KeyC", 67, L"c"},
    {1, L"Enter", L"Enter", 13, L"\\r"},            {1024, L"Shift", L"ShiftLeft", 16, nullptr},
    {2048, L"Control", L"ControlLeft", 17, nullptr},
};
// Duke (this build's default keys, source/duke3d/src/_functio.h keydefaults): bits made in DukeBits()
const Key kDuke[] = {
    {1u << 0, L"w", L"KeyW", 87, L"w"},                  {1u << 1, L"s", L"KeyS", 83, L"s"},
    {1u << 2, L"a", L"KeyA", 65, L"a"},                  {1u << 3, L"d", L"KeyD", 68, L"d"},
    {1u << 4, L"ArrowUp", L"ArrowUp", 38, nullptr},      {1u << 5, L"ArrowDown", L"ArrowDown", 40, nullptr},
    {1u << 6, L"ArrowLeft", L"ArrowLeft", 37, nullptr},  {1u << 7, L"ArrowRight", L"ArrowRight", 39, nullptr},
    {1u << 8, L"Control", L"ControlRight", 17, nullptr}, {1u << 9, L"Shift", L"ShiftLeft", 16, nullptr},
    {1u << 10, L" ", L"Space", 32, L" "},                {1u << 11, L"Control", L"ControlLeft", 17, nullptr},
    {1u << 12, L"e", L"KeyE", 69, L"e"},                 {1u << 13, L"Enter", L"Enter", 13, L"\\r"},
    {1u << 14, L"Escape", L"Escape", 27, nullptr},       {1u << 15, L";", L"Semicolon", 186, L";"},
    {1u << 16, L"'", L"Quote", 222, L"'"},
};

// the pointer's outline for the composition shapes
struct ArrowPath : implements<ArrowPath, Windows::Graphics::IGeometrySource2D, ABI::Windows::Graphics::IGeometrySource2DInterop> {
    com_ptr<ID2D1Geometry> m_geometry;
    HRESULT __stdcall GetGeometry(ID2D1Geometry** value) noexcept override
    {
        m_geometry.copy_to(value);
        return S_OK;
    }
    HRESULT __stdcall TryGetGeometryUsingFactory(ID2D1Factory*, ID2D1Geometry** value) noexcept override
    {
        *value = nullptr;
        return E_NOTIMPL;
    }
};

template <size_t N> constexpr std::pair<const Key*, size_t> Table(const Key (&t)[N]) { return { t, N }; }

struct App : implements<App, IFrameworkViewSource, IFrameworkView> {
    CoreWindow m_window{ nullptr };
    CoreWebView2Environment m_env{ nullptr };
    CoreWebView2Controller m_ctl{ nullptr };
    // composition hosting: the windowed kind makes a child window, which the Xbox never shows (Flash 0.1.0.4)
    Windows::UI::Composition::Compositor m_comp{ nullptr };
    Windows::UI::Composition::CompositionTarget m_target{ nullptr };
    Windows::UI::Composition::ContainerVisual m_root{ nullptr };
    // The pointer is a visual of our own above the page (12-27, Jack: it lagged in Discord and Telegram). Drawn by the
    // page, it stood still whenever the page was busy; the page draws it only if this one could not be made.
    Windows::UI::Composition::ShapeVisual m_pointer{ nullptr };
    ULONGLONG m_pointerShown = 0;
    LONGLONG m_movedAt = 0;
    // moves and wheel turns go one at a time, the newest place next: a busy page got a long row of old ones
    bool m_moveWaits = false, m_wheelWaits = false;
    int m_wheelSum = 0;
    ULONGLONG m_moveSent = 0, m_wheelSent = 0;
    bool m_moveBusy = false, m_wheelBusy = false;
    CoreWebView2 m_web{ nullptr };
    std::wstring m_url;   // empty: started from the Home screen, not from Game Vault
    bool m_browse = false;   // opened from Game Vault's WEB menu (&browse=1): links the player presses may go to any site
    bool m_started = false, m_quitting = false;
    bool m_gameMode = false, m_duke = false, m_pageLocked = false;
    bool m_viewWas = false, m_viewUsed = false, m_click = false, m_firstKey = true;
    ULONGLONG m_comboSince = 0, m_scrollAt = 0;
    // frozen pages (12-13, Google sign-in on the Series S froze and the pointer, drawn by the page, froze with it)
    ULONGLONG m_aliveAt = 0, m_reloadAt = 0;
    bool m_active = true, m_visible = true, m_recovered = false;
    uint32_t m_down = 0, m_btnWas = 0;
    std::pair<const Key*, size_t> m_keys = Table(kBrowse);
    float m_cx = -1, m_cy = -1;
    std::wstring m_lastPad;

    IFrameworkView CreateView() { return *this; }
    void Initialize(CoreApplicationView const& view)
    {
        view.Activated({ this, &App::OnActivated });
        CoreApplication::Suspending([](auto&&, auto&&) { RunState("suspended"); });
        CoreApplication::Resuming([](auto&&, auto&&) { RunState("running"); });
    }
    void Load(hstring const&) {}
    void Uninitialize() {}

    void SetWindow(CoreWindow const& window)
    {
        m_window = window;
        Windows::UI::ViewManagement::ApplicationViewScaling::TrySetDisableLayoutScaling(true);
        Windows::UI::ViewManagement::ApplicationView::GetForCurrentView().SetDesiredBoundsMode(
            Windows::UI::ViewManagement::ApplicationViewBoundsMode::UseCoreWindow);
        window.SizeChanged([this](auto&&, auto&&) { Resize(); });
        window.Activated([this](auto&&, WindowActivatedEventArgs const& a) {
            bool on = a.WindowActivationState() != CoreWindowActivationState::Deactivated;
            Log(on ? L"window active" : L"window NOT active");
            m_active = on;
            m_aliveAt = GetTickCount64();
            if (on && m_ctl) m_ctl.MoveFocus(CoreWebView2MoveFocusReason::Programmatic);
        });
        window.VisibilityChanged([this](auto&&, VisibilityChangedEventArgs const& a) {
            Log(a.Visible() ? L"window visible" : L"window hidden");
            m_visible = a.Visible();
            m_aliveAt = GetTickCount64();
            if (m_ctl) m_ctl.IsVisible(a.Visible());
        });
        // the console's on-screen keyboard coming and going goes to the log (freezes while typing, 12-13)
        try {
            auto pane = Windows::UI::ViewManagement::InputPane::GetForCurrentView();
            pane.Showing([](auto&&, auto&&) { Log(L"on-screen keyboard shown"); });
            pane.Hiding([](auto&&, auto&&) { Log(L"on-screen keyboard hidden"); });
        } catch (...) {
        }
        // B is ours, not the system's "back"
        SystemNavigationManager::GetForCurrentView().BackRequested(
            [](auto&&, BackRequestedEventArgs const& a) { a.Handled(true); });
    }

    void OnActivated(CoreApplicationView const&, IActivatedEventArgs const& args)
    {
        if (args.Kind() == ActivationKind::Protocol) {
            Uri uri = args.as<ProtocolActivatedEventArgs>().Uri();
            Log(L"started by " + std::wstring(uri.AbsoluteUri()));
            try {
                std::wstring asked(uri.QueryParsed().GetFirstValueByName(L"url"));
                if (IsWeb(asked)) m_url = asked;
                try {
                    m_browse = std::wstring(uri.QueryParsed().GetFirstValueByName(L"browse")) == L"1";
                } catch (...) {
                    m_browse = false;
                }
                Log(m_browse ? L"browse mode: links may leave the site" : L"game mode: pages stay on their site");
            } catch (...) {
            }
        }
        if (m_url.empty()) {   // no site asked for: Game Vault's WEB menu is where sites are picked
            Log(L"started without a site: opening Game Vault's WEB menu");
            Windows::System::Launcher::LaunchUriAsync(Uri(L"gamevault:?from=webmenu"));
            RunState("closed");
            CoreApplication::Exit();
            return;
        }
        m_window.Activate();
        if (m_started) {
            if (m_web) m_web.Navigate(m_url);
            return;
        }
        m_started = true;
        StartWebView();
    }

    void Resize()
    {
        if (!m_ctl) return;
        Rect b = m_window.Bounds();
        m_ctl.Bounds(Rect{ 0, 0, b.Width, b.Height });
    }

    // Back to Game Vault: the page's browser closes first, so it writes its cookies down (sign-ins stay for the next
    // visit), then the app ends
    void QuitTo(const wchar_t* link)
    {
        Windows::System::Launcher::LaunchUriAsync(Uri(link));
        try {
            if (m_ctl) m_ctl.Close();
        } catch (...) {
        }
        m_web = nullptr;
        m_ctl = nullptr;
        m_env = nullptr;
        Sleep(900);
        RunState("closed");
        CoreApplication::Exit();
    }

    fire_and_forget StartWebView()
    {
        auto lifetime = get_strong();
        try {
            CoreWebView2EnvironmentOptions opts;
            // web games start their sound without a click (the controller never counts as one for some pages)
            std::wstring args = L"--autoplay-policy=no-user-gesture-required";
            if (TestFlag("softgpu")) args += L" --disable-gpu";
            // browser tests: LocalState\web_args.txt = more browser options (no file = normal)
            if (FILE* f = _wfopen((std::wstring(ApplicationData::Current().LocalFolder().Path()) + L"\\web_args.txt").c_str(), L"rb")) {
                char b[512];
                size_t n = fread(b, 1, sizeof(b), f);
                fclose(f);
                args += L" " + std::wstring(winrt::to_hstring(std::string_view(b, n)));
            }
            opts.AdditionalBrowserArguments(args);
            Log(L"browser options: " + args);
            Log(std::wstring(L"test flags: ") + (TestFlag("noinject") ? L"noinject " : L"") + (TestFlag("nocdp") ? L"nocdp " : L"") +
                (TestFlag("softgpu") ? L"softgpu " : L"") + (TestFlag("netlog") ? L"netlog" : L""));
            m_env = co_await CoreWebView2Environment::CreateWithOptionsAsync(L"", L"", opts);
            Log(L"WebView2 " + std::wstring(m_env.BrowserVersionString()));
            auto ref = CoreWebView2ControllerWindowReference::CreateFromCoreWindow(m_window);
            m_comp = Windows::UI::Composition::Compositor();
            m_target = m_comp.CreateTargetForCurrentView();
            auto all = m_comp.CreateContainerVisual();
            all.RelativeSizeAdjustment({ 1.0f, 1.0f });
            m_root = m_comp.CreateContainerVisual();
            m_root.RelativeSizeAdjustment({ 1.0f, 1.0f });
            all.Children().InsertAtTop(m_root);
            m_target.Root(all);
            MakePointer(all);
            auto cc = co_await m_env.CreateCoreWebView2CompositionControllerAsync(ref);
            cc.RootVisualTarget(m_root);
            m_ctl = cc;
            Resize();
            m_ctl.IsVisible(true);
            m_web = m_ctl.CoreWebView2();
            auto settings = m_web.Settings();
            settings.AreDefaultContextMenusEnabled(false);
            settings.IsStatusBarEnabled(false);
            settings.IsZoomControlEnabled(false);
            settings.AreBrowserAcceleratorKeysEnabled(false);
            settings.AreDefaultScriptDialogsEnabled(false);   // the Xbox shows no browser dialogs: they would hang pages
            // 12-07 (Vijordao: "remembers my saved accounts on YouTube, Netflix"): sign-ins are kept (cookies in the
            // app's own WebView2 folder; QuitTo lets the browser write them down).
            // 12-13: NO saved-info / save-password boxes. The browser draws them outside the page, where the pointer
            // and the controller cannot reach them: on Google's sign-in the "Saved info" box took the typing box's
            // place, closed the console's keyboard at once and could not be picked or closed (only B, back a page).
            try {
                settings.IsPasswordAutosaveEnabled(false);
                settings.IsGeneralAutofillEnabled(false);
            } catch (...) {
            }
            m_web.ScriptDialogOpening([](auto&&, CoreWebView2ScriptDialogOpeningEventArgs const& a) {
                Log(L"dialog answered yes: " + std::wstring(a.Message()).substr(0, 200));
                a.Accept();
            });
            m_web.PermissionRequested([](auto&&, CoreWebView2PermissionRequestedEventArgs const& a) {
                Log(L"permission refused: " + std::to_wstring((int)a.PermissionKind()));
                a.State(CoreWebView2PermissionState::Deny);
            });
            m_web.DownloadStarting([this](auto&&, CoreWebView2DownloadStartingEventArgs const& a) {
                Log(L"download refused: " + std::wstring(a.DownloadOperation().Uri()).substr(0, 300));
                a.Cancel(true);
                Toast(L"Downloads are off in this browser");
            });
            m_web.NavigationStarting([this](auto&&, CoreWebView2NavigationStartingEventArgs const& a) { OnNavigate(a); });
            m_web.FrameNavigationStarting([](auto&&, CoreWebView2NavigationStartingEventArgs const& a) {
                if (!IsWeb(std::wstring(a.Uri())) && _wcsnicmp(a.Uri().c_str(), L"blob:", 5) != 0 &&
                    _wcsnicmp(a.Uri().c_str(), L"data:", 5) != 0 &&
                    // 12-26: blank frames must pass: refusing one stops every file the page is still loading
                    // (Discord makes one while it loads, and stayed white)
                    (_wcsnicmp(a.Uri().c_str(), L"about:", 6) != 0 || TestFlag("noblank"))) {
                    Log(L"frame refused: " + std::wstring(a.Uri()).substr(0, 200));
                    a.Cancel(true);
                }
            });
            m_web.NavigationCompleted([this](auto&&, CoreWebView2NavigationCompletedEventArgs const& a) {
                Log(std::wstring(L"page loaded: ") + (a.IsSuccess() ? L"ok " : L"failed ") +
                    std::to_wstring((int)a.WebErrorStatus()) + L" " + std::wstring(m_web.Source()));
                m_ctl.MoveFocus(CoreWebView2MoveFocusReason::Programmatic);
                m_aliveAt = GetTickCount64();
                if (m_recovered && a.IsSuccess()) {
                    m_recovered = false;
                    Toast(L"The page stopped responding, so it was loaded again");
                    return;
                }
                AnnounceMode();
            });
            m_web.NewWindowRequested([this](auto&&, CoreWebView2NewWindowRequestedEventArgs const& a) {
                // one window on a console: a link the player pressed on the same site opens here. Anything else is
                // refused: ad networks open their pages on any press, and that would replace the game.
                a.Handled(true);
                std::wstring u(a.Uri());
                bool ok = a.IsUserInitiated() && IsWeb(u) && SiteOf(u) == SiteOf(std::wstring(m_web.Source()));
                Log(std::wstring(ok ? L"new window here: " : L"pop-up refused: ") + u.substr(0, 300));
                if (ok) m_web.Navigate(u);
            });
            m_web.ProcessFailed([this](auto&&, CoreWebView2ProcessFailedEventArgs const& a) {
                Log(L"browser process failed: " + std::to_wstring((int)a.ProcessFailedKind()));
                OnProcessFailed(a.ProcessFailedKind());
            });
            m_web.WebMessageReceived([this](auto&&, CoreWebView2WebMessageReceivedEventArgs const& a) {
                try {
                    std::wstring text(a.TryGetWebMessageAsString());
                    if (text == L"gv-lock-on" || text == L"gv-lock-off") {
                        m_pageLocked = text == L"gv-lock-on";
                        return;
                    }
                    if (text.rfind(L"alive", 0) == 0) m_aliveAt = GetTickCount64();
                    Log(L"page: " + text.substr(0, 300));
                } catch (...) {
                }
            });
            // ad networks and the ad files of game sites never load: they replace the game with their own pages
            if (!TestFlag("nofilter"))
            for (const wchar_t* pattern : { L"*://*.czernik.org/*", L"*://czernik.org/*", L"*://*.disticabing.co.in/*",
                                            L"*://disticabing.co.in/*", L"*://*.navallostiolly.co.in/*", L"*://*.nn125.com/*",
                                            L"*://nn125.com/*", L"*://*.cexisaje.org/*", L"*://cexisaje.org/*",
                                            L"*://*.highperformanceformat.com/*", L"*://*.effectivegatecpm.com/*",
                                            L"*://*.profitableratecpm.com/*", L"*://*.adsterra.com/*", L"*://*.popads.net/*",
                                            L"*/ads.js*", L"*/ads-config.js*", L"*/ad-frame.html*" })
                m_web.AddWebResourceRequestedFilter(pattern, CoreWebView2WebResourceContext::All);
            m_web.WebResourceRequested([this](auto&&, CoreWebView2WebResourceRequestedEventArgs const& a) {
                Log(L"ad blocked: " + std::wstring(a.Request().Uri()).substr(0, 110));
                a.Response(m_env.CreateWebResourceResponse(nullptr, 403, L"Blocked", L""));
            });
            // what the verification service answers goes to the log
            if (!TestFlag("noreply"))
            m_web.WebResourceResponseReceived([](auto&&, CoreWebView2WebResourceResponseReceivedEventArgs const& a) {
                std::wstring u(a.Request().Uri());
                if (u.find(L"cloudflare") != std::wstring::npos || u.find(L"cdn-cgi") != std::wstring::npos ||
                    u.find(L"verify") != std::wstring::npos)
                    Log(L"reply " + std::to_wstring(a.Response().StatusCode()) + L" " + u.substr(0, 110));
            });
            Log(L"user agent: " + std::wstring(settings.UserAgent()));
            if (!TestFlag("noinject")) co_await m_web.AddScriptToExecuteOnDocumentCreatedAsync(kInject);
            // browser tests: LocalState\web_script.js also runs on every page (no file = normal)
            if (FILE* f = _wfopen((std::wstring(ApplicationData::Current().LocalFolder().Path()) + L"\\web_script.js").c_str(), L"rb")) {
                std::string js;
                char b[4096];
                size_t n;
                while ((n = fread(b, 1, sizeof(b), f)) > 0) js.append(b, n);
                fclose(f);
                co_await m_web.AddScriptToExecuteOnDocumentCreatedAsync(winrt::to_hstring(js));
            }
            if (TestFlag("netlog")) {   // browser tests: why files of a page did not load
                m_web.GetDevToolsProtocolEventReceiver(L"Network.loadingFailed").DevToolsProtocolEventReceived(
                    [](auto&&, CoreWebView2DevToolsProtocolEventReceivedEventArgs const& a) {
                        static int said = 0;
                        if (said++ < 400) Log(L"lost: " + std::wstring(a.ParameterObjectAsJson()).substr(0, 260));
                    });
                m_web.CallDevToolsProtocolMethodAsync(L"Network.enable", L"{}");
            }
            if (!TestFlag("noqueue")) StartQueue();
            Log(L"opening " + m_url);
            m_web.Navigate(m_url);
        } catch (hresult_error const& e) {
            Log(L"WebView2 could not start: " + std::wstring(e.message()));
        }
    }

    void OnNavigate(CoreWebView2NavigationStartingEventArgs const& a)
    {
        std::wstring u(a.Uri());
        if (!IsWeb(u)) {
            Log(L"refused: " + u.substr(0, 300));
            a.Cancel(true);
            return;
        }
        // a page sending the player to another site by itself is an ad redirect (links the player pressed still work)
        std::wstring from(m_web.Source());
        // Pressing an ad counts as pressing a link, so game pages may not leave their site at all; only game lists may.
        const std::wstring fromSite = SiteOf(from);
        // (from the WEB menu, a link the player pressed may go anywhere: Google results, a channel site's own links)
        if (m_browse && a.IsUserInitiated()) {
        } else if (!a.IsRedirected() && IsWeb(from) && !fromSite.empty() && fromSite != SiteOf(u) && fromSite != L"ported2browser.com" &&
            from.find(L"/juegos.html") == std::wstring::npos &&
            fromSite != L"wasmarcade.com") {
            Log(L"left-site refused: " + u.substr(0, 300));
            a.Cancel(true);
            Toast(L"Ad blocked");
            return;
        }
        // Duke opens with its own controls ready; every other page opens with the pointer
        bool duke = u.find(L"eduke32-wasm") != std::wstring::npos;
        // the page always counts as in focus: Duke pauses itself when it thinks the window lost focus
        if (duke && !m_duke) m_web.CallDevToolsProtocolMethodAsync(L"Emulation.setFocusEmulationEnabled", L"{\"enabled\":true}");
        m_pageLocked = false;
        if (duke != m_duke || duke != m_gameMode) {
            ReleaseAll();
            m_duke = duke;
            m_gameMode = duke;
            m_keys = duke ? Table(kDuke) : Table(kBrowse);
        }
    }

    void Post(const std::wstring& json)
    {
        try {
            m_web.PostWebMessageAsJson(json);
        } catch (...) {
        }
    }

    // A page that stops answering takes the pointer with it (the page draws it): load it again. Once with Reload; if
    // it is still stuck, its page process is ended, and the "page process ended" report loads it again.
    void OnProcessFailed(CoreWebView2ProcessFailedKind kind)
    {
        if (!m_web || m_quitting) return;
        try {
            if (kind == CoreWebView2ProcessFailedKind::RenderProcessUnresponsive) {
                ULONGLONG now = GetTickCount64();
                if (m_reloadAt && now - m_reloadAt < 60000) {
                    Log(L"page still not responding after loading it again: ending its page process");
                    EndPageProcesses();
                } else {
                    Log(L"page not responding: loading it again");
                    m_reloadAt = now;
                    m_recovered = true;
                    m_web.Reload();
                }
            } else if (kind == CoreWebView2ProcessFailedKind::RenderProcessExited) {
                Log(L"page process ended: loading the page again");
                m_reloadAt = GetTickCount64();
                m_recovered = true;
                m_web.Reload();
            } else if (kind == CoreWebView2ProcessFailedKind::BrowserProcessExited) {
                Log(L"the browser itself closed: back to Game Vault's WEB menu");
                m_quitting = true;
                QuitTo(L"gamevault:?from=webmenu");
            }
        } catch (hresult_error const& e) {
            Log(L"could not recover the page: " + std::wstring(e.message()));
        }
    }

    void EndPageProcesses()
    {
        int ended = 0;
        try {
            for (auto const& p : m_env.GetProcessInfos()) {
                if (p.Kind() != CoreWebView2ProcessKind::Renderer) continue;
                HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, (DWORD)p.ProcessId());
                if (!h) { Log(L"page process " + std::to_wstring(p.ProcessId()) + L" could not be opened: " + std::to_wstring(GetLastError())); continue; }
                if (TerminateProcess(h, 1)) ended++;
                CloseHandle(h);
            }
        } catch (hresult_error const& e) {
            Log(L"page processes not listed: " + std::wstring(e.message()));
        }
        Log(L"page processes ended: " + std::to_wstring(ended));
        if (!ended) {   // nothing could be ended: a fresh start of the same page from Game Vault
            m_recovered = true;
            m_web.Navigate(std::wstring(m_web.Source()));
        }
    }

    // 12-26: Discord asks for hundreds of files at once. Each one waiting for the page holds memory the console has
    // little of, and the browser then drops them by the hundred (net::ERR_INSUFFICIENT_RESOURCES / ERR_ABORTED): a
    // white page or missing pictures. Its files wait here and go out a few at a time, the next when one is done.
    struct Out { std::wstring id; ULONGLONG at; };
    std::vector<Out> m_out;
    std::deque<std::pair<std::wstring, std::wstring>> m_wait;   // the paused request, its network id
    size_t m_waitMost = 0, m_sent = 0, m_late = 0;
    static constexpr size_t kAtOnce = 24;

    static std::wstring JsonText(const std::wstring& j, const wchar_t* name)
    {
        std::wstring k = std::wstring(L"\"") + name + L"\":\"";
        size_t p = j.find(k);
        if (p == std::wstring::npos) return L"";
        p += k.size();
        size_t e = j.find(L'"', p);
        return e == std::wstring::npos ? L"" : j.substr(p, e - p);
    }

    void StartQueue()
    {
        const auto done = [this](auto&&, CoreWebView2DevToolsProtocolEventReceivedEventArgs const& a) {
            std::wstring id = JsonText(std::wstring(a.ParameterObjectAsJson()), L"requestId");
            for (size_t i = 0; i < m_out.size(); i++)
                if (m_out[i].id == id) {
                    m_out.erase(m_out.begin() + i);
                    break;
                }
            SendWaiting();
        };
        m_web.GetDevToolsProtocolEventReceiver(L"Network.loadingFinished").DevToolsProtocolEventReceived(done);
        m_web.GetDevToolsProtocolEventReceiver(L"Network.loadingFailed").DevToolsProtocolEventReceived(done);
        m_web.GetDevToolsProtocolEventReceiver(L"Fetch.requestPaused").DevToolsProtocolEventReceived(
            [this](auto&&, CoreWebView2DevToolsProtocolEventReceivedEventArgs const& a) {
                std::wstring j(a.ParameterObjectAsJson());
                m_wait.emplace_back(JsonText(j, L"requestId"), JsonText(j, L"networkId"));
                m_waitMost = (std::max)(m_waitMost, m_wait.size());
                SendWaiting();
            });
        m_web.CallDevToolsProtocolMethodAsync(L"Network.enable", L"{}");
        m_web.CallDevToolsProtocolMethodAsync(L"Fetch.enable",
            L"{\"patterns\":[{\"urlPattern\":\"https://discord.com/assets/*\"},{\"urlPattern\":\"https://cdn.discordapp.com/*\"}]}");
    }

    void SendWaiting()
    {
        ULONGLONG now = GetTickCount64();
        while (!m_wait.empty() && m_out.size() < kAtOnce) {
            auto [id, net] = m_wait.front();
            m_wait.pop_front();
            if (!net.empty()) m_out.push_back({ net, now });
            m_sent++;
            try {
                m_web.CallDevToolsProtocolMethodAsync(L"Fetch.continueRequest", L"{\"requestId\":\"" + id + L"\"}");
            } catch (...) {
            }
        }
        if (m_wait.empty() && m_waitMost > kAtOnce) {
            Log(L"files in line: " + std::to_wstring(m_waitMost) + L" at most, " + std::to_wstring(m_sent) + L" sent, " +
                std::to_wstring(m_late) + L" given up on");
            m_waitMost = 0;
        }
    }

    // a file that never says it is done gives its place away after 8 s
    void QueueCheck()
    {
        if (m_out.empty()) return;
        ULONGLONG now = GetTickCount64();
        size_t had = m_out.size();
        m_out.erase(std::remove_if(m_out.begin(), m_out.end(), [&](const Out& o) { return now - o.at > 8000; }), m_out.end());
        m_late += had - m_out.size();
        if (had != m_out.size()) SendWaiting();
    }

    // Every 10 s the page says it is alive. Silent for 35 s while on screen (and the browser has not said so itself):
    // handled as "not responding". Off screen or behind the console's keyboard, pages may pause: not counted.
    void SilentCheck()
    {
        if (!m_web || !m_aliveAt || !m_active || !m_visible) return;
        if (GetTickCount64() - m_aliveAt > 35000) {
            Log(L"page silent for 35 s while on screen");
            m_aliveAt = GetTickCount64();   // the next check is 35 s after this one
            OnProcessFailed(CoreWebView2ProcessFailedKind::RenderProcessUnresponsive);
        }
    }

    void Toast(const std::wstring& text) { Post(L"{\"toast\":\"" + text + L"\"}"); }

    void AnnounceMode()
    {
        if (m_duke && m_gameMode) Toast(L"Game controls. View = pointer. Hold View + Menu = Game Vault");
        else if (m_gameMode) Toast(L"Game controls. View = pointer");
        else Toast(L"Pointer: left stick, A click, B back, X full screen. View = game controls");
    }

    void SendKey(const Key& k, bool down)
    {
        // location tells the left and right Ctrl / Shift apart (Duke: right Ctrl fires, left Ctrl crouches)
        const int location = wcsstr(k.code, L"Arrow") ? 0 : wcsstr(k.code, L"Left") ? 1 : wcsstr(k.code, L"Right") ? 2 : 0;
        wchar_t j[256];
        swprintf(j, 256, L"{\"type\":\"%s\",\"key\":\"%s\",\"code\":\"%s\",\"windowsVirtualKeyCode\":%d,"
                         L"\"nativeVirtualKeyCode\":%d,\"location\":%d%s%s%s}",
                 down ? (k.text ? L"keyDown" : L"rawKeyDown") : L"keyUp", k.key, k.code, k.vk, k.vk, location,
                 down && k.text ? L",\"text\":\"" : L"", down && k.text ? k.text : L"", down && k.text ? L"\"" : L"");
        if (m_firstKey) {
            m_firstKey = false;
            Log(L"controller: first key " + std::wstring(k.code));
        }
        if (TestFlag("nocdp")) return;
        try {
            m_web.CallDevToolsProtocolMethodAsync(L"Input.dispatchKeyEvent", j);
        } catch (...) {
        }
    }

    // a white arrow with a dark edge, its tip at 0,0
    void MakePointer(Windows::UI::Composition::ContainerVisual const& all)
    {
        try {
            com_ptr<ID2D1Factory> factory;
            check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.put()));
            com_ptr<ID2D1PathGeometry> path;
            check_hresult(factory->CreatePathGeometry(path.put()));
            com_ptr<ID2D1GeometrySink> sink;
            check_hresult(path->Open(sink.put()));
            const D2D1_POINT_2F rest[] = { { 2, 30 }, { 9, 23.5f }, { 13.5f, 34 }, { 18.5f, 32 }, { 14, 21.5f }, { 23, 21.5f } };
            sink->BeginFigure({ 2, 2 }, D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLines(rest, 6);
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            check_hresult(sink->Close());
            auto arrow = make_self<ArrowPath>();
            arrow->m_geometry = path;
            auto shape = m_comp.CreateSpriteShape(
                m_comp.CreatePathGeometry(Windows::UI::Composition::CompositionPath(*arrow)));
            shape.FillBrush(m_comp.CreateColorBrush({ 255, 255, 255, 255 }));
            shape.StrokeBrush(m_comp.CreateColorBrush({ 255, 20, 22, 28 }));
            shape.StrokeThickness(2.0f);
            shape.StrokeLineJoin(Windows::UI::Composition::CompositionStrokeLineJoin::Round);
            auto v = m_comp.CreateShapeVisual();
            v.Size({ 28, 38 });
            v.Scale({ 1.35f, 1.35f, 1 });   // seen from the couch
            v.Shapes().Append(shape);
            v.IsVisible(false);
            all.Children().InsertAtTop(v);
            m_pointer = v;
            Log(L"pointer: drawn above the page");
        } catch (hresult_error const& e) {
            m_pointer = nullptr;
            Log(L"pointer: drawn by the page (" + std::wstring(e.message()) + L")");
        }
    }

    void ShowPointer()
    {
        if (!m_pointer) {
            wchar_t msg[64];
            swprintf(msg, 64, L"{\"cx\":%.0f,\"cy\":%.0f}", m_cx, m_cy);
            Post(msg);
            return;
        }
        m_pointer.Offset({ m_cx - 2.7f, m_cy - 2.7f, 0 });
        if (!m_pointerShown) m_pointer.IsVisible(true);
        m_pointerShown = GetTickCount64();
    }

    void HidePointer()
    {
        if (!m_pointer) {
            Post(L"{\"hide\":1}");
        } else if (m_pointerShown) {
            m_pointer.IsVisible(false);
            m_pointerShown = 0;
        }
    }

    // every turn: what waited behind a busy page, and the pointer gone after 6 s without a move
    void PointerTick()
    {
        const ULONGLONG now = GetTickCount64();
        if (now < m_circleUntil) {
            LARGE_INTEGER second;
            QueryPerformanceFrequency(&second);
            m_movedAt -= second.QuadPart / 60;   // (Pad has just been here)
            MovePointer(cos(now / 400.0), sin(now / 400.0));
        }
        if (m_pointer && m_pointerShown && now - m_pointerShown > 6000) HidePointer();
        if (!m_web) return;
        // (no answer in 2 s: the page went away with it)
        if (m_moveBusy && now - m_moveSent > 2000) m_moveBusy = false;
        if (m_wheelBusy && now - m_wheelSent > 2000) m_wheelBusy = false;
        if (m_moveWaits && !m_moveBusy) {
            m_moveWaits = false;
            SendMouse(L"mouseMoved");
        }
        if (m_wheelWaits && !m_wheelBusy) {
            const int sum = (std::min)(900, (std::max)(-900, m_wheelSum));
            m_wheelWaits = false;
            m_wheelSum = 0;
            if (sum) SendMouse(L"mouseWheel", sum);
        }
    }

    void SendMouse(const wchar_t* type, int wheel = 0)
    {
        const bool move = !wheel && wcscmp(type, L"mouseMoved") == 0;
        if (move && m_moveBusy) {
            m_moveWaits = true;
            return;
        }
        if (wheel && m_wheelBusy) {
            m_wheelWaits = true;
            m_wheelSum += wheel;
            return;
        }
        bool button = wcscmp(type, L"mousePressed") == 0 || wcscmp(type, L"mouseReleased") == 0;
        wchar_t j[256];
        if (wheel) {
            swprintf(j, 256, L"{\"type\":\"mouseWheel\",\"x\":%.0f,\"y\":%.0f,\"deltaX\":0,\"deltaY\":%d}", m_cx, m_cy, wheel);
        } else {
            swprintf(j, 256, L"{\"type\":\"%s\",\"x\":%.0f,\"y\":%.0f,\"button\":\"%s\",\"buttons\":%d,\"clickCount\":%d}",
                     type, m_cx, m_cy, button || m_click ? L"left" : L"none", m_click ? 1 : 0, button ? 1 : 0);
        }
        if (TestFlag("nocdp")) return;
        try {
            auto call = m_web.CallDevToolsProtocolMethodAsync(L"Input.dispatchMouseEvent", j);
            if (move) {
                m_moveBusy = true;
                const ULONGLONG at = m_moveSent = GetTickCount64();
                call.Completed([this, at](auto&&, auto&&) {
                    if (at != m_moveSent) return;
                    m_moveBusy = false;
                    const ULONGLONG took = GetTickCount64() - at;
                    if (took > 250 && m_slowPages++ < 20) Log(L"pointer: the page took " + std::to_wstring(took) + L" ms for a move");
                });
            } else if (wheel) {
                m_wheelBusy = true;
                const ULONGLONG at = m_wheelSent = GetTickCount64();
                call.Completed([this, at](auto&&, auto&&) { if (at == m_wheelSent) m_wheelBusy = false; });
            }
        } catch (...) {
        }
    }

    void SetKeys(uint32_t bits)
    {
        for (size_t i = 0; i < m_keys.second; i++) {
            const Key& k = m_keys.first[i];
            bool on = (bits & k.bit) != 0, was = (m_down & k.bit) != 0;
            if (on != was) SendKey(k, on);
        }
        m_down = bits;
    }

    void ReleaseAll()
    {
        if (!m_web) return;
        SetKeys(0);
        if (m_click) {
            m_click = false;
            SendMouse(L"mouseReleased");
        }
    }

    uint32_t DukeBits(GamepadReading const& r, uint32_t b)
    {
        const double t = 0.35;
        const auto on = [](bool c, int n) { return c ? 1u << n : 0u; };
        return on(r.LeftThumbstickY > t, 0) | on(r.LeftThumbstickY < -t, 1) |
               on(r.LeftThumbstickX < -t, 2) | on(r.LeftThumbstickX > t, 3) |
               on(b & 64, 4) | on(b & 128, 5) | on(b & 256, 6) | on(b & 512, 7) |
               on(r.RightTrigger > 0.4, 8) | on(r.LeftTrigger > 0.4, 9) |
               on(b & 4, 10) | on(b & 8, 11) | on(b & 16, 12) | on(b & 32, 13) | on(b & 1, 14) |
               on(b & 1024, 15) | on(b & 2048, 16);
    }

    // right stick = mouse look: small movements for aiming, quick at full tilt
    void SendLook(double sx, double sy)
    {
        const double dead = 0.12;
        double x = fabs(sx) > dead ? sx : 0, y = fabs(sy) > dead ? sy : 0;
        if (!x && !y) return;
        int dx = (int)(x * fabs(x) * 26), dy = (int)(-y * fabs(y) * 16);
        if (!dx && !dy) return;
        wchar_t msg[64];
        swprintf(msg, 64, L"{\"look\":[%d,%d]}", dx, dy);
        Post(msg);
    }

    void MovePointer(double sx, double sy)
    {
        const double dead = 0.15;
        double mx = fabs(sx) > dead ? sx : 0, my = fabs(sy) > dead ? sy : 0;
        // the same speed when this loop is held up
        LARGE_INTEGER now, second;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&second);
        const double turns = (std::min)(4.0, (now.QuadPart - m_movedAt) * 60.0 / second.QuadPart);
        m_movedAt = now.QuadPart;
        if (!mx && !my) return;
        Rect w = m_window.Bounds();
        if (m_cx < 0) m_cx = w.Width / 2, m_cy = w.Height / 2;
        double big = (std::max)(fabs(mx), fabs(my)), len = sqrt(mx * mx + my * my);
        float speed = (float)((2.0 + 18.0 * big * big) * turns);   // slow enough near the centre to hit small links
        m_cx = (std::min)(w.Width - 1, (std::max)(0.f, m_cx + (float)(mx / len) * speed));
        m_cy = (std::min)(w.Height - 1, (std::max)(0.f, m_cy - (float)(my / len) * speed));
        ShowPointer();
        SendMouse(L"mouseMoved");
    }

    void SetClick(bool click)
    {
        if (click == m_click) return;
        Rect w = m_window.Bounds();
        if (m_cx < 0) m_cx = w.Width / 2, m_cy = w.Height / 2;
        m_click = click;
        SendMouse(click ? L"mousePressed" : L"mouseReleased");
    }

    // the controller as the page's gamepad, in the standard layout's order
    void SendPadToPage(GamepadReading const& r, uint32_t b)
    {
        std::wstring j = L"{\"p\":{\"a\":[";
        wchar_t n[32];
        swprintf(n, 32, L"%.2f,%.2f,%.2f,%.2f", r.LeftThumbstickX, -r.LeftThumbstickY, r.RightThumbstickX, -r.RightThumbstickY);
        j += n;
        j += L"],\"v\":[";
        const auto bit = [&](uint32_t m) { return (b & m) ? 1 : 0; };
        swprintf(n, 32, L"%d,%d,%d,%d,%d,%d,", bit(4), bit(8), bit(16), bit(32), bit(1024), bit(2048));
        j += n;
        swprintf(n, 32, L"%.2f,%.2f,", r.LeftTrigger, r.RightTrigger);
        j += n;
        swprintf(n, 32, L"0,%d,%d,%d,", bit(1), bit(4096), bit(8192));
        j += n;
        swprintf(n, 32, L"%d,%d,%d,%d,0]}}", bit(64), bit(128), bit(256), bit(512));
        j += n;
        if (j != m_lastPad) {
            m_lastPad = j;
            Post(j);
        }
    }

    // X (pointer mode): the page's biggest video or player fills the screen, X again brings the page back. Players
    // asked for it for TV sites (MyRetroTvs, Discord 11-25) whose full-screen button is small or wants a keyboard
    // key. Run through DevTools as a user gesture, the way a click is, so the page lets it go full screen. The
    // player is an <iframe> on many sites (YouTube embeds): the page itself may put its own iframe full screen.
    void FullScreen()
    {
        static const wchar_t kScript[] =
            L"(()=>{const d=document;"
            L"if(d.fullscreenElement){d.exitFullscreen();return 'off';}"
            L"let best=null,area=0;"
            L"for(const e of d.querySelectorAll('video,iframe,canvas,embed,object')){"
            L"const r=e.getBoundingClientRect();const a=r.width*r.height;"
            L"if(r.width>=160&&r.height>=90&&a>area&&getComputedStyle(e).visibility!=='hidden'){best=e;area=a;}}"
            L"const t=best||d.documentElement;"
            L"(t.requestFullscreen||t.webkitRequestFullscreen).call(t);"
            L"return 'on '+t.tagName;})()";
        // the script holds no double quote or backslash, so it goes into the JSON as it is
        std::wstring j = L"{\"expression\":\"" + std::wstring(kScript) + L"\",\"userGesture\":true,\"returnByValue\":true}";
        m_web.CallDevToolsProtocolMethodAsync(L"Runtime.evaluate", j).Completed(
            [](auto const& op, winrt::Windows::Foundation::AsyncStatus s) {
                std::wstring r = s == winrt::Windows::Foundation::AsyncStatus::Completed ? std::wstring(op.GetResults()) : L"(no answer)";
                Log(L"X: full screen: " + r.substr(0, 200));
            });
    }

    // Test hook: LocalState\web_press.txt (put there through the Device Portal) holding "X" presses X once, so the
    // full-screen button can be checked without a controller. The file is removed after it is read.
    ULONGLONG m_pressCheck = 0, m_circleUntil = 0;
    int m_slowPages = 0;
    void PressHook()
    {
        ULONGLONG now = GetTickCount64();
        if (now - m_pressCheck < 1000 || !m_web) return;
        m_pressCheck = now;
        std::wstring p = std::wstring(ApplicationData::Current().LocalFolder().Path()) + L"\\web_press.txt";
        FILE* f = _wfopen(p.c_str(), L"rb");
        if (!f) return;
        char c = 0;
        fread(&c, 1, 1, f);
        fclose(f);
        _wremove(p.c_str());
        if (c == 'X' || c == 'x') FullScreen();
        if (c == 'M') m_circleUntil = now + 6000;   // the pointer goes round for 6 s
    }

    void Pad()
    {
        auto pads = Gamepad::Gamepads();
        if (pads.Size() == 0) return;
        // Every controller counts, whichever one is in the player's hands: buttons together, the stick pushed furthest.
        GamepadReading r = pads.GetAt(0).GetCurrentReading();
        for (uint32_t i = 1; i < pads.Size(); i++) {
            GamepadReading o = pads.GetAt(i).GetCurrentReading();
            r.Buttons = r.Buttons | o.Buttons;
            if (fabs(o.LeftThumbstickX) > fabs(r.LeftThumbstickX)) r.LeftThumbstickX = o.LeftThumbstickX;
            if (fabs(o.LeftThumbstickY) > fabs(r.LeftThumbstickY)) r.LeftThumbstickY = o.LeftThumbstickY;
            if (fabs(o.RightThumbstickX) > fabs(r.RightThumbstickX)) r.RightThumbstickX = o.RightThumbstickX;
            if (fabs(o.RightThumbstickY) > fabs(r.RightThumbstickY)) r.RightThumbstickY = o.RightThumbstickY;
            if (o.LeftTrigger > r.LeftTrigger) r.LeftTrigger = o.LeftTrigger;
            if (o.RightTrigger > r.RightTrigger) r.RightTrigger = o.RightTrigger;
        }
        uint32_t b = (uint32_t)r.Buttons;
        const uint32_t combo = (uint32_t)(GamepadButtons::View | GamepadButtons::Menu);
        if ((b & combo) == combo) {
            m_viewUsed = true;
            if (!m_comboSince) m_comboSince = GetTickCount64();
            if (!m_quitting && GetTickCount64() - m_comboSince > 1500) {
                m_quitting = true;
                Log(L"View + Menu: back to Game Vault");
                QuitTo(L"gamevault:?from=web");
            }
            return;
        }
        m_comboSince = 0;
        // Game Vault 12-07 (bizzle6791 10-28: one combo back to Game Vault in every emulator): Menu + LB + RB, 2 s
        {
            static ULONGLONG quickSince = 0;
            const uint32_t quick = (uint32_t)(GamepadButtons::Menu | GamepadButtons::LeftShoulder | GamepadButtons::RightShoulder);
            if ((b & quick) == quick) {
                if (!quickSince) quickSince = GetTickCount64();
                if (!m_quitting && GetTickCount64() - quickSince > 2000) {
                    m_quitting = true;
                    Log(L"Menu + LB + RB: back to Game Vault");
                    QuitTo(L"gamevault:?from=web");
                }
                return;
            }
            quickSince = 0;
        }
        if (!m_web) return;
        // View alone, on letting go: pointer <-> game controls
        bool view = (b & 2) != 0;
        if (m_viewWas && !view && !m_viewUsed) {
            ReleaseAll();
            m_gameMode = !m_gameMode;
            m_keys = !m_gameMode ? Table(kBrowse) : m_duke ? Table(kDuke) : Table(kGame);
            if (m_gameMode) HidePointer();
            AnnounceMode();
            m_viewWas = false;
            m_btnWas = b;
            return;
        }
        if (!view) m_viewUsed = false;
        m_viewWas = view;

        if (m_gameMode && m_duke) {
            SetKeys(DukeBits(r, b));
            SendLook(r.RightThumbstickX, r.RightThumbstickY);
        } else if (m_gameMode) {
            const double t = 0.5;
            SetKeys((b & ~2u) | (r.LeftThumbstickY > t ? 64u : 0u) | (r.LeftThumbstickY < -t ? 128u : 0u) |
                    (r.LeftThumbstickX < -t ? 256u : 0u) | (r.LeftThumbstickX > t ? 512u : 0u));
            // a game holding the mouse gets the right stick as mouse look; otherwise it moves the pointer
            if (m_pageLocked) SendLook(r.RightThumbstickX, r.RightThumbstickY);
            else MovePointer(r.RightThumbstickX, r.RightThumbstickY);
            SetClick(r.RightTrigger > 0.5);
            SendPadToPage(r, b & ~2u);
        } else {
            SetKeys(b & ~2u);
            MovePointer(r.LeftThumbstickX, r.LeftThumbstickY);
            SetClick((b & 4) != 0 || r.RightTrigger > 0.5);
            // right stick scrolls
            double sy = r.RightThumbstickY;
            ULONGLONG now = GetTickCount64();
            if (fabs(sy) > 0.2 && now - m_scrollAt > 30) {
                m_scrollAt = now;
                Rect w = m_window.Bounds();
                if (m_cx < 0) m_cx = w.Width / 2, m_cy = w.Height / 2;
                SendMouse(L"mouseWheel", (int)(-sy * 90));
            }
            uint32_t pressed = b & ~m_btnWas;
            if (pressed & (8 | 1024)) {   // B, LB: the page before; on a site's first page from the WEB menu, back to it
                if (m_web.CanGoBack()) {
                    m_web.GoBack();
                } else if (m_browse && (pressed & 8) && !m_quitting) {
                    m_quitting = true;
                    Log(L"B on the first page: back to Game Vault's WEB menu");
                    QuitTo(L"gamevault:?from=webmenu");
                    return;
                }
            }
            if (pressed & 2048) { if (m_web.CanGoForward()) m_web.GoForward(); }   // RB
            if (pressed & 32) m_web.Reload();                                      // Y
            if (pressed & 16) FullScreen();                                        // X
        }
        m_btnWas = b;
    }

    void Run()
    {
        m_window.Activate();
        CoreDispatcher d = m_window.Dispatcher();
        while (!m_quitting) {
            d.ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
            Pad();
            PointerTick();
            PressHook();
            SilentCheck();
            QueueCheck();
            Sleep(16);
        }
    }
};

} // namespace

// WebView2 loads some Windows functions on first use that the Xbox does not have: a missing one raises 0xC06D007F with
// a DelayLoadInfo, and we answer with a stand-in that reports success (Flash, dump 2026-10-27).
BOOL WINAPI DoneStandIn() { return TRUE; }
extern "C" __declspec(dllimport) PVOID WINAPI AddVectoredExceptionHandler(ULONG, PVECTORED_EXCEPTION_HANDLER);

LONG WINAPI DelayLoadStandIn(EXCEPTION_POINTERS* e)
{
    DWORD code = e->ExceptionRecord->ExceptionCode;
    if ((code != VcppException(ERROR_SEVERITY_ERROR, ERROR_PROC_NOT_FOUND) &&
         code != VcppException(ERROR_SEVERITY_ERROR, ERROR_MOD_NOT_FOUND)) ||
        e->ExceptionRecord->NumberParameters < 1)
        return EXCEPTION_CONTINUE_SEARCH;
    auto* dli = reinterpret_cast<DelayLoadInfo*>(e->ExceptionRecord->ExceptionInformation[0]);
    char what[160];
    snprintf(what, sizeof(what), "%s!%s", dli->szDll ? dli->szDll : "?",
             dli->dlp.fImportByName ? dli->dlp.szProcName : "(ordinal)");
    Log(L"not on the Xbox, stand-in used: " + std::wstring(what, what + strlen(what)));
    dli->pfnCur = reinterpret_cast<FARPROC>(DoneStandIn);
    return EXCEPTION_CONTINUE_EXECUTION;
}

LONG WINAPI LastChance(EXCEPTION_POINTERS* e)
{
    wchar_t msg[128];
    swprintf(msg, 128, L"CRASH %08X at %p", (unsigned)e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
    Log(msg);
    RunState("crashed");
    return EXCEPTION_CONTINUE_SEARCH;
}

int __stdcall wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    SetUnhandledExceptionFilter(LastChance);
    AddVectoredExceptionHandler(1, DelayLoadStandIn);
    init_apartment();   // CoreApplication::Run makes the window's thread itself: this one stays multithreaded
    if (g_base && g_base->version >= 2 && g_base->set_crash_filter)   // Windows skips a filter in this module then
        g_base->set_crash_filter([](void* p) -> long { return LastChance(static_cast<EXCEPTION_POINTERS*>(p)); });
    RunState("running");
    if (g_base && g_base->version >= 2 && g_base->mark_good)
        std::thread([] { Sleep(45000); g_base->mark_good(); }).detach();
    Log(L"Game Vault · Web starting");
    if (g_base && g_base->version >= 2 && g_base->top_version)
        Log(L"version " + std::wstring(g_base->top_version) + L" (" + g_base->top_from + L")");
    try {
        CoreApplication::Run(make<App>());
    } catch (hresult_error const& e) {
        Log(L"could not start: " + std::wstring(e.message()));
    }
    return 0;
}

extern "C" __declspec(dllexport) int WebTopMain(const WebBaseApi* api)
{
    g_base = api;
    return wWinMain(nullptr, nullptr, nullptr, 0);
}
