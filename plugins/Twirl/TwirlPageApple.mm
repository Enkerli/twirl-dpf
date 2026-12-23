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

// ── Saving files (Keep, Save take, Download everything) ─────────────────────
// The page saves through window.claude.use("downloads") where it has it, and
// otherwise clicks an <a download> on a blob URL. WKWebView drops that click
// without a word, so on Apple platforms the page gets a "downloads" of its own
// (kSaveShim, below) that hands the file here: a Save dialog on the Mac, the
// share sheet on the iPad, as Consort's page does (ConsortPageApple.mm).

#if TARGET_OS_IPHONE
/** The nearest view controller up the responder chain: an AUv3 can't use UIApplication. */
static UIViewController* twirlHostController(UIView* view)
{
    for (UIResponder* r = view; r != nil; r = [r nextResponder])
        if ([r isKindOfClass:[UIViewController class]])
            return (UIViewController*)r;
    return nil;
}
#endif

@interface TwirlSaveHandler : NSObject <WKScriptMessageHandler>
@property (nonatomic, weak) WKWebView* web;
@end

@implementation TwirlSaveHandler
- (void)finish:(NSNumber*)saveId result:(NSString*)result
{
    WKWebView* const web = self.web;
    if (web == nil)
        return;
    NSString* const js = [NSString stringWithFormat:@"window.__twirlSaveDone && __twirlSaveDone(%ld, '%@')",
                                                    (long)saveId.integerValue, result];
    [web evaluateJavaScript:js completionHandler:nil];
}

- (void)userContentController:(WKUserContentController*)controller didReceiveScriptMessage:(WKScriptMessage*)message
{
    (void)controller;
    if (! [message.body isKindOfClass:[NSDictionary class]])
        return;
    NSDictionary* const body = (NSDictionary*)message.body;
    NSNumber* const saveId = [body[@"id"] isKindOfClass:[NSNumber class]] ? body[@"id"] : @0;
    NSString* name = [body[@"name"] isKindOfClass:[NSString class]] ? [body[@"name"] lastPathComponent] : nil;
    if (name.length == 0 || [name isEqualToString:@"/"] || [name hasPrefix:@"."])
        name = @"Twirl";
    NSData* const data = [body[@"data"] isKindOfClass:[NSString class]]
                       ? [[NSData alloc] initWithBase64EncodedString:body[@"data"] options:0] : nil;
    if (data == nil)
    {
        [self finish:saveId result:@"failed"];
        return;
    }
    WKWebView* const web = self.web;
#if TARGET_OS_IPHONE
    // Share sheets need a real file URL; the temporary folder is extension-safe.
    NSURL* const url = [NSURL fileURLWithPath:[NSTemporaryDirectory() stringByAppendingPathComponent:name]];
    UIViewController* const host = web != nil ? twirlHostController(web) : nil;
    if (host == nil || ! [data writeToURL:url atomically:YES])
    {
        [self finish:saveId result:@"failed"];
        return;
    }
    UIActivityViewController* const sheet = [[UIActivityViewController alloc] initWithActivityItems:@[ url ] applicationActivities:nil];
    __weak TwirlSaveHandler* const weakSelf = self;
    sheet.completionWithItemsHandler = ^(UIActivityType, BOOL completed, NSArray*, NSError*) {
        [weakSelf finish:saveId result:completed ? @"saved" : @"declined"];
    };
    // The iPad presents it as a popover, which needs an anchor or UIKit throws.
    if (UIPopoverPresentationController* const pop = sheet.popoverPresentationController)
    {
        pop.sourceView = web;
        pop.sourceRect = CGRectMake(web.bounds.size.width / 2.0, web.bounds.size.height / 2.0, 1.0, 1.0);
    }
    [host presentViewController:sheet animated:YES completion:nil];
#else
    NSSavePanel* const panel = [NSSavePanel savePanel];
    panel.nameFieldStringValue = name;
    panel.canCreateDirectories = YES;
    __weak TwirlSaveHandler* const weakSelf = self;
    void (^done)(NSModalResponse) = ^(NSModalResponse r) {
        if (r != NSModalResponseOK || panel.URL == nil)
            [weakSelf finish:saveId result:@"declined"];
        else
            [weakSelf finish:saveId result:[data writeToURL:panel.URL atomically:YES] ? @"saved" : @"failed"];
    };
    if (NSWindow* const w = web.window)
        [panel beginSheetModalForWindow:w completionHandler:done];
    else
        [panel beginWithCompletionHandler:done];
#endif
}
@end

// The page's "downloads", for its saveFile(): only where nothing else gave it
// window.claude (the page uses it for downloads alone). save() reads the blob as
// base64, hands it to TwirlSaveHandler and settles when the dialog closes:
// rejected with code "declined" when cancelled, which the page shows as "Not saved".
static const char* const kSaveShim = R"JS(
(function () {
  if (window.claude || !window.webkit || !webkit.messageHandlers.twirlSave) return;
  var pending = {}, next = 1;
  window.__twirlSaveDone = function (id, result) {
    var p = pending[id]; if (!p) return; delete pending[id];
    if (result === "saved") p.resolve(); else { var e = new Error(result); e.code = result; p.reject(e); }
  };
  var downloads = { save: function (o) {
    return new Promise(function (resolve, reject) {
      var blob = o && o.data instanceof Blob ? o.data : new Blob([o && o.data != null ? o.data : ""]);
      var r = new FileReader();
      r.onerror = function () { var e = new Error("failed"); e.code = "failed"; reject(e); };
      r.onload = function () {
        var s = String(r.result), id = next++;
        pending[id] = { resolve: resolve, reject: reject };
        webkit.messageHandlers.twirlSave.postMessage({ id: id, name: String((o && o.filename) || "Twirl"), data: s.slice(s.indexOf(",") + 1) });
      };
      r.readAsDataURL(blob);
    });
  } };
  window.claude = { use: function (what) {
    return what === "downloads" ? Promise.resolve(downloads) : Promise.reject(new Error(what + " isn't available here"));
  } };
})();
)JS";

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
    TwirlSaveHandler* saver = nil;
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
        js += kSaveShim;
        NSString* const bridgeJS = [NSString stringWithUTF8String:(js + initialJS).c_str()];
        [config.userContentController addScriptMessageHandler:bridge name:@"twirl"];
        saver = [TwirlSaveHandler new];
        [config.userContentController addScriptMessageHandler:saver name:@"twirlSave"];
        [config.userContentController addUserScript:[[WKUserScript alloc] initWithSource:bridgeJS
                                                                           injectionTime:WKUserScriptInjectionTimeAtDocumentStart
                                                                        forMainFrameOnly:YES]];
        config.mediaTypesRequiringUserActionForPlayback = WKAudiovisualMediaTypeNone;
        // The page keeps Twirl's clock: it must not be slowed or suspended
        // while its view is in no window (the plugin's window closed).
        if (@available(macOS 14.0, iOS 17.0, *))
            config.preferences.inactiveSchedulingPolicy = WKInactiveSchedulingPolicyNone;

        web = [[WKWebView alloc] initWithFrame:CGRectMake(0, 0, width, height) configuration:config];
        saver.web = web;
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
        [impl->web.configuration.userContentController removeScriptMessageHandlerForName:@"twirlSave"];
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
