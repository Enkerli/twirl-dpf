/*
 * Twirl's page on Windows: the same class as TwirlPage.hpp's (X11), with
 * DPF's web view (WebView2, through choc) and Win32 windows.
 *
 * As on Linux, the plugin owns the page: it lives in a hidden window of its
 * own from activate() to the end, so Twirl's clock, loops and sheet go on
 * while no window is open. The UI, when it opens, moves the page's window
 * into its own (SetParent) and moves it back before it closes.
 *
 * One thread does everything that touches the web view: creating it, pumping
 * its messages (WebView2 runs on a thread with a message loop), running
 * JavaScript, resizing, destroying. Moving the window in and out happens on
 * the caller's thread; Windows sends the moves' messages to the page's
 * thread and waits for them, so that thread never blocks on a lock the
 * caller may hold (fMoveMutex is only tried there, never waited for).
 *
 * WebView2 slows a page it thinks is hidden: its timers, and an AudioContext
 * that hasn't been started by a click. Twirl's clock is a Worker timed by an
 * AudioContext, and its window is often closed, so the browser gets the
 * flags that keep it running (as Linux's Chromium gets autoplay).
 */

#ifndef TWIRL_PAGE_WIN32_HPP_INCLUDED
#define TWIRL_PAGE_WIN32_HPP_INCLUDED

#include "DistrhoUtils.hpp"
#include "extra/String.hpp"

#define DISTRHO_WEB_VIEW_HPP_INCLUDED
#define WEB_VIEW_NAMESPACE DISTRHO_NAMESPACE
#define WEB_VIEW_DISTRHO_NAMESPACE
START_NAMESPACE_DISTRHO
#include "extra/WebViewImpl.hpp"
END_NAMESPACE_DISTRHO

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

START_NAMESPACE_DISTRHO

class TwirlPage
{
public:
    struct Listener {
        virtual ~Listener() {}
        /** A message from the page ("setstate key value", "sendnote c n v"), on the page's thread. */
        virtual void pageMessage(char* msg) = 0;
        /** Every 10 ms on the page's thread, once the page is up. */
        virtual void pageIdle() = 0;
    };

    static constexpr uint kWidth = 1100, kHeight = 720;

    TwirlPage(Listener& listener) : fListener(listener) {}

    ~TwirlPage()
    {
        fQuit = true;
        if (fThread.joinable())
            fThread.join();
    }

    /** Start the page (once). `js` runs before the page's own. */
    void start(const char* const url, const std::string& js = std::string())
    {
        if (fThread.joinable())
            return;
        fUrl = url;
        fInitialJS = js;
        fThread = std::thread([this] { run(); });
    }

    bool ready() const noexcept { return fReady.load(); }

    /** Run some JavaScript in the page (any thread; run on the page's). */
    void evaluate(const std::string& js)
    {
        const std::lock_guard<std::mutex> lock(fJSMutex);
        fJS.push_back(js);
    }

    /** Show the page in `window` (the UI's, an HWND), at its size. */
    void attach(const uintptr_t window, const uint width, const uint height)
    {
        const std::lock_guard<std::mutex> lock(fMoveMutex);
        fTarget = window;
        fWidth = width;
        fHeight = height;
        fResize = true;
        if (const HWND page = fPageWindow.load())
            moveTo(page, reinterpret_cast<HWND>(window), width, height);
    }

    /** Take the page back from the UI's window; done when this returns. */
    void detach()
    {
        const std::lock_guard<std::mutex> lock(fMoveMutex);
        if (const HWND page = fPageWindow.load())
            if (fTarget != 0)
                moveTo(page, fHidden.load(), fWidth, fHeight);
        fTarget = 0;
    }

    void resize(const uint width, const uint height)
    {
        fWidth = width;
        fHeight = height;
        fResize = true;
    }

private:
    Listener& fListener;
    String fUrl;
    std::string fInitialJS;      // before the page's own (the plugin's files, TwirlFiles.hpp)
    std::thread fThread;
    std::atomic<bool> fQuit { false }, fReady { false }, fResize { false };
    std::atomic<uint> fWidth { kWidth }, fHeight { kHeight };

    std::mutex fJSMutex;
    std::vector<std::string> fJS;

    std::mutex fMoveMutex;                // around moving the page's window (callers; tried only on the page's thread)
    std::atomic<HWND> fHidden { nullptr };     // the window it lives in when no UI is open
    std::atomic<HWND> fPageWindow { nullptr }; // the web view's own window
    uintptr_t fTarget = 0;                // the UI's window, while one is open

    /** An environment variable set (or added to) while in scope, then put back. */
    struct EnvFor {
        const wchar_t* const name;
        bool had;
        std::wstring was;

        EnvFor(const wchar_t* const n, const wchar_t* const value) : name(n)
        {
            wchar_t buf[4096];
            const DWORD len = GetEnvironmentVariableW(name, buf, 4096);
            had = len > 0 && len < 4096;
            was = had ? std::wstring(buf, len) : std::wstring();
            const std::wstring now = had ? was + L" " + value : std::wstring(value);
            SetEnvironmentVariableW(name, now.c_str());
        }

        ~EnvFor()
        {
            SetEnvironmentVariableW(name, had ? was.c_str() : nullptr);
        }
    };

    static void messageCallback(void* const arg, char* const msg)
    {
        // A press giving the page the keyboard is DPF's X11 affair (patch
        // 0003); WebView2 takes the keyboard on a click by itself.
        if (std::strcmp(msg, "__dpf_focus") == 0)
            return;
        static_cast<TwirlPage*>(arg)->fListener.pageMessage(msg);
    }

    // On the caller's thread. The page's thread answers the messages this sends.
    static void moveTo(const HWND page, const HWND parent, const uint width, const uint height)
    {
        if (parent == nullptr)
            return;
        SetParent(page, parent);
        SetWindowPos(page, nullptr, 0, 0, static_cast<int>(width), static_cast<int>(height),
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }

    static void pump()
    {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    void run()
    {
        // A plain window, never shown, off the taskbar and Alt-Tab.
        const HWND hidden = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"Twirl",
                                            WS_POPUP | WS_CLIPCHILDREN, 0, 0, kWidth, kHeight,
                                            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (hidden == nullptr)
        {
            d_stderr("twirl: no window for the page");
            return;
        }
        fHidden = hidden;

        // What DPF's own web view UI gives a page (sendNote, setState).
        WebViewOptions options(messageCallback, this);
        const std::string initialJS = std::string()
            + "window.setState = function(key, value){ postMessage('setstate ' + key + ' ' + value) };"
            + "window.sendNote = function(channel, note, velocity){ postMessage('sendnote ' + channel + ' ' + note + ' ' + velocity) };"
            + fInitialJS;
        options.initialJS = initialJS.c_str();

        // Read by WebView2 when its browser starts (in webViewCreate), set
        // for that alone and put back: sound and timers that don't wait for
        // a click or a window on screen.
        WebViewHandle webview;
        {
            const EnvFor flags(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS",
                               L"--autoplay-policy=no-user-gesture-required"
                               L" --disable-background-timer-throttling"
                               L" --disable-backgrounding-occluded-windows"
                               L" --disable-renderer-backgrounding");
            webview = webViewCreate(fUrl, reinterpret_cast<uintptr_t>(hidden), kWidth, kHeight, 1.0, options);
        }
        if (webview == nullptr)
        {
            d_stderr("twirl: the page didn't start (is the WebView2 Runtime installed?)");
            fHidden = nullptr;
            DestroyWindow(hidden);
            return;
        }

        // The web view's own window, which DPF has put inside the hidden one;
        // into the UI's at once if one opened while it was starting.
        if (const HWND page = GetWindow(hidden, GW_CHILD))
        {
            while (! fQuit)
            {
                if (fMoveMutex.try_lock())
                {
                    fPageWindow = page;
                    if (fTarget != 0)
                        moveTo(page, reinterpret_cast<HWND>(fTarget), fWidth, fHeight);
                    fMoveMutex.unlock();
                    break;
                }
                pump();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        fReady = true;

        while (! fQuit)
        {
            pump();
            webViewIdle(webview);

            std::vector<std::string> js;
            {
                const std::lock_guard<std::mutex> lock(fJSMutex);
                js.swap(fJS);
            }
            for (const std::string& s : js)
                webViewEvaluateJS(webview, s.c_str());

            if (fResize.exchange(false))
                webViewResize(webview, fWidth, fHeight, 1.0);

            fListener.pageIdle();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        fReady = false;
        // Out of any UI window first (a UI still open would otherwise keep it).
        for (;;)
        {
            if (fMoveMutex.try_lock())
            {
                if (const HWND page = fPageWindow.exchange(nullptr))
                    if (GetParent(page) != hidden)
                        SetParent(page, hidden);
                fTarget = 0;
                fMoveMutex.unlock();
                break;
            }
            pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        webViewDestroy(webview);
        fHidden = nullptr;
        DestroyWindow(hidden);
        pump();
    }
};

END_NAMESPACE_DISTRHO

#endif // TWIRL_PAGE_WIN32_HPP_INCLUDED
