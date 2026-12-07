/**
 * @file window_mac.mm
 * @brief The editor window and the main thread's loop on macOS (Cocoa)
 *
 * The minihost is a bare executable: it becomes a regular app (a Dock icon,
 * windows that take focus) when the first window opens. Until then, the loop
 * runs CFRunLoop alone, as it did without a GUI. Manual reference counting.
 */
#include "gui.hpp"
#include "loop.hpp"
#import <Cocoa/Cocoa.h>

namespace rv::host::gui {
class Window;
}

@interface RVWindowDelegate : NSObject <NSWindowDelegate> {
@public
  bool *close_requested;
  rv::host::gui::Window *owner;
}
@end

@implementation RVWindowDelegate
- (BOOL)windowShouldClose:(NSWindow *)sender {
  // The editor goes first: the owner closes the window after it
  if (close_requested)
    *close_requested = true;
  return NO;
}

// The user drags an edge: the editor may adjust the size first
- (NSSize)windowWillResize:(NSWindow *)sender toSize:(NSSize)frameSize {
  if (owner == nullptr || !owner->on_resizing)
    return frameSize;

  const NSRect frame = NSMakeRect(0, 0, frameSize.width, frameSize.height);
  const NSSize content = [sender contentRectForFrameRect:frame].size;
  int w = int(content.width), h = int(content.height);
  if (!owner->on_resizing(&w, &h))
    return [sender frame].size;

  const NSRect wanted = NSMakeRect(0, 0, w, h);
  return [sender frameRectForContentRect:wanted].size;
}
@end

namespace rv::host::gui {
namespace {

bool g_app = false;

void init_app() {
  if (g_app)
    return;
  [NSApplication sharedApplication];
  [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
  [NSApp finishLaunching];
  g_app = true;
}

class CocoaWindow final : public Window {
public:
  CocoaWindow(const std::string &title, int width, int height) {
    @autoreleasepool {
      const NSWindowStyleMask style = NSWindowStyleMaskTitled |
                                      NSWindowStyleMaskClosable |
                                      NSWindowStyleMaskMiniaturizable;
      window_ =
          [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, width, height)
                                      styleMask:style
                                        backing:NSBackingStoreBuffered
                                          defer:NO];
      [window_ setReleasedWhenClosed:NO];
      [window_ setTitle:[NSString stringWithUTF8String:title.c_str()]];

      delegate_ = [RVWindowDelegate new];
      delegate_->close_requested = &close_requested_;
      delegate_->owner = this;
      [window_ setDelegate:delegate_];
      [window_ center];
    }
  }

  ~CocoaWindow() override {
    @autoreleasepool {
      [window_ setDelegate:nil];
      [window_ orderOut:nil];
      [window_ close];
      [window_ release];
      [delegate_ release];
    }
  }

  Parent parent() const override {
    return {Api::Cocoa, (void *)[window_ contentView]};
  }

  void resize(int width, int height) override {
    // Kept where its top left corner is, as the user sees it
    const NSRect frame = [window_ frame];
    [window_ setContentSize:NSMakeSize(width, height)];
    [window_
        setFrameTopLeftPoint:NSMakePoint(frame.origin.x,
                                         frame.origin.y + frame.size.height)];
  }

  void set_resizable(bool resizable) override {
    NSWindowStyleMask style = [window_ styleMask];
    if (resizable)
      style |= NSWindowStyleMaskResizable;
    else
      style &= ~NSWindowStyleMaskResizable;
    [window_ setStyleMask:style];
  }

  void show() override {
    [window_ makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
  }

private:
  NSWindow *window_ = nil;
  RVWindowDelegate *delegate_ = nil;
};

} // namespace

std::unique_ptr<Window> create_window(const std::string &title, int width,
                                      int height, std::string *) {
  init_app();
  return std::make_unique<CocoaWindow>(title, width, height);
}

const char *init_process() { return nullptr; }

void embed_child(const Parent &parent, void *child, int *width, int *height) {
  @autoreleasepool {
    NSView *view = (NSView *)child;
    NSView *into = (NSView *)parent.handle;
    if ([view superview] != into) {
      [view removeFromSuperview];
      [into addSubview:view];
    }
    [view setHidden:NO];
    const NSSize size = [view frame].size;
    *width = int(size.width);
    *height = int(size.height);
  }
}

void resize_child(const Parent &, void *child, int width, int height) {
  [(NSView *)child setFrameSize:NSMakeSize(width, height)];
}

bool watch_fd(int, uint32_t, std::function<void(int, uint32_t)>) {
  return false;
}
bool modify_fd(int, uint32_t) { return false; }
bool unwatch_fd(int) { return false; }

namespace detail {

void wait_events(int ms) {
  if (!g_app) {
    // No window yet: CFRunLoop delivers what frameworks post to it
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, ms / 1000.0, true);
    return;
  }

  // The event wait also runs the run loop's timers and sources
  @autoreleasepool {
    NSDate *until = [NSDate dateWithTimeIntervalSinceNow:ms / 1000.0];
    for (;;) {
      NSEvent *e = [NSApp nextEventMatchingMask:NSEventMaskAny
                                      untilDate:until
                                         inMode:NSDefaultRunLoopMode
                                        dequeue:YES];
      if (e == nil)
        break;
      [NSApp sendEvent:e];
      until = [NSDate distantPast]; // then whatever else is queued
    }
    [NSApp updateWindows];
  }
}

} // namespace detail
} // namespace rv::host::gui
