/*
 * Twirl's page on Apple platforms (macOS, iPadOS): the same class as the
 * Linux one in TwirlPage.hpp, on WKWebView (TwirlPageApple.mm).
 *
 * As on Linux, the page belongs to the plugin, not to its window: it starts
 * when the plugin does and keeps playing with the window closed. Opening the
 * window adds the page's view to the host's (an NSView, or a UIView on the
 * iPad); closing it takes the view back out first. Everything that touches
 * the web view, the page's messages and the 10 ms idle all happen on the main
 * thread, one after the other, as they all happened on one thread on Linux.
 *
 * The page itself is built into the binary (apple/CMakeLists.txt): an iPad
 * extension has no plug-in folder to find it in.
 */

#ifndef TWIRL_PAGE_APPLE_HPP_INCLUDED
#define TWIRL_PAGE_APPLE_HPP_INCLUDED

#include "DistrhoUtils.hpp"

#include <cstdint>
#include <string>

START_NAMESPACE_DISTRHO

class TwirlPage
{
public:
    struct Listener {
        virtual ~Listener() {}
        /** A message from the page ("setstate key value", "sendnote c n v"), on the main thread. */
        virtual void pageMessage(char* msg) = 0;
        /** Every 10 ms on the main thread, once the page is up. */
        virtual void pageIdle() = 0;
    };

    static constexpr unsigned kWidth = 1100, kHeight = 720;

    explicit TwirlPage(Listener& listener);
    ~TwirlPage();

    /** Start the page (once). The URL is ignored: the page is built in. `js` runs before the page's own. */
    void start(const char* url, const std::string& js = std::string());

    bool ready() const noexcept;

    /** Run some JavaScript in the page (any thread; run on the main one). */
    void evaluate(const std::string& js);

    /** Show the page in `view` (the host's NSView or UIView), at its size. On the main thread. */
    void attach(uintptr_t view, unsigned width, unsigned height);

    /** Take the page back out of the host's view; done when this returns. On the main thread. */
    void detach();

    void resize(unsigned width, unsigned height);

    struct Impl;

private:
    Impl* const fImpl;
};

END_NAMESPACE_DISTRHO

#endif // TWIRL_PAGE_APPLE_HPP_INCLUDED
