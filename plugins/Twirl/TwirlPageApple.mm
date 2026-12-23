/*
 * Twirl's page on WKWebView (macOS and iPadOS). See TwirlPageApple.hpp.
 * Built with ARC.
 */

#include "TwirlPageApple.hpp"

#import <Foundation/Foundation.h>
#import <WebKit/WebKit.h>
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE
#import <UIKit/UIKit.h>
typedef UIView TwirlNativeView;
#else
#import <AppKit/AppKit.h>
typedef NSView TwirlNativeView;
#endif

#include <atomic>
#include <mutex>
#include <vector>

// The page, built in (apple/CMakeLists.txt makes this from music-suite's apps/twirl/index.html).
extern "C" const unsigned char twirl_page_html[];
extern "C" const unsigned int twirl_page_html_len;

namespace {
void onMain(void (^block)(void))
{
    if ([NSThread isMainThread])
        block();
    else
        dispatch_async(dispatch_get_main_queue(), block);
}
void onMainNow(void (^block)(void))
{
    if ([NSThread isMainThread])
        block();
    else
        dispatch_sync(dispatch_get_main_queue(), block);
}
}

@interface TwirlPageBridge : NSObject <WKScriptMessageHandler>
@property (nonatomic, assign) DISTRHO_NAMESPACE::TwirlPage::Listener* listener;
@end

@implementation TwirlPageBridge
- (void)userContentController:(WKUserContentController*)controller didReceiveScriptMessage:(WKScriptMessage*)message
{
    (void)controller;
    if (_listener == nullptr || ! [message.body isKindOfClass:[NSString class]])
        return;
    const char* const utf8 = [(NSString*)message.body UTF8String];
    if (utf8 == nullptr)
        return;
    std::vector<char> msg(utf8, utf8 + std::strlen(utf8) + 1);
    _listener->pageMessage(msg.data());
}
@end

std::string twirlAppGroupDir()
{
#if TARGET_OS_IPHONE && defined(TWIRL_APP_GROUP)
    static const std::string dir = [] {
        NSFileManager* const fm = NSFileManager.defaultManager;
        NSURL* const group = [fm containerURLForSecurityApplicationGroupIdentifier:@TWIRL_APP_GROUP];
        if (group == nil)
            return std::string();
        NSString* const shared = [group.path stringByAppendingPathComponent:@"Library/Application Support/Twirl"];
        // The first time: bring along what this app or AUv3 kept on its own
        // (before 2026-12-05, each had its own folder).
        NSString* const own = [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Application Support/Twirl"];
        if (! [fm fileExistsAtPath:shared])
        {
            [fm createDirectoryAtPath:[shared stringByDeletingLastPathComponent] withIntermediateDirectories:YES attributes:nil error:nil];
            if (! [fm fileExistsAtPath:own] || ! [fm copyItemAtPath:own toPath:shared error:nil])
                [fm createDirectoryAtPath:shared withIntermediateDirectories:YES attributes:nil error:nil];
        }
        return std::string(shared.fileSystemRepresentation);
    }();
    return dir;
#else
    return std::string();
#endif
}

START_NAMESPACE_DISTRHO

struct TwirlPage::Impl {
    Listener& listener;
    WKWebView* web = nil;
    TwirlPageBridge* bridge = nil;
    dispatch_source_t idle = nil;
    __weak TwirlNativeView* parent = nil;
    unsigned width = kWidth, height = kHeight;
    std::atomic<bool> ready { false }, started { false }, flushQueued { false };
    std::mutex jsMutex;
    std::vector<std::string> js;

    explicit Impl(Listener& l) : listener(l) {}

    void create(const std::string& initialJS)
    {
        bridge = [TwirlPageBridge new];
        bridge.listener = &listener;

        WKWebViewConfiguration* const config = [WKWebViewConfiguration new];
        // What DPF's web view UIs give a page: setState and sendNote, as messages.
        std::string js = std::string()
            + "window.setState = function(key, value){ webkit.messageHandlers.twirl.postMessage('setstate ' + key + ' ' + value) };"
            + "window.sendNote = function(channel, note, velocity){ webkit.messageHandlers.twirl.postMessage('sendnote ' + channel + ' ' + note + ' ' + velocity) };";
#if defined(TWIRL_APP_BUNDLE_ID)
        // In Twirl's own apps (not in AUM, a DAW and the like), no host clock
        // to follow: the page starts on its own (setHostSync, apps/twirl).
        // The iPad's app has Twirl's bundle id; the Mac's (clap-wrapper's
        // standalone) has it with ".standalone" after it.
        if ([NSBundle.mainBundle.bundleIdentifier isEqualToString:@TWIRL_APP_BUNDLE_ID]
            || [NSBundle.mainBundle.bundleIdentifier isEqualToString:@TWIRL_APP_BUNDLE_ID ".standalone"])
            js += "window.__twirlStandalone = true;";
#endif
        NSString* const bridgeJS = [NSString stringWithUTF8String:(js + initialJS).c_str()];
        [config.userContentController addScriptMessageHandler:bridge name:@"twirl"];
        [config.userContentController addUserScript:[[WKUserScript alloc] initWithSource:bridgeJS
                                                                           injectionTime:WKUserScriptInjectionTimeAtDocumentStart
                                                                        forMainFrameOnly:YES]];
        config.mediaTypesRequiringUserActionForPlayback = WKAudiovisualMediaTypeNone;
        // The page keeps Twirl's clock: it must not be slowed or suspended
        // while its view is in no window (the plugin's window closed).
        if (@available(macOS 14.0, iOS 17.0, *))
            config.preferences.inactiveSchedulingPolicy = WKInactiveSchedulingPolicyNone;

        web = [[WKWebView alloc] initWithFrame:CGRectMake(0, 0, width, height) configuration:config];
        if (@available(macOS 13.3, iOS 16.4, *))
            web.inspectable = YES; // Safari's Develop menu, for debugging
#if TARGET_OS_IPHONE
        web.scrollView.scrollEnabled = NO;
        web.scrollView.bounces = NO;
#endif
        NSString* const html = [[NSString alloc] initWithBytes:twirl_page_html
                                                        length:twirl_page_html_len
                                                      encoding:NSUTF8StringEncoding];
        [web loadHTMLString:html baseURL:[NSURL URLWithString:@"https://twirl.plugin/"]];
        ready = true;

        if (TwirlNativeView* const p = parent)
            show(p);

        idle = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
        dispatch_source_set_timer(idle, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_MSEC), 10 * NSEC_PER_MSEC, NSEC_PER_MSEC);
        Listener* const l = &listener;
        dispatch_source_set_event_handler(idle, ^{ l->pageIdle(); });
        dispatch_resume(idle);
        flush();
    }

    void show(TwirlNativeView* const p)
    {
        if (web == nil)
            return;
        [web removeFromSuperview];
        web.frame = p.bounds;
#if TARGET_OS_IPHONE
        web.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
#else
        web.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
#endif
        [p addSubview:web];
    }

    void flush()
    {
        flushQueued = false;
        if (web == nil)
            return;
        std::vector<std::string> todo;
        {
            const std::lock_guard<std::mutex> lock(jsMutex);
            todo.swap(js);
        }
        for (const std::string& s : todo)
            [web evaluateJavaScript:[NSString stringWithUTF8String:s.c_str()] completionHandler:nil];
    }
};

TwirlPage::TwirlPage(Listener& listener) : fImpl(new Impl(listener)) {}

TwirlPage::~TwirlPage()
{
    Impl* const impl = fImpl;
    impl->bridge.listener = nullptr;
    // The web view and its handlers go on the main thread; the listener is
    // gone from here on, so nothing calls into the plugin any more.
    onMainNow(^{
        if (impl->idle != nil)
            dispatch_source_cancel(impl->idle);
        [impl->web.configuration.userContentController removeScriptMessageHandlerForName:@"twirl"];
        [impl->web removeFromSuperview];
        impl->web = nil;
        delete impl;
    });
}

void TwirlPage::start(const char*, const std::string& js)
{
    if (fImpl->started.exchange(true))
        return;
    Impl* const impl = fImpl;
    const std::string initialJS = js;
    onMain(^{ impl->create(initialJS); });
}

bool TwirlPage::ready() const noexcept { return fImpl->ready.load(); }

void TwirlPage::evaluate(const std::string& js)
{
    {
        const std::lock_guard<std::mutex> lock(fImpl->jsMutex);
        fImpl->js.push_back(js);
    }
    if (! fImpl->flushQueued.exchange(true))
    {
        Impl* const impl = fImpl;
        dispatch_async(dispatch_get_main_queue(), ^{ impl->flush(); });
    }
}

void TwirlPage::attach(const uintptr_t view, const unsigned width, const unsigned height)
{
    Impl* const impl = fImpl;
    onMainNow(^{
        impl->width = width;
        impl->height = height;
        TwirlNativeView* const p = (__bridge TwirlNativeView*)reinterpret_cast<void*>(view);
        impl->parent = p;
        impl->show(p);
    });
}

void TwirlPage::detach()
{
    Impl* const impl = fImpl;
    onMainNow(^{
        impl->parent = nil;
        [impl->web removeFromSuperview];
    });
}

void TwirlPage::resize(const unsigned width, const unsigned height)
{
    Impl* const impl = fImpl;
    onMain(^{
        impl->width = width;
        impl->height = height;
        if (impl->web != nil && impl->parent == nil)
            impl->web.frame = CGRectMake(0, 0, width, height);
    });
}

END_NAMESPACE_DISTRHO
