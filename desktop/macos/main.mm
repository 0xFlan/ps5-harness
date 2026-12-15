#import <Cocoa/Cocoa.h>

#include "ps5h/desktop_client.h"
#include "ps5h/desktop_model.h"
#include "ps5h/desktop_sessions.h"
#include "ps5h/json.h"
#include "ps5h/model_limits.h"

#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#if defined(PS5H_TEST_HOOKS)
#include <ctime>
#include <filesystem>
#include <fstream>
#include <unistd.h>

#include "ps5h/paths.h"
#include "../../tests/peer_fixture.h"

namespace {
std::unique_ptr<ps5h_test::PeerServer> g_control_peer;
}  // namespace
#endif

using ps5h::DesktopClient;
using ps5h::DesktopSessionRow;
using ps5h::Json;

NSColor* Color(int red, int green, int blue, CGFloat alpha = 1.0) {
  return [NSColor colorWithSRGBRed:red / 255.0
                              green:green / 255.0
                               blue:blue / 255.0
                              alpha:alpha];
}

NSColor* BgColor() { return Color(6, 6, 7); }
NSColor* SidebarColor() { return Color(9, 9, 10); }
NSColor* PanelColor() { return Color(9, 9, 10); }
NSColor* SurfaceColor() { return Color(15, 15, 16); }
NSColor* RaisedColor() { return Color(22, 22, 24); }
NSColor* ActiveColor() { return Color(16, 35, 60); }
NSColor* HoverColor() { return Color(26, 26, 28); }
NSColor* LineColor() { return Color(36, 36, 39); }
NSColor* LineSoftColor() { return Color(24, 24, 26); }
NSColor* InkColor() { return Color(238, 244, 255); }
NSColor* MutedColor() { return Color(158, 162, 170); }
NSColor* DimColor() { return Color(104, 108, 116); }
NSColor* AccentColor() { return Color(238, 244, 255); }
NSColor* GoodColor() { return Color(130, 200, 160); }
NSColor* BadColor() { return Color(238, 138, 138); }

typedef NS_ENUM(NSInteger, FlatButtonKind) {
  FlatButtonPrimary,
  FlatButtonSecondary,
  FlatButtonGhost,
  FlatButtonNav
};

// A layer-free AppKit button with a predictable, native-looking dark theme.
// It keeps real NSButton click, keyboard and accessibility behavior while
// drawing its own rounded background, hover state and selection accent.
@interface FlatButton : NSButton
@property(nonatomic) FlatButtonKind kind;
@property(nonatomic) BOOL selectedStyle;
@property(nonatomic) NSEdgeInsets contentInsets;
@property(nonatomic, strong) NSTrackingArea* hoverArea;
@property(nonatomic) BOOL hovering;
@end

@implementation FlatButton
- (instancetype)initWithFrame:(NSRect)frame {
  self = [super initWithFrame:frame];
  if (self) {
    self.bordered = NO;
    self.focusRingType = NSFocusRingTypeNone;
    self.contentInsets = NSEdgeInsetsMake(0, 12, 0, 12);
    _kind = FlatButtonSecondary;
  }
  return self;
}

- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  if (_hoverArea != nil) [self removeTrackingArea:_hoverArea];
  _hoverArea = [[NSTrackingArea alloc]
      initWithRect:NSZeroRect
           options:NSTrackingMouseEnteredAndExited |
                   NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect
             owner:self
          userInfo:nil];
  [self addTrackingArea:_hoverArea];
}

- (void)mouseEntered:(NSEvent*)event {
  (void)event;
  self.hovering = YES;
  [self setNeedsDisplay:YES];
}

- (void)mouseExited:(NSEvent*)event {
  (void)event;
  self.hovering = NO;
  [self setNeedsDisplay:YES];
}

- (void)setKind:(FlatButtonKind)kind {
  _kind = kind;
  [self setNeedsDisplay:YES];
}

- (void)setSelectedStyle:(BOOL)selected {
  _selectedStyle = selected;
  [self setNeedsDisplay:YES];
}

- (void)setTitle:(NSString*)title {
  [super setTitle:title];
  [self setNeedsDisplay:YES];
}

- (void)setEnabled:(BOOL)enabled {
  [super setEnabled:enabled];
  [self setNeedsDisplay:YES];
}

- (void)drawRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  const NSRect bounds = self.bounds;
  const CGFloat pressed = self.cell.isHighlighted ? 1.0 : 0.0;
  const BOOL enabled = self.enabled;
  NSColor* fill = [NSColor clearColor];
  NSColor* border = [NSColor clearColor];
  NSColor* titleColor = InkColor();
  CGFloat radius = 8.0;
  CGFloat borderWidth = 0.0;
  BOOL indicator = NO;

  if (_kind == FlatButtonPrimary) {
    radius = 6.0;
    if (!enabled) {
      fill = RaisedColor();
      titleColor = DimColor();
    } else if (pressed > 0) {
      fill = Color(207, 215, 228);
      titleColor = BgColor();
    } else if (self.hovering) {
      fill = [NSColor whiteColor];
      titleColor = BgColor();
    } else {
      fill = InkColor();
      titleColor = BgColor();
    }
  } else if (_kind == FlatButtonSecondary) {
    radius = 6.0;
    borderWidth = 1.0;
    if (!enabled) {
      fill = BgColor();
      border = LineSoftColor();
      titleColor = DimColor();
    } else if (pressed > 0) {
      fill = SurfaceColor();
      border = LineColor();
      titleColor = InkColor();
    } else if (self.hovering) {
      fill = HoverColor();
      border = LineColor();
      titleColor = InkColor();
    } else {
      fill = BgColor();
      border = LineColor();
      titleColor = MutedColor();
    }
  } else if (_kind == FlatButtonNav) {
    radius = 6.0;
    if (_selectedStyle) {
      fill = ActiveColor();
      titleColor = InkColor();
      indicator = YES;
    } else if (self.hovering) {
      fill = HoverColor();
      titleColor = InkColor();
    } else {
      fill = [NSColor clearColor];
      titleColor = MutedColor();
    }
  } else {
    radius = 6.0;
    if (pressed > 0) {
      fill = HoverColor();
      titleColor = InkColor();
    } else if (self.hovering) {
      fill = HoverColor();
      titleColor = InkColor();
    } else {
      fill = [NSColor clearColor];
      titleColor = MutedColor();
    }
    if (!enabled) titleColor = DimColor();
  }

  if (CGColorGetAlpha(fill.CGColor) > 0.001) {
    NSBezierPath* path = [NSBezierPath bezierPathWithRoundedRect:bounds
                                                        xRadius:radius
                                                        yRadius:radius];
    [fill setFill];
    [path fill];
    if (borderWidth > 0) {
      [border setStroke];
      path.lineWidth = borderWidth;
      NSRect inset = NSInsetRect(bounds, 0.5, 0.5);
      [[NSBezierPath bezierPathWithRoundedRect:inset xRadius:radius - 0.5
                                                    yRadius:radius - 0.5] stroke];
    }
  }
  if (indicator) {
    NSBezierPath* bar = [NSBezierPath
        bezierPathWithRoundedRect:NSMakeRect(0, 8, 2, MAX(0, bounds.size.height - 16))
                          xRadius:1.0
                          yRadius:1.0];
    [AccentColor() setFill];
    [bar fill];
  }

  if (self.title.length == 0) return;
  const BOOL primary = _kind == FlatButtonPrimary;
  const BOOL nav = _kind == FlatButtonNav;
  NSFont* font = [NSFont systemFontOfSize:(primary ? 12.5 : 12.0)
                                    weight:(primary || (_selectedStyle && nav)
                                                ? NSFontWeightSemibold
                                                : NSFontWeightMedium)];
  NSMutableParagraphStyle* paragraph = [[NSMutableParagraphStyle alloc] init];
  paragraph.alignment = self.alignment;
  paragraph.lineBreakMode = NSLineBreakByTruncatingTail;
  NSDictionary* attrs = @{
    NSFontAttributeName : font,
    NSForegroundColorAttributeName : enabled ? titleColor : DimColor(),
    NSParagraphStyleAttributeName : paragraph,
  };
  NSRect textRect = NSMakeRect(
      bounds.origin.x + self.contentInsets.left,
      bounds.origin.y + self.contentInsets.top,
      MAX(0, bounds.size.width - self.contentInsets.left - self.contentInsets.right),
      MAX(0, bounds.size.height - self.contentInsets.top - self.contentInsets.bottom));
  const NSSize measured = [self.title sizeWithAttributes:attrs];
  const CGFloat y = textRect.origin.y +
      MAX(0, (textRect.size.height - measured.height) / 2.0);
  NSRect drawRect = NSMakeRect(textRect.origin.x, y, textRect.size.width,
                               MIN(textRect.size.height, measured.height + 2));
  [self.title drawInRect:drawRect withAttributes:attrs];
}
@end

// Rounded table highlight used by the history side column.
@interface SessionRowView : NSTableRowView
@property(nonatomic) BOOL activeRow;
@property(nonatomic) BOOL hovering;
@end

@implementation SessionRowView {
  NSTrackingArea* _area;
}
- (void)setActiveRow:(BOOL)active {
  _activeRow = active;
  [self setNeedsDisplay:YES];
}
- (void)setSelected:(BOOL)selected {
  [super setSelected:selected];
  [self setNeedsDisplay:YES];
}
- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  if (_area != nil) [self removeTrackingArea:_area];
  _area = [[NSTrackingArea alloc]
      initWithRect:NSZeroRect
           options:NSTrackingMouseEnteredAndExited |
                   NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect
             owner:self
          userInfo:nil];
  [self addTrackingArea:_area];
}
- (void)mouseEntered:(NSEvent*)event {
  (void)event;
  self.hovering = YES;
}
- (void)mouseExited:(NSEvent*)event {
  (void)event;
  self.hovering = NO;
}
- (void)setHovering:(BOOL)hovering {
  _hovering = hovering;
  [self setNeedsDisplay:YES];
}
- (void)drawBackgroundInRect:(NSRect)dirtyRect {
  (void)dirtyRect;
  if (!self.selected && !self.activeRow && !self.hovering) return;
  const NSRect box = NSInsetRect(self.bounds, 2, 2);
  NSColor* fill = self.selected || self.activeRow ? ActiveColor()
                                                 : HoverColor();
  NSBezierPath* path = [NSBezierPath bezierPathWithRoundedRect:box
                                                        xRadius:6
                                                        yRadius:6];
  [fill setFill];
  [path fill];
  if (self.selected || self.activeRow) {
    NSBezierPath* bar = [NSBezierPath
        bezierPathWithRoundedRect:NSMakeRect(box.origin.x + 10,
                                             box.origin.y + 10, 2,
                                             MAX(0, box.size.height - 20))
                          xRadius:1.0 yRadius:1.0];
    [AccentColor() setFill];
    [bar fill];
  }
}
- (void)drawSelectionInRect:(NSRect)dirtyRect {
  (void)dirtyRect;
}
@end

namespace {

NSTextField* Label(NSString* text, CGFloat size, NSColor* color, BOOL bold = NO) {
  NSTextField* label = [NSTextField labelWithString:text];
  label.font = bold ? [NSFont systemFontOfSize:size weight:NSFontWeightSemibold]
                    : [NSFont systemFontOfSize:size];
  label.textColor = color;
  label.translatesAutoresizingMaskIntoConstraints = NO;
  return label;
}

NSTextField* SectionLabel(NSString* text) {
  return Label(text, 10.5, MutedColor(), YES);
}

NSButton* StyledButton(NSString* title, id target, SEL action,
                       FlatButtonKind kind) {
  FlatButton* button = [FlatButton buttonWithTitle:title
                                            target:target
                                            action:action];
  button.kind = kind;
  button.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
  button.translatesAutoresizingMaskIntoConstraints = NO;
  return button;
}

NSButton* PlainButton(NSString* title, id target, SEL action) {
  return StyledButton(title, target, action, FlatButtonSecondary);
}

NSButton* PrimaryButton(NSString* title, id target, SEL action) {
  return StyledButton(title, target, action, FlatButtonPrimary);
}

NSButton* GhostButton(NSString* title, id target, SEL action) {
  return StyledButton(title, target, action, FlatButtonGhost);
}

NSButton* NavButton(NSString* title, id target, SEL action) {
  return StyledButton(title, target, action, FlatButtonNav);
}

NSView* CardView(void) {
  NSView* view = [[NSView alloc] init];
  view.translatesAutoresizingMaskIntoConstraints = NO;
  return view;
}

NSTextView* TextView(void) {
  NSTextView* view = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 600, 300)];
  view.editable = NO;
  view.selectable = YES;
  view.drawsBackground = NO;
  view.textColor = InkColor();
  view.font = [NSFont systemFontOfSize:13.5];
  view.textContainerInset = NSMakeSize(24, 20);
  view.autoresizingMask = NSViewWidthSizable;
  view.textContainer.widthTracksTextView = YES;
  return view;
}

NSScrollView* Scroll(NSView* document) {
  NSScrollView* scroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
  scroll.hasVerticalScroller = YES;
  scroll.hasHorizontalScroller = NO;
  scroll.scrollerStyle = NSScrollerStyleOverlay;
  scroll.autohidesScrollers = YES;
  scroll.borderType = NSNoBorder;
  scroll.drawsBackground = NO;
  scroll.documentView = document;
  scroll.translatesAutoresizingMaskIntoConstraints = NO;
  return scroll;
}

NSString* String(const std::string& value) {
  return [NSString stringWithUTF8String:value.c_str()] ?: @"";
}

std::string Trim(const std::string& text) {
  const char* spaces = " \t\r\n";
  const std::size_t first = text.find_first_not_of(spaces);
  if (first == std::string::npos) return std::string();
  const std::size_t last = text.find_last_not_of(spaces);
  return text.substr(first, last - first + 1);
}

std::string FieldText(NSTextField* field) {
  const char* text = field.stringValue.UTF8String;
  return Trim(text == nullptr ? std::string() : std::string(text));
}

#if defined(PS5H_TEST_HOOKS)
// The control test needs two real workspaces and a saved row in the second one.
// It never touches the user's project or archive.
std::string MakeControlTestRoot(void) {
  const std::filesystem::path root =
      std::filesystem::temp_directory_path() /
      ("ps5h-macos-controls-" + std::to_string(::getpid()));
  std::error_code ignored;
  std::filesystem::remove_all(root, ignored);
  std::filesystem::create_directories(root / "ws1", ignored);
  std::filesystem::create_directories(root / "ws2" / ".ps5h" / "sessions",
                                      ignored);
  std::filesystem::create_directories(root / "home", ignored);
  return root.string();
}

void SeedControlWorkspace(const std::string& root) {
  const std::filesystem::path workspace = std::filesystem::path(root) / "ws2";
  Json record = Json::object();
  record["version"] = 2;
  record["session"] = "sess-macos-second";
  record["cwd"] = ps5h::canonical_path(workspace.string());
  record["updated"] = static_cast<long long>(std::time(nullptr));
  Json messages = Json::array();
  Json user = Json::object();
  user["role"] = "user";
  user["content"] = "second folder marker";
  Json answer = Json::object();
  answer["role"] = "assistant";
  answer["content"] = "second folder answer";
  messages.push_back(std::move(user));
  messages.push_back(std::move(answer));
  record["messages"] = std::move(messages);
  std::ofstream file(workspace / ".ps5h" / "sessions" /
                         "sess-macos-second.json",
                     std::ios::binary | std::ios::trunc);
  file << record.dump();
}
#endif

}  // namespace

@interface AppDelegate : NSObject <NSApplicationDelegate, NSTextFieldDelegate, NSWindowDelegate, NSTableViewDataSource, NSTableViewDelegate>
@property(nonatomic, strong) NSWindow* window;
@property(nonatomic, strong) NSTextView* transcript;
@property(nonatomic, strong) NSTextField* input;
@property(nonatomic, strong) NSTextField* connection;
@property(nonatomic, strong) NSView* connectionDot;
@property(nonatomic, strong) NSTextField* status;
@property(nonatomic, strong) NSTextField* historyEmptyLabel;
@property(nonatomic, strong) NSTextField* errorLabel;
@property(nonatomic, strong) NSTextField* inspectorTitle;
@property(nonatomic, strong) NSTextView* inspectorBody;
@property(nonatomic, strong) NSButton* sendButton;
@property(nonatomic, strong) NSButton* cancelButton;
@property(nonatomic, strong) NSButton* openFolderButton;
@property(nonatomic, strong) NSPopUpButton* modelPicker;
@property(nonatomic, strong) NSPopUpButton* effortPicker;
@property(nonatomic, strong) NSPopUpButton* reasoningPicker;
@property(nonatomic, strong) NSButton* customModelButton;
@property(nonatomic, strong) NSButton* accessButton;
@property(nonatomic, strong) NSWindow* accessSheet;
@property(nonatomic, strong) NSPopUpButton* accessModePicker;
@property(nonatomic, strong) NSPopUpButton* accessPolicyPicker;
@property(nonatomic, strong) NSTextField* accessErrorLabel;
@property(nonatomic, strong) NSAlert* accessConfirm;
@property(nonatomic, strong) NSWindow* customSheet;
@property(nonatomic, strong) NSTextField* customBaseField;
@property(nonatomic, strong) NSTextField* customModelField;
@property(nonatomic, strong) NSTextField* customKeyEnvField;
@property(nonatomic, strong) NSTextField* customKeyFileField;
@property(nonatomic, strong) NSTextField* customTemperatureField;
@property(nonatomic, strong) NSTextField* customMaxTokensField;
@property(nonatomic, strong) NSTextField* customLocalPathField;
@property(nonatomic, strong) NSButton* customLocalCheck;
@property(nonatomic, strong) NSTextField* customErrorLabel;
@property(nonatomic, strong) NSButton* refreshButton;
@property(nonatomic, strong) NSButton* forkButton;
@property(nonatomic, strong) NSButton* checkpointButton;
@property(nonatomic, strong) NSPopUpButton* peerPopup;
@property(nonatomic, strong) NSButton* useButton;
@property(nonatomic, strong) NSButton* stopButton;
@property(nonatomic, strong) NSButton* returnButton;
@property(nonatomic, strong) NSStackView* peerAskRow;
@property(nonatomic, strong) NSPopUpButton* peerAskPopup;
@property(nonatomic, strong) NSTextField* peerAskField;
@property(nonatomic, strong) NSButton* askPeerButton;
@property(nonatomic, strong) NSTextField* peerReplyLabel;
@property(nonatomic, strong) NSTimer* timer;
@property(nonatomic, strong) NSMutableArray<NSButton*>* navButtons;
@property(nonatomic, strong) NSTableView* sessionTable;
@property(nonatomic) BOOL applyingSelection;
@property(nonatomic) BOOL opening;
@property(nonatomic, copy) NSString* panel;
@property(nonatomic, copy) NSString* snapshotPath;
@property(nonatomic, copy) NSString* openId;
@property(nonatomic, copy) NSString* approvalShown;
@property(nonatomic) BOOL ready;
@property(nonatomic) BOOL polling;
@property(nonatomic) BOOL busy;
- (void)switchWorkspace:(NSString*)path;
#if defined(PS5H_TEST_HOOKS)
@property(nonatomic) BOOL controlTest;
@property(nonatomic, copy) NSString* controlRoot;
@property(nonatomic, copy) NSString* controlExpectedModel;
@property(nonatomic, copy) NSString* testFolderPath;
@property(nonatomic) NSInteger controlStep;
@property(nonatomic) NSTimeInterval controlDeadline;
@property(nonatomic) BOOL controlTestFinished;
@property(nonatomic) BOOL controlRollbackSeen;
@property(nonatomic, copy) NSString* customSnapshotPath;
@property(nonatomic, copy) NSString* accessSnapshotPath;
#endif
@end

@implementation AppDelegate {
  std::shared_ptr<DesktopClient> _client;
  std::vector<std::string> _extraArgs;
  dispatch_queue_t _workQueue;
  Json _state;
  Json _peers;
  Json _compute;
  Json _model;
  std::vector<DesktopSessionRow> _sessions;
  std::vector<ps5h::DesktopModelChoice> _modelChoices;
  std::string _modelPickerKey;
  std::string _effortPickerKey;
  BOOL _syncingModel;
}

- (instancetype)initWithArgs:(const std::vector<std::string>&)args
                   snapshot:(NSString*)snapshot
                       open:(NSString*)open {
  self = [super init];
  if (self) {
    _extraArgs = args;
    _snapshotPath = [snapshot copy];
    self.openId = [open copy];
    _panel = @"workspace";
    _approvalShown = @"";
    _workQueue = dispatch_queue_create("dev.ps5h.desktop", DISPATCH_QUEUE_SERIAL);
    _navButtons = [NSMutableArray array];
  }
  return self;
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender {
  (void)sender;
  return YES;
}

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
  (void)notification;
  [self installMenu];
  [self buildWindow];
  _client = std::make_shared<DesktopClient>();
  [self appendTranscript:@"Local workspace\nStart a task. The harness runs on this Mac and keeps files and tools here." role:@"HARNESS"];
  __weak AppDelegate* weakSelf = self;
  dispatch_async(_workQueue, ^{
    AppDelegate* self = weakSelf;
    if (self == nil) return;
    std::string launchError;
    const bool ok = self->_client->launch(self->_extraArgs, &launchError);
    dispatch_async(dispatch_get_main_queue(), ^{
      AppDelegate* strongSelf = weakSelf;
      if (strongSelf == nil) return;
      if (!ok) {
        strongSelf.connection.stringValue = @"Harness did not start";
        NSAlert* alert = [[NSAlert alloc] init];
        alert.alertStyle = NSAlertStyleCritical;
        alert.messageText = @"PS5 Harness could not start";
        alert.informativeText = String(launchError);
        [alert addButtonWithTitle:@"Quit"];
        [alert runModal];
        [NSApp terminate:nil];
        return;
      }
      strongSelf.ready = YES;
#if defined(PS5H_TEST_HOOKS)
      if (strongSelf.accessSnapshotPath.length > 0) {
        dispatch_after(
            dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1200 * NSEC_PER_MSEC)),
            dispatch_get_main_queue(), ^{
              AppDelegate* owner = weakSelf;
              if (owner == nil) return;
              [owner accessPressed:nil];
              dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                           (int64_t)(800 * NSEC_PER_MSEC)),
                             dispatch_get_main_queue(), ^{
                               AppDelegate* view = weakSelf;
                               if (view != nil) [view captureAccessSheet];
                             });
            });
      }
      if (strongSelf.customSnapshotPath.length > 0) {
        dispatch_after(
            dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1200 * NSEC_PER_MSEC)),
            dispatch_get_main_queue(), ^{
              AppDelegate* owner = weakSelf;
              if (owner == nil) return;
              [owner customModelPressed:nil];
              dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                           (int64_t)(800 * NSEC_PER_MSEC)),
                             dispatch_get_main_queue(), ^{
                               AppDelegate* view = weakSelf;
                               if (view != nil) [view captureCustomSheet];
                             });
            });
      }
#endif
      strongSelf.connection.stringValue = @"Connected to local harness";
      strongSelf.connection.textColor = MutedColor();
      strongSelf.connectionDot.layer.backgroundColor = MutedColor().CGColor;
      strongSelf.status.stringValue = @"Connecting · starting";
      [strongSelf pollNow];
      [strongSelf refreshSessions];
      if (strongSelf.openId.length > 0) {
        const std::string openId = strongSelf.openId.UTF8String;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(600 * NSEC_PER_MSEC)),
                       dispatch_get_main_queue(), ^{
          AppDelegate* owner = weakSelf;
          if (owner != nil) [owner openSession:openId];
        });
      }
      strongSelf.timer = [NSTimer scheduledTimerWithTimeInterval:2.0
                                                          target:strongSelf
                                                        selector:@selector(pollNow)
                                                        userInfo:nil
                                                         repeats:YES];
#if defined(PS5H_TEST_HOOKS)
      if (strongSelf.controlTest) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                     (int64_t)(300 * NSEC_PER_MSEC)),
                       dispatch_get_main_queue(), ^{
          AppDelegate* owner = weakSelf;
          if (owner != nil) [owner startControlTest];
        });
      }
#endif
      if (strongSelf.snapshotPath.length > 0) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(2 * NSEC_PER_SEC)),
                       dispatch_get_main_queue(), ^{
          [strongSelf captureSnapshot];
        });
      }
    });
  });
}

- (void)captureSnapshot {
  NSView* view = self.window.contentView;
  if (view == nil) return;
  NSBitmapImageRep* bitmap = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
  if (bitmap == nil) return;
  [view cacheDisplayInRect:view.bounds toBitmapImageRep:bitmap];
  NSData* png = [bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
  const BOOL ok = png != nil && [png writeToFile:self.snapshotPath atomically:YES];
  std::printf("desktop snapshot: %s %s\n", ok ? "ok" : "failed",
              self.snapshotPath.UTF8String ?: "");
  [NSApp terminate:nil];
}

#if defined(PS5H_TEST_HOOKS)
- (void)captureAccessSheet {
  NSView* view = self.accessSheet.contentView;
  if (view == nil) return;
  NSBitmapImageRep* bitmap =
      [view bitmapImageRepForCachingDisplayInRect:view.bounds];
  if (bitmap == nil) return;
  [view cacheDisplayInRect:view.bounds toBitmapImageRep:bitmap];
  NSData* png = [bitmap representationUsingType:NSBitmapImageFileTypePNG
                                     properties:@{}];
  const BOOL ok =
      png != nil && [png writeToFile:self.accessSnapshotPath atomically:YES];
  std::printf("desktop access snapshot: %s %s\n", ok ? "ok" : "failed",
              self.accessSnapshotPath.UTF8String ?: "");
  std::fflush(stdout);
  [self.window endSheet:self.accessSheet];
  self.accessSheet = nil;
  [NSApp terminate:nil];
}

- (void)captureCustomSheet {
  NSView* view = self.customSheet.contentView;
  if (view == nil) return;
  NSBitmapImageRep* bitmap =
      [view bitmapImageRepForCachingDisplayInRect:view.bounds];
  if (bitmap == nil) return;
  [view cacheDisplayInRect:view.bounds toBitmapImageRep:bitmap];
  NSData* png = [bitmap representationUsingType:NSBitmapImageFileTypePNG
                                     properties:@{}];
  const BOOL ok =
      png != nil && [png writeToFile:self.customSnapshotPath atomically:YES];
  std::printf("desktop custom snapshot: %s %s\n", ok ? "ok" : "failed",
              self.customSnapshotPath.UTF8String ?: "");
  std::fflush(stdout);
  [self.window endSheet:self.customSheet];
  self.customSheet = nil;
  [NSApp terminate:nil];
}
#endif

- (void)installMenu {
  NSMenu* main = [[NSMenu alloc] init];
  NSMenuItem* appItem = [[NSMenuItem alloc] init];
  [main addItem:appItem];
  NSMenu* appMenu = [[NSMenu alloc] initWithTitle:@"PS5 Harness"];
  [appMenu addItemWithTitle:@"About PS5 Harness" action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
  [appMenu addItem:[NSMenuItem separatorItem]];
  [appMenu addItemWithTitle:@"Quit PS5 Harness" action:@selector(terminate:) keyEquivalent:@"q"];
  appItem.submenu = appMenu;

  NSMenuItem* editItem = [[NSMenuItem alloc] init];
  [main addItem:editItem];
  NSMenu* editMenu = [[NSMenu alloc] initWithTitle:@"Edit"];
  [editMenu addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
  [editMenu addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
  editItem.submenu = editMenu;

  NSMenuItem* fileItem = [[NSMenuItem alloc] init];
  [main addItem:fileItem];
  NSMenu* fileMenu = [[NSMenu alloc] initWithTitle:@"File"];
  NSMenuItem* openFolder =
      [fileMenu addItemWithTitle:@"Open Folder…"
                          action:@selector(openFolderPressed:)
                   keyEquivalent:@"o"];
  openFolder.target = self;
  fileItem.submenu = fileMenu;

  NSMenuItem* viewItem = [[NSMenuItem alloc] init];
  [main addItem:viewItem];
  NSMenu* viewMenu = [[NSMenu alloc] initWithTitle:@"View"];
  NSArray* panelNames = @[ @"Workspace", @"Activity", @"Tools", @"Compute", @"Model" ];
  for (NSUInteger i = 0; i < panelNames.count; ++i) {
    NSMenuItem* item = [viewMenu
        addItemWithTitle:panelNames[i]
                  action:@selector(panelShortcut:)
           keyEquivalent:[NSString stringWithFormat:@"%lu",
                                                    (unsigned long)(i + 1)]];
    item.tag = (NSInteger)i;
    item.target = self;
  }
  viewItem.submenu = viewMenu;
  [NSApp setMainMenu:main];
}

- (void)buildWindow {
  NSRect frame = NSMakeRect(0, 0, 1220, 780);
  NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                            NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
  self.window = [[NSWindow alloc] initWithContentRect:frame styleMask:style
                                              backing:NSBackingStoreBuffered defer:NO];
  self.window.title = @"PS5 Harness";
  self.window.minSize = NSMakeSize(1020, 640);
  self.window.delegate = self;
  self.window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
  self.window.backgroundColor = BgColor();
  self.window.titlebarAppearsTransparent = YES;
  self.window.titleVisibility = NSWindowTitleHidden;
  [self.window center];
  [self.window makeKeyAndOrderFront:nil];

  NSView* root = self.window.contentView;
  root.wantsLayer = YES;
  root.layer.backgroundColor = BgColor().CGColor;

  NSView* sidebar = [[NSView alloc] init];
  NSView* center = [[NSView alloc] init];
  NSView* inspector = [[NSView alloc] init];
  for (NSView* view in @[sidebar, center, inspector]) {
    view.translatesAutoresizingMaskIntoConstraints = NO;
    view.wantsLayer = YES;
    [root addSubview:view];
  }
  sidebar.layer.backgroundColor = SidebarColor().CGColor;
  inspector.layer.backgroundColor = SidebarColor().CGColor;

  NSView* sidebarLine = [[NSView alloc] init];
  NSView* inspectorLine = [[NSView alloc] init];
  for (NSView* line in @[sidebarLine, inspectorLine]) {
    line.translatesAutoresizingMaskIntoConstraints = NO;
    line.wantsLayer = YES;
    line.layer.backgroundColor = LineSoftColor().CGColor;
    [root addSubview:line];
  }

  [NSLayoutConstraint activateConstraints:@[
    [sidebar.leadingAnchor constraintEqualToAnchor:root.leadingAnchor],
    [sidebar.topAnchor constraintEqualToAnchor:root.topAnchor],
    [sidebar.bottomAnchor constraintEqualToAnchor:root.bottomAnchor],
    [sidebar.widthAnchor constraintEqualToConstant:248],
    [center.leadingAnchor constraintEqualToAnchor:sidebar.trailingAnchor],
    [center.topAnchor constraintEqualToAnchor:root.topAnchor],
    [center.bottomAnchor constraintEqualToAnchor:root.bottomAnchor],
    [center.trailingAnchor constraintEqualToAnchor:inspector.leadingAnchor],
    [inspector.topAnchor constraintEqualToAnchor:root.topAnchor],
    [inspector.bottomAnchor constraintEqualToAnchor:root.bottomAnchor],
    [inspector.trailingAnchor constraintEqualToAnchor:root.trailingAnchor],
    [inspector.widthAnchor constraintEqualToConstant:316],
    [sidebarLine.leadingAnchor constraintEqualToAnchor:sidebar.trailingAnchor],
    [sidebarLine.topAnchor constraintEqualToAnchor:root.topAnchor],
    [sidebarLine.bottomAnchor constraintEqualToAnchor:root.bottomAnchor],
    [sidebarLine.widthAnchor constraintEqualToConstant:1],
    [inspectorLine.trailingAnchor constraintEqualToAnchor:inspector.leadingAnchor],
    [inspectorLine.topAnchor constraintEqualToAnchor:root.topAnchor],
    [inspectorLine.bottomAnchor constraintEqualToAnchor:root.bottomAnchor],
    [inspectorLine.widthAnchor constraintEqualToConstant:1],
  ]];

  [self buildSidebar:sidebar];
  [self buildCenter:center];
  [self buildInspector:inspector];
  [self selectPanel:@"workspace"];
}

- (void)buildSidebar:(NSView*)sidebar {
  NSStackView* stack = [[NSStackView alloc] init];
  stack.orientation = NSUserInterfaceLayoutOrientationVertical;
  stack.alignment = NSLayoutAttributeLeading;
  stack.spacing = 4;
  stack.detachesHiddenViews = YES;
  stack.translatesAutoresizingMaskIntoConstraints = NO;
  [sidebar addSubview:stack];
  [NSLayoutConstraint activateConstraints:@[
    [stack.leadingAnchor constraintEqualToAnchor:sidebar.leadingAnchor constant:14],
    [stack.trailingAnchor constraintEqualToAnchor:sidebar.trailingAnchor constant:-14],
    [stack.topAnchor constraintEqualToAnchor:sidebar.topAnchor constant:22],
    [stack.bottomAnchor constraintEqualToAnchor:sidebar.bottomAnchor constant:-14],
  ]];

  NSStackView* brandText = [[NSStackView alloc] init];
  brandText.orientation = NSUserInterfaceLayoutOrientationVertical;
  brandText.alignment = NSLayoutAttributeLeading;
  brandText.spacing = 1;
  brandText.translatesAutoresizingMaskIntoConstraints = NO;
  [brandText addArrangedSubview:Label(@"PS5 Harness", 15.5, InkColor(), YES)];
  [brandText addArrangedSubview:Label(@"Desktop workspace", 10.5, DimColor())];
  [stack addArrangedSubview:brandText];
  [stack setCustomSpacing:18 afterView:brandText];

  NSButton* newSession = PrimaryButton(@"New session", self, @selector(newSession:));
  newSession.alignment = NSTextAlignmentCenter;
  newSession.translatesAutoresizingMaskIntoConstraints = NO;
  [stack addArrangedSubview:newSession];
  [newSession.heightAnchor constraintEqualToConstant:36].active = YES;
  [newSession.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
  [stack setCustomSpacing:6 afterView:newSession];

  NSStackView* quickActions = [[NSStackView alloc] init];
  quickActions.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  quickActions.alignment = NSLayoutAttributeCenterY;
  quickActions.spacing = 0;
  quickActions.distribution = NSStackViewDistributionFillEqually;
  quickActions.translatesAutoresizingMaskIntoConstraints = NO;
  self.openFolderButton = GhostButton(@"Open folder…", self, @selector(openFolderPressed:));
  self.accessButton = GhostButton(@"Access…", self, @selector(accessPressed:));
  for (NSButton* button in @[self.openFolderButton, self.accessButton]) {
    button.alignment = NSTextAlignmentLeft;
    FlatButton* flat = (FlatButton*)button;
    flat.contentInsets = NSEdgeInsetsMake(0, 8, 0, 8);
    [button.heightAnchor constraintEqualToConstant:28].active = YES;
    [quickActions addArrangedSubview:button];
  }
  [stack addArrangedSubview:quickActions];
  [quickActions.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
  [stack setCustomSpacing:16 afterView:quickActions];

  NSArray* names = @[@"Workspace", @"Activity", @"Tools", @"Compute", @"Model"];
  NSStackView* navStack = [[NSStackView alloc] init];
  navStack.orientation = NSUserInterfaceLayoutOrientationVertical;
  navStack.alignment = NSLayoutAttributeLeading;
  navStack.spacing = 2;
  navStack.translatesAutoresizingMaskIntoConstraints = NO;
  for (NSUInteger i = 0; i < names.count; ++i) {
    NSButton* button = NavButton(names[i], self, @selector(navPressed:));
    button.tag = (NSInteger)i;
    button.alignment = NSTextAlignmentLeft;
    ((FlatButton*)button).contentInsets = NSEdgeInsetsMake(0, 14, 0, 8);
    [navStack addArrangedSubview:button];
    [button.widthAnchor constraintEqualToAnchor:navStack.widthAnchor].active = YES;
    [button.heightAnchor constraintEqualToConstant:32].active = YES;
    [_navButtons addObject:button];
  }
  [stack addArrangedSubview:navStack];
  [navStack.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
  [stack setCustomSpacing:16 afterView:navStack];

  NSView* modelCard = CardView();
  NSStackView* modelStack = [[NSStackView alloc] init];
  modelStack.orientation = NSUserInterfaceLayoutOrientationVertical;
  modelStack.alignment = NSLayoutAttributeLeading;
  modelStack.spacing = 4;
  modelStack.translatesAutoresizingMaskIntoConstraints = NO;
  [modelCard addSubview:modelStack];
  [NSLayoutConstraint activateConstraints:@[
    [modelStack.leadingAnchor constraintEqualToAnchor:modelCard.leadingAnchor],
    [modelStack.trailingAnchor constraintEqualToAnchor:modelCard.trailingAnchor],
    [modelStack.topAnchor constraintEqualToAnchor:modelCard.topAnchor],
    [modelStack.bottomAnchor constraintEqualToAnchor:modelCard.bottomAnchor],
  ]];

  auto addPicker = [&](NSString* caption, NSPopUpButton* picker, SEL action,
                       CGFloat bottomGap) {
    NSTextField* label = Label(caption, 10, DimColor(), YES);
    picker.font = [NSFont systemFontOfSize:12];
    picker.translatesAutoresizingMaskIntoConstraints = NO;
    picker.target = self;
    picker.action = action;
    [modelStack addArrangedSubview:label];
    [modelStack setCustomSpacing:2 afterView:label];
    [modelStack addArrangedSubview:picker];
    [picker.widthAnchor constraintEqualToAnchor:modelStack.widthAnchor].active = YES;
    [picker.heightAnchor constraintEqualToConstant:28].active = YES;
    [modelStack setCustomSpacing:bottomGap afterView:picker];
  };

  self.modelPicker = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
  addPicker(@"Model", self.modelPicker, @selector(modelPicked:), 8);

  self.effortPicker = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
  for (int i = 0; i < ps5h::kDesktopEffortCount; ++i) {
    [self.effortPicker addItemWithTitle:String(ps5h::kDesktopEffortLabels[i])];
  }
  addPicker(@"Effort", self.effortPicker, @selector(effortPicked:), 8);

  self.reasoningPicker = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
  for (int i = 0; i < ps5h::kDesktopReasoningCount; ++i) {
    [self.reasoningPicker addItemWithTitle:String(ps5h::kDesktopReasoningLabels[i])];
  }
  addPicker(@"Reasoning", self.reasoningPicker, @selector(reasoningPicked:), 0);
  [stack addArrangedSubview:modelCard];
  [modelCard.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
  [stack setCustomSpacing:2 afterView:modelCard];

  self.customModelButton = GhostButton(@"Custom endpoint…", self,
                                       @selector(customModelPressed:));
  self.customModelButton.alignment = NSTextAlignmentLeft;
  ((FlatButton*)self.customModelButton).contentInsets = NSEdgeInsetsMake(0, 12, 0, 8);
  [stack addArrangedSubview:self.customModelButton];
  [self.customModelButton.heightAnchor constraintEqualToConstant:28].active = YES;
  [self.customModelButton.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
  [stack setCustomSpacing:12 afterView:self.customModelButton];

  [stack addArrangedSubview:SectionLabel(@"History")];
  [stack setCustomSpacing:4 afterView:stack.arrangedSubviews.lastObject];

  self.sessionTable = [[NSTableView alloc] init];
  self.sessionTable.headerView = nil;
  self.sessionTable.backgroundColor = [NSColor clearColor];
  self.sessionTable.gridStyleMask = NSTableViewGridNone;
  self.sessionTable.intercellSpacing = NSMakeSize(0, 2);
  self.sessionTable.rowHeight = 58;
  self.sessionTable.allowsEmptySelection = YES;
  self.sessionTable.focusRingType = NSFocusRingTypeNone;
  self.sessionTable.selectionHighlightStyle = NSTableViewSelectionHighlightStyleNone;
  NSTableColumn* historyColumn = [[NSTableColumn alloc] initWithIdentifier:@"session"];
  historyColumn.width = 214;
  [self.sessionTable addTableColumn:historyColumn];
  self.sessionTable.dataSource = self;
  self.sessionTable.delegate = self;
  NSScrollView* historyScroll = Scroll(self.sessionTable);
  historyScroll.contentView.drawsBackground = NO;
  [historyScroll setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationVertical];
  NSView* historyCard = CardView();
  [historyCard addSubview:historyScroll];
  [NSLayoutConstraint activateConstraints:@[
    [historyScroll.leadingAnchor constraintEqualToAnchor:historyCard.leadingAnchor],
    [historyScroll.trailingAnchor constraintEqualToAnchor:historyCard.trailingAnchor],
    [historyScroll.topAnchor constraintEqualToAnchor:historyCard.topAnchor],
    [historyScroll.bottomAnchor constraintEqualToAnchor:historyCard.bottomAnchor],
    [historyCard.heightAnchor constraintGreaterThanOrEqualToConstant:64],
  ]];
  [historyCard setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationVertical];
  self.historyEmptyLabel = Label(@"No saved conversations", 11, DimColor());
  self.historyEmptyLabel.translatesAutoresizingMaskIntoConstraints = NO;
  [historyCard addSubview:self.historyEmptyLabel];
  [NSLayoutConstraint activateConstraints:@[
    [self.historyEmptyLabel.centerXAnchor constraintEqualToAnchor:historyCard.centerXAnchor],
    [self.historyEmptyLabel.centerYAnchor constraintEqualToAnchor:historyCard.centerYAnchor],
  ]];
  [stack addArrangedSubview:historyCard];
  [historyCard.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
  [stack setCustomSpacing:12 afterView:historyCard];

  NSStackView* footer = [[NSStackView alloc] init];
  footer.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  footer.alignment = NSLayoutAttributeCenterY;
  footer.spacing = 8;
  footer.translatesAutoresizingMaskIntoConstraints = NO;
  self.connectionDot = [[NSView alloc] init];
  self.connectionDot.translatesAutoresizingMaskIntoConstraints = NO;
  self.connectionDot.wantsLayer = YES;
  self.connectionDot.layer.backgroundColor = DimColor().CGColor;
  self.connectionDot.layer.cornerRadius = 2.5;
  [self.connectionDot.widthAnchor constraintEqualToConstant:5].active = YES;
  [self.connectionDot.heightAnchor constraintEqualToConstant:5].active = YES;
  self.connection = Label(@"Starting local harness…", 10.5, DimColor());
  self.connection.lineBreakMode = NSLineBreakByTruncatingTail;
  [footer addArrangedSubview:self.connectionDot];
  [footer addArrangedSubview:self.connection];
  [stack addArrangedSubview:footer];
  [footer.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
}

- (void)buildCenter:(NSView*)center {
  NSTextField* title = Label(@"Harness", 22, InkColor(), YES);
  self.status = Label(@"Starting", 11, DimColor());
  self.status.alignment = NSTextAlignmentRight;
  self.status.lineBreakMode = NSLineBreakByTruncatingTail;
  self.errorLabel = Label(@"", 11, BadColor());
  self.errorLabel.hidden = YES;

  NSView* topLine = [[NSView alloc] init];
  topLine.wantsLayer = YES;
  topLine.layer.backgroundColor = LineSoftColor().CGColor;
  topLine.translatesAutoresizingMaskIntoConstraints = NO;

  NSView* composerLine = [[NSView alloc] init];
  composerLine.wantsLayer = YES;
  composerLine.layer.backgroundColor = LineSoftColor().CGColor;
  composerLine.translatesAutoresizingMaskIntoConstraints = NO;

  self.transcript = TextView();
  self.transcript.textContainerInset = NSMakeSize(30, 24);
  NSScrollView* scroll = Scroll(self.transcript);

  NSView* inputField = [[NSView alloc] init];
  inputField.translatesAutoresizingMaskIntoConstraints = NO;
  inputField.wantsLayer = YES;
  inputField.layer.backgroundColor = SurfaceColor().CGColor;
  inputField.layer.cornerRadius = 6;
  inputField.layer.borderWidth = 1;
  inputField.layer.borderColor = LineColor().CGColor;

  self.input = [[NSTextField alloc] init];
  self.input.bezeled = NO;
  self.input.drawsBackground = NO;
  self.input.focusRingType = NSFocusRingTypeNone;
  self.input.textColor = InkColor();
  self.input.font = [NSFont systemFontOfSize:14];
  self.input.placeholderAttributedString = [[NSAttributedString alloc]
      initWithString:@"Send a message…"
          attributes:@{
            NSFontAttributeName : [NSFont systemFontOfSize:14],
            NSForegroundColorAttributeName : DimColor(),
          }];
  self.input.delegate = self;
  self.input.translatesAutoresizingMaskIntoConstraints = NO;
  self.sendButton = PrimaryButton(@"Send", self, @selector(sendPressed:));
  self.sendButton.keyEquivalent = @"\r";
  self.sendButton.alignment = NSTextAlignmentCenter;
  self.cancelButton = GhostButton(@"Stop", self, @selector(cancelPressed:));
  self.cancelButton.alignment = NSTextAlignmentCenter;
  self.cancelButton.enabled = NO;

  for (NSView* view in @[title, self.status, topLine, composerLine, scroll, self.errorLabel,
                         inputField, self.cancelButton, self.sendButton]) {
    [center addSubview:view];
  }
  [inputField addSubview:self.input];

  [NSLayoutConstraint activateConstraints:@[
    [title.leadingAnchor constraintEqualToAnchor:center.leadingAnchor constant:30],
    [title.topAnchor constraintEqualToAnchor:center.topAnchor constant:22],
    [self.status.trailingAnchor constraintEqualToAnchor:center.trailingAnchor constant:-30],
    [self.status.centerYAnchor constraintEqualToAnchor:title.centerYAnchor],
    [self.status.leadingAnchor constraintGreaterThanOrEqualToAnchor:title.trailingAnchor constant:16],
    [topLine.leadingAnchor constraintEqualToAnchor:center.leadingAnchor],
    [topLine.trailingAnchor constraintEqualToAnchor:center.trailingAnchor],
    [topLine.topAnchor constraintEqualToAnchor:title.bottomAnchor constant:16],
    [topLine.heightAnchor constraintEqualToConstant:1],
    [scroll.leadingAnchor constraintEqualToAnchor:center.leadingAnchor],
    [scroll.trailingAnchor constraintEqualToAnchor:center.trailingAnchor],
    [scroll.topAnchor constraintEqualToAnchor:topLine.bottomAnchor],
    [scroll.bottomAnchor constraintEqualToAnchor:composerLine.topAnchor constant:-4],
    [composerLine.leadingAnchor constraintEqualToAnchor:center.leadingAnchor constant:30],
    [composerLine.trailingAnchor constraintEqualToAnchor:center.trailingAnchor constant:-30],
    [composerLine.heightAnchor constraintEqualToConstant:1],
    [composerLine.bottomAnchor constraintEqualToAnchor:inputField.topAnchor constant:-16],
    [self.errorLabel.leadingAnchor constraintEqualToAnchor:center.leadingAnchor constant:30],
    [self.errorLabel.trailingAnchor constraintEqualToAnchor:center.trailingAnchor constant:-30],
    [self.errorLabel.bottomAnchor constraintEqualToAnchor:composerLine.topAnchor constant:-8],
    [inputField.leadingAnchor constraintEqualToAnchor:center.leadingAnchor constant:30],
    [inputField.trailingAnchor constraintEqualToAnchor:self.cancelButton.leadingAnchor constant:-8],
    [inputField.bottomAnchor constraintEqualToAnchor:center.bottomAnchor constant:-20],
    [inputField.heightAnchor constraintEqualToConstant:42],
    [self.input.leadingAnchor constraintEqualToAnchor:inputField.leadingAnchor constant:14],
    [self.input.trailingAnchor constraintEqualToAnchor:inputField.trailingAnchor constant:-14],
    [self.input.centerYAnchor constraintEqualToAnchor:inputField.centerYAnchor],
    [self.input.heightAnchor constraintEqualToConstant:24],
    [self.cancelButton.trailingAnchor constraintEqualToAnchor:self.sendButton.leadingAnchor constant:-4],
    [self.cancelButton.centerYAnchor constraintEqualToAnchor:inputField.centerYAnchor],
    [self.cancelButton.widthAnchor constraintEqualToConstant:56],
    [self.cancelButton.heightAnchor constraintEqualToConstant:34],
    [self.sendButton.trailingAnchor constraintEqualToAnchor:center.trailingAnchor constant:-30],
    [self.sendButton.centerYAnchor constraintEqualToAnchor:inputField.centerYAnchor],
    [self.sendButton.widthAnchor constraintEqualToConstant:76],
    [self.sendButton.heightAnchor constraintEqualToConstant:34],
  ]];
}

- (void)buildInspector:(NSView*)inspector {
  self.inspectorTitle = Label(@"Workspace", 17, InkColor(), YES);
  self.refreshButton = GhostButton(@"Refresh", self, @selector(refreshPressed:));
  self.refreshButton.alignment = NSTextAlignmentCenter;
  ((FlatButton*)self.refreshButton).contentInsets = NSEdgeInsetsMake(0, 8, 0, 8);
  [self.refreshButton.heightAnchor constraintEqualToConstant:28].active = YES;
  [self.refreshButton.widthAnchor constraintEqualToConstant:64].active = YES;
  self.forkButton = GhostButton(@"Fork", self, @selector(forkPressed:));
  self.forkButton.alignment = NSTextAlignmentCenter;
  self.checkpointButton = GhostButton(@"Checkpoint", self, @selector(checkpointPressed:));
  self.checkpointButton.alignment = NSTextAlignmentCenter;
  self.inspectorBody = TextView();
  self.inspectorBody.textContainerInset = NSMakeSize(0, 2);
  NSScrollView* scroll = Scroll(self.inspectorBody);
  scroll.contentView.drawsBackground = NO;

  self.peerPopup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
  self.peerPopup.font = [NSFont systemFontOfSize:12];
  self.peerPopup.translatesAutoresizingMaskIntoConstraints = NO;
  self.useButton = GhostButton(@"Use", self, @selector(useCompute:));
  self.stopButton = GhostButton(@"Stop compute", self, @selector(stopCompute:));
  self.returnButton = GhostButton(@"Return to provider", self, @selector(stopCompute:));
  self.peerAskPopup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
  self.peerAskPopup.font = [NSFont systemFontOfSize:11.5];
  self.peerAskPopup.translatesAutoresizingMaskIntoConstraints = NO;
  [self.peerAskPopup.widthAnchor constraintEqualToConstant:104].active = YES;
  self.peerAskField = [[NSTextField alloc] init];
  self.peerAskField.placeholderString = @"Task for this peer session";
  self.peerAskField.font = [NSFont systemFontOfSize:11.5];
  self.peerAskField.translatesAutoresizingMaskIntoConstraints = NO;
  self.askPeerButton = GhostButton(@"Ask", self, @selector(sendPeerAsk:));
  self.askPeerButton.alignment = NSTextAlignmentCenter;
  [self.askPeerButton.heightAnchor constraintEqualToConstant:28].active = YES;
  [self.askPeerButton.widthAnchor constraintEqualToConstant:48].active = YES;
  self.peerAskRow = [[NSStackView alloc] init];
  self.peerAskRow.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  self.peerAskRow.alignment = NSLayoutAttributeCenterY;
  self.peerAskRow.spacing = 6;
  self.peerAskRow.distribution = NSStackViewDistributionFill;
  self.peerAskRow.translatesAutoresizingMaskIntoConstraints = NO;
  [self.peerAskRow addArrangedSubview:self.peerAskPopup];
  [self.peerAskRow addArrangedSubview:self.peerAskField];
  [self.peerAskRow addArrangedSubview:self.askPeerButton];
  self.peerReplyLabel = Label(@"", 11.5, MutedColor(), NO);
  self.peerReplyLabel.lineBreakMode = NSLineBreakByWordWrapping;
  self.peerReplyLabel.maximumNumberOfLines = 5;
  self.peerReplyLabel.usesSingleLineMode = NO;

  NSStackView* footerStack = [[NSStackView alloc] init];
  footerStack.orientation = NSUserInterfaceLayoutOrientationVertical;
  footerStack.alignment = NSLayoutAttributeLeading;
  footerStack.spacing = 6;
  footerStack.detachesHiddenViews = YES;
  footerStack.translatesAutoresizingMaskIntoConstraints = NO;
  for (NSButton* button in @[self.useButton, self.stopButton, self.returnButton]) {
    button.alignment = NSTextAlignmentCenter;
    [button.heightAnchor constraintEqualToConstant:30].active = YES;
  }
  [footerStack addArrangedSubview:self.peerPopup];
  [footerStack addArrangedSubview:self.useButton];
  [footerStack addArrangedSubview:self.stopButton];
  [footerStack addArrangedSubview:self.returnButton];
  [footerStack addArrangedSubview:self.peerAskRow];
  [footerStack addArrangedSubview:self.peerReplyLabel];
  self.peerPopup.hidden = YES;
  self.useButton.hidden = YES;
  self.stopButton.hidden = YES;
  self.returnButton.hidden = YES;
  self.peerAskRow.hidden = YES;
  self.peerReplyLabel.hidden = YES;

  NSStackView* sessionActions = [[NSStackView alloc] init];
  sessionActions.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  sessionActions.alignment = NSLayoutAttributeCenterY;
  sessionActions.spacing = 6;
  sessionActions.distribution = NSStackViewDistributionFillEqually;
  sessionActions.translatesAutoresizingMaskIntoConstraints = NO;
  for (NSButton* button in @[self.forkButton, self.checkpointButton]) {
    button.alignment = NSTextAlignmentCenter;
    [button.heightAnchor constraintEqualToConstant:30].active = YES;
    [sessionActions addArrangedSubview:button];
  }
  [footerStack addArrangedSubview:sessionActions];

  NSView* footerLine = [[NSView alloc] init];
  footerLine.translatesAutoresizingMaskIntoConstraints = NO;
  footerLine.wantsLayer = YES;
  footerLine.layer.backgroundColor = LineSoftColor().CGColor;

  for (NSView* view in @[self.inspectorTitle, self.refreshButton, scroll, footerLine, footerStack]) {
    [inspector addSubview:view];
  }
  [NSLayoutConstraint activateConstraints:@[
    [self.inspectorTitle.leadingAnchor constraintEqualToAnchor:inspector.leadingAnchor constant:20],
    [self.inspectorTitle.topAnchor constraintEqualToAnchor:inspector.topAnchor constant:22],
    [self.inspectorTitle.trailingAnchor constraintLessThanOrEqualToAnchor:self.refreshButton.leadingAnchor constant:-8],
    [self.refreshButton.trailingAnchor constraintEqualToAnchor:inspector.trailingAnchor constant:-20],
    [self.refreshButton.centerYAnchor constraintEqualToAnchor:self.inspectorTitle.centerYAnchor],
    [scroll.leadingAnchor constraintEqualToAnchor:inspector.leadingAnchor constant:20],
    [scroll.trailingAnchor constraintEqualToAnchor:inspector.trailingAnchor constant:-16],
    [scroll.topAnchor constraintEqualToAnchor:self.inspectorTitle.bottomAnchor constant:14],
    [footerLine.leadingAnchor constraintEqualToAnchor:inspector.leadingAnchor constant:20],
    [footerLine.trailingAnchor constraintEqualToAnchor:inspector.trailingAnchor constant:-20],
    [footerLine.bottomAnchor constraintEqualToAnchor:footerStack.topAnchor constant:-12],
    [footerLine.heightAnchor constraintEqualToConstant:1],
    [scroll.bottomAnchor constraintEqualToAnchor:footerLine.topAnchor constant:-8],
    [footerStack.leadingAnchor constraintEqualToAnchor:inspector.leadingAnchor constant:20],
    [footerStack.trailingAnchor constraintEqualToAnchor:inspector.trailingAnchor constant:-20],
    [footerStack.bottomAnchor constraintEqualToAnchor:inspector.bottomAnchor constant:-18],
    [self.peerPopup.widthAnchor constraintEqualToAnchor:footerStack.widthAnchor],
    [self.useButton.widthAnchor constraintEqualToAnchor:footerStack.widthAnchor],
    [self.stopButton.widthAnchor constraintEqualToAnchor:footerStack.widthAnchor],
    [self.returnButton.widthAnchor constraintEqualToAnchor:footerStack.widthAnchor],
    [self.peerAskRow.widthAnchor constraintEqualToAnchor:footerStack.widthAnchor],
    [self.peerReplyLabel.widthAnchor constraintEqualToAnchor:footerStack.widthAnchor],
    [sessionActions.widthAnchor constraintEqualToAnchor:footerStack.widthAnchor],
  ]];
}

- (void)selectPanel:(NSString*)panel {
  self.panel = panel;
  NSArray* keys = @[@"workspace", @"activity", @"tools", @"compute", @"model"];
  for (NSUInteger i = 0; i < _navButtons.count; ++i) {
    const BOOL active = [keys[i] isEqualToString:panel];
    NSButton* button = _navButtons[i];
    ((FlatButton*)button).selectedStyle = active;
    button.state = active ? NSControlStateValueOn : NSControlStateValueOff;
    [button setNeedsDisplay:YES];
  }
  [self renderInspector];
}

- (void)navPressed:(NSButton*)sender {
  NSArray* keys = @[@"workspace", @"activity", @"tools", @"compute", @"model"];
  if (sender.tag < 0 || sender.tag >= (NSInteger)keys.count) return;
  [self selectPanel:keys[sender.tag]];
}

// ⌘1–⌘5 open the same panels as the sidebar buttons.
- (void)panelShortcut:(NSMenuItem*)sender {
  NSArray* keys = @[@"workspace", @"activity", @"tools", @"compute", @"model"];
  if (sender.tag < 0 || sender.tag >= (NSInteger)keys.count) return;
  [self selectPanel:keys[sender.tag]];
}

- (void)showError:(NSString*)text {
  self.errorLabel.stringValue = text.length > 0 ? text : @"The action failed.";
  self.errorLabel.hidden = NO;
}

// The sidebar pickers read the same GET /api/model object as the PS5 page.
// They are rebuilt only when the current endpoint or model changes, so an open
// menu is not reset by the two-second state poll.
- (void)syncModelPickers {
  const ps5h::DesktopModelState current =
      ps5h::desktop_model_state(_model, _state);
  if (!current.found) return;
  const std::vector<ps5h::DesktopModelChoice> choices =
      ps5h::desktop_model_choices(_model, _state);
  const std::string pickerKey = ps5h::desktop_model_choice_key(choices);
  _syncingModel = YES;
  if (_modelPickerKey != pickerKey || self.modelPicker.numberOfItems == 0) {
    _modelPickerKey = pickerKey;
    _modelChoices = choices;
    [self.modelPicker removeAllItems];
    for (const ps5h::DesktopModelChoice& choice : choices) {
      [self.modelPicker addItemWithTitle:String(choice.label)];
    }
    if (self.modelPicker.numberOfItems == 0) {
      [self.modelPicker addItemWithTitle:@"Current endpoint"];
    }
    [self.modelPicker selectItemAtIndex:0];
  }
  // Rebuild the reply-budget rows when the model's published ceiling or the
  // stored value changes, so a larger model can be asked for its own maximum.
  const std::vector<ps5h::DesktopEffortChoice> effortRows =
      ps5h::desktop_effort_choices(current);
  std::string effortKey;
  for (const ps5h::DesktopEffortChoice& row : effortRows) {
    effortKey += row.label;
    effortKey += '\n';
  }
  if (_effortPickerKey != effortKey || self.effortPicker.numberOfItems == 0) {
    _effortPickerKey = effortKey;
    [self.effortPicker removeAllItems];
    for (const ps5h::DesktopEffortChoice& row : effortRows) {
      [self.effortPicker addItemWithTitle:String(row.label)];
    }
  }
  [self.effortPicker selectItemAtIndex:ps5h::desktop_effort_index(current)];
  [self.reasoningPicker selectItemAtIndex:
      ps5h::desktop_reasoning_index(current.reasoning_effort)];
  _syncingModel = NO;
}

- (void)applyModel:(const Json&)payload status:(NSString*)statusText {
  if (self.busy) {
    [self showError:@"Wait for the running turn"];
    [self syncModelPickers];
    return;
  }
  self.status.stringValue = statusText.length > 0 ? statusText : @"Updating model…";
  self.errorLabel.hidden = YES;
  Json request = payload;
  __weak AppDelegate* weakSelf = self;
  dispatch_async(_workQueue, ^{
    AppDelegate* owner = weakSelf;
    if (owner == nil) return;
    std::string error;
    const Json reply = owner->_client->apply_model(request, &error);
    const bool ok = error.empty() && reply["ok"].as_bool(false);
    dispatch_async(dispatch_get_main_queue(), ^{
      AppDelegate* strongSelf = weakSelf;
      if (strongSelf == nil) return;
      if (!ok) {
        [strongSelf showError:String(error.empty()
            ? reply["error"].as_string("model update failed") : error)];
        [strongSelf syncModelPickers];
        return;
      }
      strongSelf->_model = reply;
      [strongSelf syncModelPickers];
      strongSelf.status.stringValue = @"Model settings updated";
      [strongSelf renderInspector];
      [strongSelf pollNow];
    });
  });
}

- (void)modelPicked:(id)sender {
  (void)sender;
  if (_syncingModel) return;
  const NSInteger index = self.modelPicker.indexOfSelectedItem;
  if (index <= 0 ||
      static_cast<std::size_t>(index) >= _modelChoices.size()) {
    return;
  }
  const ps5h::DesktopModelState current =
      ps5h::desktop_model_state(_model, _state);
  const Json payload = ps5h::desktop_model_choice_body(
      _modelChoices[static_cast<std::size_t>(index)], current);
  [self applyModel:payload status:@"Switching model…"];
}

- (void)effortPicked:(id)sender {
  (void)sender;
  if (_syncingModel) return;
  bool ok = false;
  const ps5h::DesktopModelState current =
      ps5h::desktop_model_state(_model, _state);
  const Json payload = ps5h::desktop_effort_body(
      current, static_cast<int>(self.effortPicker.indexOfSelectedItem), &ok);
  if (!ok) return;
  [self applyModel:payload status:@"Setting reply budget…"];
}

- (void)reasoningPicked:(id)sender {
  (void)sender;
  if (_syncingModel) return;
  bool ok = false;
  const Json payload = ps5h::desktop_reasoning_body(
      static_cast<int>(self.reasoningPicker.indexOfSelectedItem), &ok);
  if (!ok) return;
  [self applyModel:payload status:@"Setting reasoning effort…"];
}

- (void)openFolderPressed:(id)sender {
  (void)sender;
  if (!self.ready || self.busy) return;
#if defined(PS5H_TEST_HOOKS)
  if (self.testFolderPath.length > 0) {
    NSString* folder = self.testFolderPath;
    self.testFolderPath = nil;
    [self switchWorkspace:folder];
    return;
  }
#endif
  NSOpenPanel* panel = [NSOpenPanel openPanel];
  panel.canChooseFiles = NO;
  panel.canChooseDirectories = YES;
  panel.canCreateDirectories = NO;
  panel.allowsMultipleSelection = NO;
  panel.prompt = @"Open";
  panel.message = @"Choose a project folder for reads, writes and project files.";
  __weak AppDelegate* weakSelf = self;
  [panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response) {
    AppDelegate* owner = weakSelf;
    if (owner == nil || response != NSModalResponseOK || panel.URL == nil) return;
    [owner switchWorkspace:panel.URL.path];
  }];
}

// The PS5 Model panel accepts any endpoint. This sheet gives the Mac the same
// reach without moving the quick pickers out of the sidebar.
- (void)customModelPressed:(id)sender {
  (void)sender;
  if (!self.ready || self.busy || self.customSheet != nil) return;
  const Json& provider = _state["provider"];
  NSWindow* sheet =
      [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 520, 496)
                                  styleMask:NSWindowStyleMaskTitled
                                    backing:NSBackingStoreBuffered
                                      defer:NO];
  sheet.title = @"Custom model endpoint";
  sheet.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
  NSView* content = sheet.contentView;
  content.wantsLayer = YES;
  content.layer.backgroundColor = BgColor().CGColor;
  NSStackView* stack = [[NSStackView alloc] init];
  stack.orientation = NSUserInterfaceLayoutOrientationVertical;
  stack.alignment = NSLayoutAttributeLeading;
  stack.spacing = 6;
  stack.translatesAutoresizingMaskIntoConstraints = NO;
  [content addSubview:stack];
  [NSLayoutConstraint activateConstraints:@[
    [stack.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:24],
    [stack.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-24],
    [stack.topAnchor constraintEqualToAnchor:content.topAnchor constant:22],
  ]];

  [stack addArrangedSubview:Label(@"Any OpenAI-compatible endpoint", 20, InkColor(), YES)];
  NSTextField* help = Label(@"The key is read from the named environment variable or key file. Its value is never shown again.", 11, MutedColor());
  help.maximumNumberOfLines = 2;
  help.lineBreakMode = NSLineBreakByWordWrapping;
  [stack addArrangedSubview:help];
  [help.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
  [stack setCustomSpacing:10 afterView:help];

  auto addField = [&](NSString* title, NSString* value, NSString* placeholder) {
    NSTextField* caption = SectionLabel(title);
    NSTextField* field = [NSTextField textFieldWithString:value ?: @""];
    field.placeholderString = placeholder;
    field.font = [NSFont systemFontOfSize:12.5];
    field.translatesAutoresizingMaskIntoConstraints = NO;
    [field.heightAnchor constraintEqualToConstant:24].active = YES;
    [stack addArrangedSubview:caption];
    [stack setCustomSpacing:2 afterView:caption];
    [stack addArrangedSubview:field];
    [field.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
    [stack setCustomSpacing:6 afterView:field];
    return field;
  };

  self.customBaseField = addField(@"Base URL",
      String(provider["base_url"].as_string()), @"https://api.example.com/v1");
  self.customModelField = addField(@"Model ID",
      String(provider["model"].as_string()), @"model-id");
  self.customKeyEnvField = addField(@"Key environment",
      String(provider["api_key_env"].as_string()), @"PROVIDER_API_KEY");
  self.customKeyFileField = addField(@"Key file",
      String(provider["api_key_file"].as_string()),
      @"/Users/me/.keys/provider");
  self.customTemperatureField = addField(@"Temperature · 0 to 2",
      [NSString stringWithFormat:@"%g", provider["temperature"].as_number(0.2)],
      @"0.2");
  self.customMaxTokensField = addField(@"Reply budget · 0 = provider default",
      [NSString stringWithFormat:@"%g", provider["max_tokens"].as_number(0)],
      @"4096");

  self.customLocalCheck = [NSButton
      checkboxWithTitle:@"Run on this Mac (built-in GGUF)"
                 target:nil
                 action:nil];
  self.customLocalCheck.font = [NSFont systemFontOfSize:11];
  self.customLocalCheck.state = provider["local"].as_bool(false)
                                    ? NSControlStateValueOn
                                    : NSControlStateValueOff;
  self.customLocalCheck.translatesAutoresizingMaskIntoConstraints = NO;
  [stack addArrangedSubview:self.customLocalCheck];
  [stack setCustomSpacing:6 afterView:self.customLocalCheck];
  self.customLocalPathField = addField(@"Local GGUF path",
      String(provider["local_model_path"].as_string()),
      @"/Users/me/models/model.gguf");

  self.customErrorLabel = Label(@"", 10, BadColor());
  self.customErrorLabel.hidden = YES;
  [stack addArrangedSubview:self.customErrorLabel];
  [self.customErrorLabel.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
  [stack setCustomSpacing:8 afterView:self.customErrorLabel];

  NSButton* cancel = PlainButton(@"Cancel", self, @selector(cancelCustomModel:));
  NSButton* apply = PrimaryButton(@"Apply", self, @selector(applyCustomModel:));
  apply.keyEquivalent = @"\r";
  for (NSButton* button in @[cancel, apply]) {
    button.alignment = NSTextAlignmentCenter;
    [button.widthAnchor constraintEqualToConstant:88].active = YES;
    [button.heightAnchor constraintEqualToConstant:30].active = YES;
  }
  NSView* buttonSpacer = [[NSView alloc] init];
  [buttonSpacer setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
  NSStackView* buttons = [NSStackView stackViewWithViews:@[ buttonSpacer, cancel, apply ]];
  buttons.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  buttons.alignment = NSLayoutAttributeCenterY;
  buttons.spacing = 8;
  buttons.translatesAutoresizingMaskIntoConstraints = NO;
  [stack addArrangedSubview:buttons];
  [buttons.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;

  self.customSheet = sheet;
  __weak AppDelegate* weakSelf = self;
  [self.window beginSheet:sheet completionHandler:^(NSModalResponse response) {
    (void)response;
    AppDelegate* owner = weakSelf;
    if (owner != nil) owner.customSheet = nil;
  }];
}

- (void)cancelCustomModel:(id)sender {
  (void)sender;
  if (self.customSheet == nil) return;
  [self.window endSheet:self.customSheet];
  self.customSheet = nil;
}

- (void)applyCustomModel:(id)sender {
  (void)sender;
  if (self.customSheet == nil) return;
  const std::string base = FieldText(self.customBaseField);
  const std::string model = FieldText(self.customModelField);
  const std::string keyEnv = FieldText(self.customKeyEnvField);
  const std::string keyFile = FieldText(self.customKeyFileField);
  const std::string localPath = FieldText(self.customLocalPathField);
  const bool local = self.customLocalCheck.state == NSControlStateValueOn;
  auto refuse = [self](NSString* message) {
    self.customErrorLabel.stringValue = message;
    self.customErrorLabel.hidden = NO;
  };
  if (base.empty() || model.empty()) {
    refuse(@"Base URL and model ID are required.");
    return;
  }
  if (local && localPath.empty()) {
    refuse(@"A GGUF path is required for the built-in model.");
    return;
  }
  double temperature = 0.2;
  const std::string temperatureText = FieldText(self.customTemperatureField);
  if (!temperatureText.empty()) {
    char* end = nullptr;
    errno = 0;
    temperature = std::strtod(temperatureText.c_str(), &end);
    if (errno != 0 || end == temperatureText.c_str() || *end != '\0' ||
        !std::isfinite(temperature) || temperature < 0.0 || temperature > 2.0) {
      refuse(@"Temperature must be a number between 0 and 2.");
      return;
    }
  }
  int maxTokens = 0;
  const std::string tokensText = FieldText(self.customMaxTokensField);
  if (!tokensText.empty()) {
    char* end = nullptr;
    errno = 0;
    const long value = std::strtol(tokensText.c_str(), &end, 10);
    if (errno != 0 || end == tokensText.c_str() || *end != '\0' || value < 0 ||
        value > ps5h::kProtocolMaxOutputTokens) {
      refuse(@"Reply budget must be an integer between 0 and "
             @"2147483647.");
      return;
    }
    maxTokens = static_cast<int>(value);
  }
  Json payload = Json::object();
  payload["base_url"] = base;
  payload["model"] = model;
  payload["local"] = local;
  payload["local_model_path"] = local ? localPath : std::string();
  payload["api_key_env"] = local ? std::string() : keyEnv;
  payload["api_key_file"] = local ? std::string() : keyFile;
  payload["temperature"] = temperature;
  payload["max_tokens"] = static_cast<double>(maxTokens);
  [self.window endSheet:self.customSheet];
  self.customSheet = nil;
  [self applyModel:payload status:@"Applying custom endpoint…"];
}

// The live sandbox and approval switch. It changes the same policy object the
// tools use; the server refuses the change while a turn runs.
- (void)accessPressed:(id)sender {
  (void)sender;
  if (!self.ready || self.busy || self.accessSheet != nil) return;
  NSArray* modeIds = @[ @"read-only", @"workspace-write", @"full-access" ];
  NSArray* policyIds = @[ @"never", @"smart", @"manual" ];
  NSWindow* sheet =
      [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 460, 280)
                                  styleMask:NSWindowStyleMaskTitled
                                    backing:NSBackingStoreBuffered
                                      defer:NO];
  sheet.title = @"Sandbox and approvals";
  sheet.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
  NSView* content = sheet.contentView;
  content.wantsLayer = YES;
  content.layer.backgroundColor = BgColor().CGColor;
  NSStackView* stack = [[NSStackView alloc] init];
  stack.orientation = NSUserInterfaceLayoutOrientationVertical;
  stack.alignment = NSLayoutAttributeLeading;
  stack.spacing = 6;
  stack.translatesAutoresizingMaskIntoConstraints = NO;
  [content addSubview:stack];
  [NSLayoutConstraint activateConstraints:@[
    [stack.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:24],
    [stack.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-24],
    [stack.topAnchor constraintEqualToAnchor:content.topAnchor constant:22],
  ]];

  [stack addArrangedSubview:Label(@"Access for this workspace", 20, InkColor(), YES)];
  NSTextField* help = Label(@"The change applies to the next tool call. A running turn keeps the access it started with.", 11, MutedColor());
  help.maximumNumberOfLines = 2;
  help.lineBreakMode = NSLineBreakByWordWrapping;
  [stack addArrangedSubview:help];
  [help.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
  [stack setCustomSpacing:12 afterView:help];

  const Json& sandbox = _state["sandbox"];
  const std::string currentMode = sandbox["mode"].as_string("workspace-write");
  const std::string currentPolicy = sandbox["approval_policy"].as_string("never");

  [stack addArrangedSubview:SectionLabel(@"Sandbox")];
  self.accessModePicker = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
  self.accessModePicker.font = [NSFont systemFontOfSize:12];
  self.accessModePicker.translatesAutoresizingMaskIntoConstraints = NO;
  [self.accessModePicker.heightAnchor constraintEqualToConstant:28].active = YES;
  for (NSString* title in @[ @"Read-only", @"Workspace write", @"Full access" ]) {
    [self.accessModePicker addItemWithTitle:title];
  }
  const NSUInteger modeIndex =
      [modeIds indexOfObject:String(currentMode)];
  [self.accessModePicker selectItemAtIndex:
      modeIndex == NSNotFound ? 1 : (NSInteger)modeIndex];
  [stack addArrangedSubview:self.accessModePicker];
  [self.accessModePicker.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
  [stack setCustomSpacing:10 afterView:self.accessModePicker];

  [stack addArrangedSubview:SectionLabel(@"Approvals")];
  self.accessPolicyPicker = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
  self.accessPolicyPicker.font = [NSFont systemFontOfSize:12];
  self.accessPolicyPicker.translatesAutoresizingMaskIntoConstraints = NO;
  [self.accessPolicyPicker.heightAnchor constraintEqualToConstant:28].active = YES;
  for (NSString* title in @[ @"Never ask", @"Smart · risky only", @"Always ask" ]) {
    [self.accessPolicyPicker addItemWithTitle:title];
  }
  const NSUInteger policyIndex =
      [policyIds indexOfObject:String(currentPolicy)];
  [self.accessPolicyPicker selectItemAtIndex:
      policyIndex == NSNotFound ? 0 : (NSInteger)policyIndex];
  [stack addArrangedSubview:self.accessPolicyPicker];
  [self.accessPolicyPicker.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
  [stack setCustomSpacing:8 afterView:self.accessPolicyPicker];

  NSTextField* note = Label(@"Full access removes the file boundary. The harness asks before it applies that choice.", 11, MutedColor());
  note.maximumNumberOfLines = 2;
  note.lineBreakMode = NSLineBreakByWordWrapping;
  [stack addArrangedSubview:note];
  [note.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;

  self.accessErrorLabel = Label(@"", 10, BadColor());
  self.accessErrorLabel.hidden = YES;
  [stack addArrangedSubview:self.accessErrorLabel];
  [self.accessErrorLabel.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
  [stack setCustomSpacing:6 afterView:self.accessErrorLabel];

  NSButton* cancel = PlainButton(@"Cancel", self, @selector(cancelAccess:));
  NSButton* apply = PrimaryButton(@"Apply", self, @selector(applyAccessPressed:));
  apply.keyEquivalent = @"\r";
  for (NSButton* button in @[cancel, apply]) {
    button.alignment = NSTextAlignmentCenter;
    [button.widthAnchor constraintEqualToConstant:88].active = YES;
    [button.heightAnchor constraintEqualToConstant:30].active = YES;
  }
  NSView* buttonSpacer = [[NSView alloc] init];
  [buttonSpacer setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
  NSStackView* buttons = [NSStackView stackViewWithViews:@[ buttonSpacer, cancel, apply ]];
  buttons.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  buttons.alignment = NSLayoutAttributeCenterY;
  buttons.spacing = 8;
  buttons.translatesAutoresizingMaskIntoConstraints = NO;
  [stack addArrangedSubview:buttons];
  [buttons.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;

  self.accessSheet = sheet;
  __weak AppDelegate* weakSelf = self;
  [self.window beginSheet:sheet completionHandler:^(NSModalResponse response) {
    (void)response;
    AppDelegate* owner = weakSelf;
    if (owner != nil) owner.accessSheet = nil;
  }];
}

- (void)cancelAccess:(id)sender {
  (void)sender;
  if (self.accessSheet == nil) return;
  [self.window endSheet:self.accessSheet];
  self.accessSheet = nil;
}

- (void)applyAccessPressed:(id)sender {
  (void)sender;
  if (self.accessSheet == nil) return;
  NSArray* modeIds = @[ @"read-only", @"workspace-write", @"full-access" ];
  NSArray* policyIds = @[ @"never", @"smart", @"manual" ];
  const NSInteger modeIndex = self.accessModePicker.indexOfSelectedItem;
  const NSInteger policyIndex = self.accessPolicyPicker.indexOfSelectedItem;
  if (modeIndex < 0 || modeIndex >= (NSInteger)modeIds.count ||
      policyIndex < 0 || policyIndex >= (NSInteger)policyIds.count) {
    self.accessErrorLabel.stringValue = @"Choose a sandbox and an approval policy.";
    self.accessErrorLabel.hidden = NO;
    return;
  }
  const std::string mode = [modeIds[(NSUInteger)modeIndex] UTF8String];
  Json payload = Json::object();
  payload["sandbox"] = mode;
  payload["approvals"] =
      std::string([policyIds[(NSUInteger)policyIndex] UTF8String]);
  const std::string currentMode = _state["sandbox"]["mode"].as_string("workspace-write");
  __weak AppDelegate* weakSelf = self;
  if (mode == "full-access" && currentMode != "full-access") {
    NSAlert* confirm = [[NSAlert alloc] init];
    confirm.alertStyle = NSAlertStyleWarning;
    confirm.messageText = @"Allow full access?";
    confirm.informativeText =
        @"The agent can read and change any file your user can. This applies to the next tool call.";
    [confirm addButtonWithTitle:@"Cancel"];
    [confirm addButtonWithTitle:@"Allow full access"];
    self.accessConfirm = confirm;
    [confirm beginSheetModalForWindow:self.accessSheet
                    completionHandler:^(NSModalResponse response) {
      AppDelegate* owner = weakSelf;
      if (owner == nil) return;
      owner.accessConfirm = nil;
      if (response != NSAlertSecondButtonReturn) return;
      [owner.window endSheet:owner.accessSheet];
      owner.accessSheet = nil;
      Json allowed = payload;
      allowed["confirm"] = true;
      [owner applyAccess:allowed status:@"Allowing full access…"];
    }];
    return;
  }
  [self.window endSheet:self.accessSheet];
  self.accessSheet = nil;
  [self applyAccess:payload status:@"Updating access…"];
}

- (void)applyAccess:(const Json&)payload status:(NSString*)statusText {
  if (self.busy) {
    [self showError:@"Wait for the running turn"];
    return;
  }
  self.status.stringValue = statusText.length > 0 ? statusText : @"Updating access…";
  self.errorLabel.hidden = YES;
  Json request = payload;
  __weak AppDelegate* weakSelf = self;
  dispatch_async(_workQueue, ^{
    AppDelegate* owner = weakSelf;
    if (owner == nil) return;
    std::string error;
    const Json reply = owner->_client->apply_access(request, &error);
    const bool ok = error.empty() && reply["ok"].as_bool(false);
    dispatch_async(dispatch_get_main_queue(), ^{
      AppDelegate* strongSelf = weakSelf;
      if (strongSelf == nil) return;
      if (!ok) {
        [strongSelf showError:String(error.empty()
            ? reply["error"].as_string("access update failed") : error)];
        return;
      }
      strongSelf.status.stringValue = @"Access updated";
      [strongSelf pollNow];
    });
  });
}

- (void)switchWorkspace:(NSString*)path {
  if (path.length == 0) return;
  self.ready = NO;
  self.busy = NO;
  self.opening = NO;
  self.openId = @"";
  self.approvalShown = @"";
  self.sendButton.enabled = NO;
  self.cancelButton.enabled = NO;
  self.status.stringValue = [NSString stringWithFormat:@"Opening %@…", path];
  self.errorLabel.hidden = YES;
  const std::string workspace = path.UTF8String ?: "";
  const std::vector<std::string> previous = _extraArgs;
  _extraArgs = ps5h::desktop_workspace_args(previous, workspace);
  __weak AppDelegate* weakSelf = self;
  dispatch_async(_workQueue, ^{
    AppDelegate* owner = weakSelf;
    if (owner == nil) return;
    owner->_client->shutdown();
    std::string error;
    const bool ok = owner->_client->launch(owner->_extraArgs, &error);
    if (!ok) {
      // A folder the harness rejects must not leave the window without a
      // backend. Start the previous workspace again and keep the error.
      owner->_extraArgs = previous;
      owner->_client->shutdown();
      std::string retryError;
      const bool restored =
          owner->_client->launch(owner->_extraArgs, &retryError);
      dispatch_async(dispatch_get_main_queue(), ^{
        AppDelegate* strongSelf = weakSelf;
        if (strongSelf == nil) return;
        strongSelf.ready = restored;
#if defined(PS5H_TEST_HOOKS)
        strongSelf.controlRollbackSeen = restored;
#endif
        strongSelf.status.stringValue =
            restored ? @"Folder not opened; previous workspace restored"
                     : @"Harness unavailable";
        if (!error.empty()) [strongSelf showError:String(error)];
        if (restored) {
          strongSelf.sendButton.enabled = YES;
          strongSelf.cancelButton.enabled = NO;
          strongSelf.input.enabled = YES;
          [strongSelf pollNow];
          [strongSelf refreshSessions];
        }
      });
      return;
    }
    dispatch_async(dispatch_get_main_queue(), ^{
      AppDelegate* strongSelf = weakSelf;
      if (strongSelf == nil) return;
      strongSelf.ready = YES;
      strongSelf.busy = NO;
      strongSelf.sendButton.enabled = YES;
      strongSelf.cancelButton.enabled = NO;
      strongSelf.input.enabled = YES;
      strongSelf.transcript.string = @"";
      [strongSelf appendTranscript:[NSString stringWithFormat:@"Opening folder\n%@", path]
                              role:@"HARNESS"];
      strongSelf->_sessions.clear();
      [strongSelf.sessionTable reloadData];
      strongSelf.status.stringValue = [NSString stringWithFormat:@"Opened %@", path];
      strongSelf.connection.stringValue = @"Connected to local harness";
      strongSelf.connection.textColor = MutedColor();
      strongSelf.connectionDot.layer.backgroundColor = MutedColor().CGColor;
      [strongSelf pollNow];
      [strongSelf refreshSessions];
    });
  });
}

#if defined(PS5H_TEST_HOOKS)
- (void)startControlTest {
  self.controlStep = 0;
  self.controlDeadline = [NSDate timeIntervalSinceReferenceDate] + 120.0;
  [self controlTestTick];
}

- (void)controlTestFail:(NSString*)reason {
  std::fprintf(stderr, "macos controls: %s\n", reason.UTF8String ?: "failed");
  [self controlTestFinish:1];
}

- (void)controlTestFinish:(int)code {
  if (self.controlTestFinished) return;
  self.controlTestFinished = YES;
  [self.timer invalidate];
  if (_client) _client->shutdown();
  if (g_control_peer != nullptr) {
    g_control_peer->stop();
    g_control_peer.reset();
  }
  const std::string root = self.controlRoot.UTF8String ?: "";
  if (!root.empty()) {
    const char* keep = std::getenv("PS5H_CONTROL_KEEP");
    if (keep != nullptr && *keep != '\0') {
      std::fprintf(stderr, "macos controls: kept %s\n", root.c_str());
    } else {
      std::error_code ignored;
      std::filesystem::remove_all(root, ignored);
    }
  }
  if (code == 0) {
    std::printf(
        "macos controls: ok access=full budget=65536 reasoning=xhigh "
        "peer=ok auto=ok\n");
  }
  std::fflush(stdout);
  std::exit(code);
}

// Each step asserts the running backend, not the widget titles. The pickers
// send their real actions, and the Open folder button runs the same action a
// click runs; only the native panel is replaced with a queued test path.
- (void)controlTestTick {
  if (self.controlTestFinished) return;
  const double now = [NSDate timeIntervalSinceReferenceDate];
  if (now > self.controlDeadline) {
    std::fprintf(stderr,
                 "macos controls: timeout step=%ld ready=%d items=%ld "
                 "model=%s rows=%zu rollback=%d status=%s\n",
                 static_cast<long>(self.controlStep), self.ready ? 1 : 0,
                 static_cast<long>(self.modelPicker.numberOfItems),
                 _state["provider"]["model"].as_string("none").c_str(),
                 _sessions.size(), self.controlRollbackSeen ? 1 : 0,
                 self.status.stringValue.UTF8String ?: "");
    for (const DesktopSessionRow& row : _sessions) {
      std::fprintf(stderr, "macos controls: row id=%s cwd=%s\n",
                   row.id.c_str(), row.cwd.c_str());
    }
    [self controlTestFail:@"timeout waiting for backend state"];
    return;
  }
  const Json provider = _state["provider"];
  switch (self.controlStep) {
    case 0: {
      if (!self.ready || self.modelPicker.numberOfItems < 2 ||
          !provider.is_object()) {
        break;
      }
      [self.modelPicker selectItemAtIndex:1];
      NSString* title = [self.modelPicker itemTitleAtIndex:1] ?: @"";
      self.controlExpectedModel =
          [[title componentsSeparatedByString:@" · "] lastObject];
      const std::string expected = self.controlExpectedModel.UTF8String ?: "";
      if (expected.empty()) {
        [self controlTestFail:@"the model picker has no second model"];
        return;
      }
      [self.modelPicker sendAction:self.modelPicker.action
                                to:self.modelPicker.target];
      self.controlStep = 1;
      self.controlDeadline = now + 15.0;
      break;
    }
    case 1: {
      const std::string expected = self.controlExpectedModel.UTF8String ?: "";
      if (expected.empty() || provider["model"].as_string() != expected) break;
      [self.effortPicker selectItemAtIndex:2];
      [self.effortPicker sendAction:self.effortPicker.action
                                 to:self.effortPicker.target];
      self.controlStep = 2;
      self.controlDeadline = now + 15.0;
      break;
    }
    case 2: {
      if (provider["max_tokens"].as_number() != 4096.0) break;
      [self.reasoningPicker selectItemAtIndex:
          ps5h::desktop_reasoning_index("high")];
      [self.reasoningPicker sendAction:self.reasoningPicker.action
                                    to:self.reasoningPicker.target];
      self.controlStep = 3;
      self.controlDeadline = now + 15.0;
      break;
    }
    case 3: {
      if (provider["reasoning_effort"].as_string() != "high") break;
      self.testFolderPath =
          [self.controlRoot stringByAppendingPathComponent:@"ws2"];
      [self.openFolderButton performClick:nil];
      self.controlStep = 4;
      self.controlDeadline = now + 45.0;
      break;
    }
    case 4: {
      if (!self.ready) break;
      const std::string root = self.controlRoot.UTF8String ?: "";
      const std::string wanted = ps5h::canonical_path(root + "/ws2");
      bool found = false;
      for (const DesktopSessionRow& row : _sessions) {
        if (row.cwd == wanted) found = true;
      }
      if (!found || !self.sendButton.enabled || !self.input.enabled) break;
      self.testFolderPath =
          [self.controlRoot stringByAppendingPathComponent:@"missing"];
      [self.openFolderButton performClick:nil];
      self.controlStep = 5;
      self.controlDeadline = now + 45.0;
      break;
    }
    case 5: {
      if (!self.ready) break;
      const std::string root = self.controlRoot.UTF8String ?: "";
      const std::string wanted = ps5h::canonical_path(root + "/ws2");
      bool found = false;
      for (const DesktopSessionRow& row : _sessions) {
        if (row.cwd == wanted) found = true;
      }
      const bool restored = self.controlRollbackSeen;
      if (!found || !restored || !self.sendButton.enabled ||
          !self.input.enabled || self.errorLabel.hidden ||
          self.errorLabel.stringValue.length == 0 || !_state.is_object()) {
        break;
      }
      self.controlStep = 6;
      self.controlDeadline = now + 20.0;
      break;
    }
    case 6: {
      if (self.accessSheet == nil && self.accessModePicker == nil) {
        [self.accessButton performClick:nil];
        break;
      }
      if (self.accessModePicker == nil || self.accessPolicyPicker == nil) break;
      [self.accessModePicker selectItemAtIndex:0];
      [self.accessPolicyPicker selectItemAtIndex:2];
      [self applyAccessPressed:nil];
      self.controlStep = 7;
      self.controlDeadline = now + 20.0;
      break;
    }
    case 7: {
      const Json& sandbox = _state["sandbox"];
      if (sandbox["mode"].as_string() != "read-only" ||
          sandbox["approval_policy"].as_string() != "manual") {
        break;
      }
      [self.accessButton performClick:nil];
      self.controlStep = 8;
      self.controlDeadline = now + 20.0;
      break;
    }
    case 8: {
      if (self.accessModePicker == nil || self.accessPolicyPicker == nil) break;
      [self.accessModePicker selectItemAtIndex:1];
      [self.accessPolicyPicker selectItemAtIndex:0];
      [self applyAccessPressed:nil];
      self.controlStep = 9;
      self.controlDeadline = now + 20.0;
      break;
    }
    case 9: {
      const Json& sandbox = _state["sandbox"];
      if (sandbox["mode"].as_string() != "workspace-write" ||
          sandbox["approval_policy"].as_string() != "never") {
        break;
      }
      [self.accessButton performClick:nil];
      self.controlStep = 10;
      self.controlDeadline = now + 20.0;
      break;
    }
    case 10: {
      if (self.accessModePicker == nil || self.accessPolicyPicker == nil) break;
      [self.accessModePicker selectItemAtIndex:2];
      [self.accessPolicyPicker selectItemAtIndex:2];
      [self applyAccessPressed:nil];
      self.controlStep = 11;
      self.controlDeadline = now + 20.0;
      break;
    }
    case 11: {
      if (self.accessConfirm == nil || self.accessConfirm.buttons.count < 2) break;
      [self.accessConfirm.buttons[1] performClick:nil];
      self.controlStep = 12;
      self.controlDeadline = now + 20.0;
      break;
    }
    case 12: {
      const Json& sandbox = _state["sandbox"];
      if (sandbox["mode"].as_string() != "full-access" ||
          sandbox["approval_policy"].as_string() != "manual") {
        break;
      }
      [self.accessButton performClick:nil];
      self.controlStep = 13;
      self.controlDeadline = now + 20.0;
      break;
    }
    case 13: {
      if (self.accessModePicker == nil || self.accessPolicyPicker == nil) break;
      [self.accessModePicker selectItemAtIndex:1];
      [self.accessPolicyPicker selectItemAtIndex:0];
      [self applyAccessPressed:nil];
      self.controlStep = 14;
      self.controlDeadline = now + 20.0;
      break;
    }
    case 14: {
      const Json& sandbox = _state["sandbox"];
      if (sandbox["mode"].as_string() != "workspace-write" ||
          sandbox["approval_policy"].as_string() != "never") {
        break;
      }
      // Publish model limits through the same form update the window uses,
      // then prove the real picker can reach the advertised ceiling.
      Json limits = Json::object();
      limits["max_tokens"] = 0.0;
      limits["max_output_tokens"] = 65536.0;
      limits["context_window"] = 1048576.0;
      limits["request_timeout_seconds"] = 3600.0;
      limits["reasoning_effort"] = "xhigh";
      [self applyModel:limits status:@"Applying model limits…"];
      self.controlStep = 15;
      self.controlDeadline = now + 20.0;
      break;
    }
    case 15: {
      if (provider["max_output_tokens"].as_number() != 65536.0 ||
          provider["context_window"].as_number() != 1048576.0 ||
          provider["request_timeout_seconds"].as_number() != 3600.0 ||
          provider["reasoning_effort"].as_string() != "xhigh" ||
          provider["max_tokens"].as_number() != 0.0 ||
          self.effortPicker.numberOfItems < 6) {
        break;
      }
      NSString* lastTitle =
          [self.effortPicker itemTitleAtIndex:self.effortPicker.numberOfItems - 1];
      const std::string last =
          lastTitle == nil ? std::string() : std::string(lastTitle.UTF8String);
      if (last.find("65,536") == std::string::npos) {
        [self controlTestFail:@"the effort picker has no model-max row"];
        return;
      }
      [self.effortPicker selectItemAtIndex:self.effortPicker.numberOfItems - 1];
      [self.effortPicker sendAction:self.effortPicker.action
                                 to:self.effortPicker.target];
      self.controlStep = 16;
      self.controlDeadline = now + 20.0;
      break;
    }
    case 16: {
      if (provider["max_tokens"].as_number() != 65536.0) break;
      g_control_peer = std::make_unique<ps5h_test::PeerServer>();
      if (!g_control_peer->start()) {
        [self controlTestFail:@"cannot start the test peer fixture"];
        return;
      }
      Json link = Json::object();
      link["name"] = "stub-peer";
      link["url"] = "http://127.0.0.1:" +
                    std::to_string(g_control_peer->port());
      link["token"] = "peer-token-0123456789";
      std::string error;
      const Json added = _client->post("/api/peers", link, &error, 10);
      if (!error.empty() || !added["ok"].as_bool(false)) {
        [self controlTestFail:[NSString
            stringWithFormat:@"cannot add the test peer: %@",
                             String(error.empty()
                                        ? added["error"].as_string("failed")
                                        : error)]];
        return;
      }
      _peers = _client->peers(&error);
      [self selectPanel:@"compute"];
      [self renderInspector];
      self.controlStep = 17;
      self.controlDeadline = now + 20.0;
      break;
    }
    case 17: {
      if (self.peerPopup.hidden || self.useButton.hidden) break;
      if (self.peerPopup.numberOfItems < 1 ||
          ![[self.peerPopup itemTitleAtIndex:0] isEqualToString:@"Auto (LAN pool)"]) {
        [self controlTestFail:@"Auto (LAN pool) is missing before probe"];
        return;
      }
      if (self.useButton.enabled) {
        [self controlTestFail:@"Auto must be disabled before a compute peer is probed"];
        return;
      }
      std::string error;
      const Json probed = _client->post("/api/peers/probe", Json::object(), &error, 20);
      if (!error.empty() || !probed["ok"].as_bool(false)) {
        [self controlTestFail:[NSString
            stringWithFormat:@"peer probe failed: %@",
                             String(error.empty()
                                        ? probed["error"].as_string("failed")
                                        : error)]];
        return;
      }
      _peers = probed;
      [self renderInspector];
      self.controlStep = 18;
      self.controlDeadline = now + 20.0;
      break;
    }
    case 18: {
      if (!self.useButton.enabled || self.peerPopup.hidden) break;
      if ([self.peerPopup indexOfItemWithTitle:@"stub-peer"] < 0) {
        [self controlTestFail:@"the probed peer is missing from the compute picker"];
        return;
      }
      [self.peerPopup selectItemWithTitle:@"Auto (LAN pool)"];
      [self.useButton performClick:nil];
      self.controlStep = 19;
      self.controlDeadline = now + 20.0;
      break;
    }
    case 19: {
      if (provider["compute_peer"].as_string() != "auto" ||
          _compute["route"].as_string() != "auto" || self.stopButton.hidden) {
        break;
      }
      [self.stopButton performClick:nil];
      self.controlStep = 20;
      self.controlDeadline = now + 20.0;
      break;
    }
    case 20: {
      if (!provider["compute_peer"].as_string().empty() ||
          !_compute["route"].as_string().empty()) {
        break;
      }
      [self selectPanel:@"tools"];
      [self renderInspector];
      if (self.peerAskRow.hidden ||
          [self.peerAskPopup indexOfItemWithTitle:@"stub-peer"] < 0) {
        break;
      }
      [self.peerAskPopup selectItemWithTitle:@"stub-peer"];
      self.peerAskField.stringValue = @"macos peer task";
      [self.askPeerButton performClick:nil];
      self.controlStep = 21;
      self.controlDeadline = now + 20.0;
      break;
    }
    case 21: {
      const std::string reply =
          self.peerReplyLabel.stringValue.UTF8String ?: "";
      if (!self.askPeerButton.enabled ||
          reply.find("peer echo: macos peer task") == std::string::npos) {
        break;
      }
      if (g_control_peer == nullptr ||
          g_control_peer->last_authorization() !=
              "Bearer peer-token-0123456789" ||
          g_control_peer->last_task() != "macos peer task") {
        [self controlTestFail:@"the native peer ask did not carry the task and token"];
        return;
      }
      [self controlTestFinish:0];
      return;
    }
    default:
      [self controlTestFail:@"unknown control test step"];
      return;
  }
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                               (int64_t)(100 * NSEC_PER_MSEC)),
                 dispatch_get_main_queue(), ^{
    [self controlTestTick];
  });
}
#endif

- (void)newSession:(id)sender {
  (void)sender;
  if (!self.ready) return;
  __weak AppDelegate* weakSelf = self;
  dispatch_async(_workQueue, ^{
    std::string error;
    self->_client->reset(&error);
    dispatch_async(dispatch_get_main_queue(), ^{
      AppDelegate* strongSelf = weakSelf;
      if (strongSelf == nil) return;
      strongSelf.transcript.string = @"";
      [strongSelf appendTranscript:@"New session. The workspace is ready." role:@"HARNESS"];
      [strongSelf pollNow];
      [strongSelf refreshSessions];
    });
  });
}

- (void)refreshPressed:(id)sender {
  (void)sender;
  [self pollNow];
  [self refreshSessions];
}

- (void)forkPressed:(id)sender {
  (void)sender;
  self.status.stringValue = @"Forking the session…";
  __weak AppDelegate* weakSelf = self;
  dispatch_async(_workQueue, ^{
    std::string error;
    const Json reply = self->_client->fork_session(&error);
    const std::string message = error.empty()
        ? "Forked session " + reply["id"].as_string()
        : error;
    dispatch_async(dispatch_get_main_queue(), ^{
      AppDelegate* strongSelf = weakSelf;
      if (strongSelf == nil) return;
      strongSelf.status.stringValue = String(message);
      [strongSelf pollNow];
      [strongSelf refreshSessions];
    });
  });
}

- (void)checkpointPressed:(id)sender {
  (void)sender;
  self.status.stringValue = @"Saving a checkpoint…";
  __weak AppDelegate* weakSelf = self;
  dispatch_async(_workQueue, ^{
    std::string error;
    const Json reply = self->_client->checkpoint(&error);
    const std::string message = error.empty()
        ? "Checkpoint " + reply["id"].as_string()
        : error;
    dispatch_async(dispatch_get_main_queue(), ^{
      AppDelegate* strongSelf = weakSelf;
      if (strongSelf == nil) return;
      strongSelf.status.stringValue = String(message);
      [strongSelf pollNow];
    });
  });
}

- (void)sendPressed:(id)sender {
  (void)sender;
  if (!self.ready || self.busy) return;
  std::string message = Trim(self.input.stringValue.UTF8String ?: "");
  if (message.empty()) return;
  self.input.stringValue = @"";
  [self appendTranscript:String(message) role:@"YOU"];
  self.busy = YES;
  self.sendButton.enabled = NO;
  self.cancelButton.enabled = YES;
  self.status.stringValue = @"Running a turn…";
  self.errorLabel.hidden = YES;
  __weak AppDelegate* weakSelf = self;
  auto streamed = std::make_shared<std::atomic<bool>>(false);
  dispatch_async(_workQueue, ^{
    std::string error;
    Json answer = self->_client->chat_stream(
        message,
        [weakSelf, streamed](const std::string& delta) {
          dispatch_async(dispatch_get_main_queue(), ^{
            AppDelegate* strongSelf = weakSelf;
            if (strongSelf == nil) return;
            if (!streamed->exchange(true)) {
              [strongSelf appendTranscript:@"" role:@"HARNESS"];
            }
            [strongSelf appendDelta:String(delta)];
          });
        },
        &error);
    const bool ok = error.empty() && answer["ok"].as_bool(false);
    const std::string reply = ok ? answer["answer"].as_string() :
                                   (error.empty() ? answer["error"].as_string("no answer") : error);
    dispatch_async(dispatch_get_main_queue(), ^{
      AppDelegate* strongSelf = weakSelf;
      if (strongSelf == nil) return;
      strongSelf.busy = NO;
      strongSelf.sendButton.enabled = YES;
      strongSelf.cancelButton.enabled = NO;
      if (ok) {
        if (streamed->load()) {
          [strongSelf appendDelta:@"\n"];
        } else {
          [strongSelf appendTranscript:String(reply.empty() ? "(no answer)" : reply) role:@"HARNESS"];
        }
        strongSelf.errorLabel.hidden = YES;
      } else {
        strongSelf.errorLabel.stringValue = String(reply);
        strongSelf.errorLabel.hidden = NO;
      }
      [strongSelf pollNow];
      [strongSelf refreshSessions];
    });
  });
}

- (void)cancelPressed:(id)sender {
  (void)sender;
  if (!self.busy) return;
  self.cancelButton.enabled = NO;
  self.status.stringValue = @"Cancelling…";
  __weak AppDelegate* weakSelf = self;
  dispatch_async(_workQueue, ^{
    std::string error;
    self->_client->cancel_chat(&error);
    dispatch_async(dispatch_get_main_queue(), ^{
      AppDelegate* strongSelf = weakSelf;
      if (strongSelf == nil) return;
      if (!error.empty()) {
        strongSelf.errorLabel.stringValue = String(error);
        strongSelf.errorLabel.hidden = NO;
      }
    });
  });
}

- (BOOL)control:(NSControl*)control textView:(NSTextView*)textView
    doCommandBySelector:(SEL)selector {
  (void)control;
  (void)textView;
  if (selector == @selector(insertNewline:)) {
    [self sendPressed:nil];
    return YES;
  }
  return NO;
}

- (void)appendTranscript:(NSString*)text role:(NSString*)role {
  NSTextStorage* storage = self.transcript.textStorage;
  if (storage.length > 0) {
    NSMutableParagraphStyle* gap = [[NSMutableParagraphStyle alloc] init];
    gap.minimumLineHeight = 16.0;
    gap.maximumLineHeight = 16.0;
    [storage appendAttributedString:[[NSAttributedString alloc]
        initWithString:@"\n\n"
            attributes:@{
              NSFontAttributeName : [NSFont systemFontOfSize:2],
              NSParagraphStyleAttributeName : gap,
            }]];
  }
  const BOOL user = [role isEqualToString:@"YOU"] ||
                    [role isEqualToString:@"You"];
  const BOOL error = [role isEqualToString:@"ERROR"] ||
                     [role isEqualToString:@"Error"];
  NSString* displayRole = error ? @"Error" : (user ? @"You" : @"Harness");
  NSMutableParagraphStyle* roleStyle = [[NSMutableParagraphStyle alloc] init];
  roleStyle.paragraphSpacingBefore = 0.0;
  roleStyle.paragraphSpacing = 4.0;
  NSMutableAttributedString* roleLine = [[NSMutableAttributedString alloc]
      initWithString:displayRole
          attributes:@{
            NSFontAttributeName : [NSFont systemFontOfSize:11
                                                    weight:NSFontWeightSemibold],
            NSForegroundColorAttributeName :
                error ? BadColor() : (user ? InkColor() : MutedColor()),
            NSParagraphStyleAttributeName : roleStyle,
          }];
  NSMutableParagraphStyle* bodyStyle = [[NSMutableParagraphStyle alloc] init];
  bodyStyle.lineSpacing = 4.5;
  bodyStyle.paragraphSpacing = 2.0;
  [roleLine appendAttributedString:[[NSAttributedString alloc]
      initWithString:[@"\n" stringByAppendingString:(text ?: @"")]
          attributes:@{
            NSFontAttributeName : [NSFont systemFontOfSize:14],
            NSForegroundColorAttributeName : InkColor(),
            NSParagraphStyleAttributeName : bodyStyle,
          }]];
  [storage appendAttributedString:roleLine];
  [self.transcript scrollRangeToVisible:NSMakeRange(storage.length, 0)];
}

- (void)appendDelta:(NSString*)text {
  if (text.length == 0) return;
  NSTextStorage* storage = self.transcript.textStorage;
  [storage appendAttributedString:[[NSAttributedString alloc]
      initWithString:text
          attributes:@{
            NSFontAttributeName : [NSFont systemFontOfSize:14],
            NSForegroundColorAttributeName : InkColor(),
          }]];
  [self.transcript scrollRangeToVisible:NSMakeRange(storage.length, 0)];
}

- (void)maybeShowApproval:(const Json&)state {
  const Json& pending = state["approval"];
  if (!pending.is_object()) {
    self.approvalShown = @"";
    return;
  }
  const std::string id = pending["id"].as_string();
  if (id.empty() || [self.approvalShown isEqualToString:String(id)]) return;
  self.approvalShown = String(id);
  NSString* summary = String(pending["summary"].as_string("The agent needs approval."));
  NSString* command = String(pending["command"].as_string());
  NSAlert* alert = [[NSAlert alloc] init];
  alert.alertStyle = NSAlertStyleWarning;
  alert.messageText = @"Approve this action?";
  alert.informativeText = command.length > 0
                              ? [NSString stringWithFormat:@"%@\n\n%@", summary, command]
                              : summary;
  [alert addButtonWithTitle:@"Approve once"];
  [alert addButtonWithTitle:@"Deny"];
  const BOOL approved = [alert runModal] == NSAlertFirstButtonReturn;
  __weak AppDelegate* weakSelf = self;
  dispatch_async(_workQueue, ^{
    Json body = Json::object();
    body["id"] = id;
    body["approved"] = approved;
    std::string error;
    self->_client->post("/api/approval", body, &error, 15);
    dispatch_async(dispatch_get_main_queue(), ^{
      AppDelegate* strongSelf = weakSelf;
      if (strongSelf == nil) return;
      strongSelf.approvalShown = @"";
      if (!error.empty()) {
        strongSelf.errorLabel.stringValue = String(error);
        strongSelf.errorLabel.hidden = NO;
      }
      [strongSelf pollNow];
    });
  });
}

- (void)tableViewSelectionDidChange:(NSNotification*)notification {
  (void)notification;
  if (self.applyingSelection) return;
  const NSInteger row = self.sessionTable.selectedRow;
  if (row < 0 || row >= (NSInteger)_sessions.size()) return;
  if (_sessions[static_cast<std::size_t>(row)].active) return;
  [self openSession:_sessions[static_cast<std::size_t>(row)].id];
}

- (NSInteger)numberOfRowsInTableView:(NSTableView*)tableView {
  (void)tableView;
  return (NSInteger)_sessions.size();
}

- (NSView*)tableView:(NSTableView*)tableView
   viewForTableColumn:(NSTableColumn*)tableColumn
                  row:(NSInteger)row {
  (void)tableColumn;
  if (row < 0 || row >= (NSInteger)_sessions.size()) return nil;
  NSTableCellView* cell = [tableView makeViewWithIdentifier:@"session-row" owner:self];
  if (cell == nil) {
    cell = [[NSTableCellView alloc] initWithFrame:NSMakeRect(0, 0, 214, 58)];
    cell.identifier = @"session-row";
    NSTextField* title = Label(@"", 12, InkColor(), YES);
    title.tag = 1001;
    title.lineBreakMode = NSLineBreakByTruncatingTail;
    NSTextField* meta = Label(@"", 9.5, MutedColor());
    meta.tag = 1003;
    meta.lineBreakMode = NSLineBreakByTruncatingTail;
    NSTextField* path = Label(@"", 9.5, DimColor());
    path.tag = 1004;
    path.lineBreakMode = NSLineBreakByTruncatingMiddle;
    for (NSTextField* field in @[title, meta, path]) [cell addSubview:field];
    [NSLayoutConstraint activateConstraints:@[
      [title.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:17],
      [title.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor constant:-10],
      [title.topAnchor constraintEqualToAnchor:cell.topAnchor constant:7],
      [meta.leadingAnchor constraintEqualToAnchor:title.leadingAnchor],
      [meta.trailingAnchor constraintEqualToAnchor:title.trailingAnchor],
      [meta.topAnchor constraintEqualToAnchor:title.bottomAnchor constant:3],
      [path.leadingAnchor constraintEqualToAnchor:title.leadingAnchor],
      [path.trailingAnchor constraintEqualToAnchor:title.trailingAnchor],
      [path.topAnchor constraintEqualToAnchor:meta.bottomAnchor constant:1],
    ]];
  }
  const DesktopSessionRow& session = _sessions[static_cast<std::size_t>(row)];
  [(NSTextField*)[cell viewWithTag:1001] setStringValue:String(session.title)];
  [(NSTextField*)[cell viewWithTag:1003]
      setStringValue:String(ps5h::desktop_session_meta(session))];
  [(NSTextField*)[cell viewWithTag:1004]
      setStringValue:String(ps5h::desktop_session_directory(session))];
  cell.toolTip = String(ps5h::desktop_session_directory(session));
  return cell;
}

- (NSTableRowView*)tableView:(NSTableView*)tableView
               rowViewForRow:(NSInteger)row {
  (void)tableView;
  SessionRowView* view = [[SessionRowView alloc] initWithFrame:NSZeroRect];
  view.activeRow = row >= 0 && row < (NSInteger)_sessions.size() &&
                   _sessions[static_cast<std::size_t>(row)].active;
  return view;
}

- (void)refreshSessions {
  if (!self.ready) return;
  __weak AppDelegate* weakSelf = self;
  dispatch_async(_workQueue, ^{
    AppDelegate* strongSelf = weakSelf;
    if (strongSelf == nil) return;
    std::string error;
    const Json reply = strongSelf->_client->sessions(&error);
    if (!error.empty()) return;
    auto rows = ps5h::desktop_session_rows(reply);
    dispatch_async(dispatch_get_main_queue(), ^{
      AppDelegate* owner = weakSelf;
      if (owner == nil) return;
      owner->_sessions = std::move(rows);
      owner.historyEmptyLabel.hidden = !owner->_sessions.empty();
      owner.applyingSelection = YES;
      [owner.sessionTable reloadData];
      NSInteger active = -1;
      for (std::size_t i = 0; i < owner->_sessions.size(); ++i) {
        if (owner->_sessions[i].active) {
          active = static_cast<NSInteger>(i);
          break;
        }
      }
      if (active >= 0) {
        [owner.sessionTable selectRowIndexes:[NSIndexSet indexSetWithIndex:static_cast<NSUInteger>(active)]
                            byExtendingSelection:NO];
        [owner.sessionTable scrollRowToVisible:active];
      } else {
        [owner.sessionTable deselectAll:nil];
      }
      owner.applyingSelection = NO;
    });
  });
}

- (void)openSession:(std::string)sessionId {
  if (!self.ready || self.busy || self.opening) return;
  self.opening = YES;
  self.status.stringValue = @"Opening saved session…";
  const std::string id = sessionId;
  __weak AppDelegate* weakSelf = self;
  dispatch_async(_workQueue, ^{
    AppDelegate* strongSelf = weakSelf;
    if (strongSelf == nil) return;
    std::string error;
    const Json reply = strongSelf->_client->open_session(id, &error);
    auto messages = ps5h::desktop_session_messages(reply);
    const bool ok = error.empty() && reply["ok"].as_bool(false);
    const std::string failure =
        error.empty() ? reply["error"].as_string("open failed") : error;
    dispatch_async(dispatch_get_main_queue(), ^{
      AppDelegate* owner = weakSelf;
      if (owner == nil) return;
      owner.opening = NO;
      if (!ok) {
        owner.errorLabel.stringValue = String(failure);
        owner.errorLabel.hidden = NO;
        owner.status.stringValue = @"Open failed";
        return;
      }
      owner.transcript.string = @"";
      for (const ps5h::DesktopMessage& message : messages) {
        [owner appendTranscript:String(message.content)
                            role:message.role == "user" ? @"YOU" : @"HARNESS"];
      }
      if (messages.empty()) {
        [owner appendTranscript:@"The saved session has no visible messages."
                            role:@"HARNESS"];
      }
      owner.errorLabel.hidden = YES;
      owner.status.stringValue =
          [NSString stringWithFormat:@"Opened %@", String(id)];
      [owner pollNow];
      [owner refreshSessions];
    });
  });
}

- (void)pollNow {
  if (!self.ready || self.polling) return;
  self.polling = YES;
  __weak AppDelegate* weakSelf = self;
  dispatch_async(_workQueue, ^{
    AppDelegate* self = weakSelf;
    if (self == nil) return;
    std::string error;
    Json state = self->_client->state(&error);
    Json peers = self->_client->peers(&error);
    Json compute = self->_client->compute(&error);
    Json model = self->_client->model(&error);
    const std::string stateError = error;
    dispatch_async(dispatch_get_main_queue(), ^{
      AppDelegate* strongSelf = weakSelf;
      if (strongSelf == nil) return;
      strongSelf.polling = NO;
      strongSelf->_state = state;
      strongSelf->_peers = peers;
      strongSelf->_compute = compute;
      strongSelf->_model = model;
      [strongSelf syncModelPickers];
      if (!stateError.empty() && !state.is_object()) {
        strongSelf.status.stringValue = @"Harness unavailable";
        strongSelf.status.textColor = BadColor();
      } else {
        strongSelf.status.textColor = MutedColor();
        const std::string modelName = state["model"].as_string("no model");
        const std::string sandbox = state["sandbox"]["label"].as_string(
            state["mode"].as_string("full"));
        const std::string policy = state["sandbox"]["approval_policy"].as_string(
            "never");
        strongSelf.status.stringValue =
            [NSString stringWithFormat:@"%@ · approvals %@ · %@",
                                       String(sandbox), String(policy),
                                       String(modelName)];
      }
      [strongSelf maybeShowApproval:state];
      [strongSelf renderInspector];
    });
  });
}

- (void)renderInspector {
  if (self.panel == nil) return;
  NSString* title = @"Workspace";
  NSMutableAttributedString* out = [[NSMutableAttributedString alloc] init];
  self.peerPopup.hidden = YES;
  self.useButton.hidden = YES;
  self.stopButton.hidden = YES;
  self.returnButton.hidden = YES;
  const Json& allPeers = _peers["peers"];
  const bool hasPeers = allPeers.is_array() && !allPeers.items().empty();
  if (hasPeers) {
    NSString* selected = self.peerAskPopup.titleOfSelectedItem;
    [self.peerAskPopup removeAllItems];
    for (const std::string& name : ps5h::desktop_peer_names(_peers)) {
      [self.peerAskPopup addItemWithTitle:String(name)];
    }
    if (selected != nil &&
        [self.peerAskPopup indexOfItemWithTitle:selected] >= 0) {
      [self.peerAskPopup selectItemWithTitle:selected];
    }
  }
  const bool peerPanel = [self.panel isEqualToString:@"tools"] ||
                         [self.panel isEqualToString:@"compute"];

  auto add = [&](NSString* text, CGFloat size, NSFontWeight weight,
                 NSColor* color, CGFloat before, CGFloat after,
                 CGFloat lineSpacing) {
    NSMutableParagraphStyle* paragraph = [[NSMutableParagraphStyle alloc] init];
    paragraph.paragraphSpacingBefore = before;
    paragraph.paragraphSpacing = after;
    paragraph.lineSpacing = lineSpacing;
    [out appendAttributedString:[[NSAttributedString alloc]
        initWithString:[text stringByAppendingString:@"\n"]
            attributes:@{
              NSFontAttributeName : [NSFont systemFontOfSize:size weight:weight],
              NSForegroundColorAttributeName : color,
              NSParagraphStyleAttributeName : paragraph,
            }]];
  };
  auto section = [&](NSString* text) {
    add(text, 10.5, NSFontWeightSemibold, MutedColor(), 16, 4, 1);
  };
  auto caption = [&](NSString* text) {
    add(text, 10, NSFontWeightRegular, DimColor(), 8, 1, 1);
  };
  auto value = [&](NSString* text) {
    add(text, 15.5, NSFontWeightSemibold, InkColor(), 0, 6, 2);
  };
  auto body = [&](NSString* text) {
    add(text, 12.5, NSFontWeightRegular, MutedColor(), 0, 4, 3);
  };
  NSNumberFormatter* numbers = [[NSNumberFormatter alloc] init];
  numbers.numberStyle = NSNumberFormatterDecimalStyle;
  auto format = [&](const Json& number) {
    NSNumber* value = @(number.as_number(0));
    return [numbers stringFromNumber:value] ?: @"0";
  };

  if ([self.panel isEqualToString:@"workspace"]) {
    title = @"Workspace";
    const Json& state = _state;
    body(@"Your workspace is online. The harness runs on this Mac. "
         "Files, tools and session stay local.");
    section(@"Session");
    caption(@"Messages");
    value(format(state["context"]["messages"]));
    caption(@"Context");
    value([NSString stringWithFormat:@"%@ / %@",
                                     format(state["context"]["chars"]),
                                     format(state["context"]["limit"])]);
    caption(@"Steps");
    value(format(state["usage"]["steps"]));
  } else if ([self.panel isEqualToString:@"activity"]) {
    title = @"Activity";
    section(@"Recent");
    const Json& events = _state["events"];
    if (!events.is_array() || events.items().empty()) {
      body(@"No activity yet.");
    } else {
      for (const Json& event : events.items()) {
        add([@"•  " stringByAppendingString:String(event.as_string())], 12.5,
            NSFontWeightRegular, InkColor(), 6, 2, 3);
      }
    }
  } else if ([self.panel isEqualToString:@"tools"]) {
    title = @"Tools";
    const Json& tools = _state["tools"];
    section([NSString stringWithFormat:@"%lu registered",
                                       (unsigned long)tools.items().size()]);
    for (const Json& tool : tools.items()) {
      add(String(tool["name"].as_string()), 12.5, NSFontWeightSemibold,
          InkColor(), 9, 1, 1);
      body(String(tool["description"].as_string()));
    }
    section(@"Peers");
    const Json& peers = _peers["peers"];
    if (!peers.is_array() || peers.items().empty()) {
      body(@"No peers configured.");
    } else {
      for (const Json& peer : peers.items()) {
        add([NSString stringWithFormat:@"•  %@ · %@",
              String(peer["name"].as_string()),
              String(peer["platform"].as_string())],
            12.5, NSFontWeightMedium, InkColor(), 6, 1, 1);
        body(String(peer["error"].as_string("ready")));
      }
    }
  } else if ([self.panel isEqualToString:@"compute"]) {
    title = @"LAN compute";
    const Json& local = _compute;
    const bool enabled = local["enabled"].as_bool(false);
    section(@"This machine");
    caption(@"Local model");
    value(enabled ? @"Shared" : @"Not shared");
    body(String(enabled ? "Ready for peer requests"
                        : "Start this node with --share-compute and --local-model"));
    caption(@"Model");
    value(String(local["model"].as_string("no local model")));
    if (local["busy"].as_bool(false)) {
      add(@"Busy with a peer request.", 11.5, NSFontWeightMedium,
          AccentColor(), 4, 2, 2);
    }
    section(@"Peer compute");
    bool anyCompute = false;
    for (const Json& peer : _peers["peers"].items()) {
      if (!peer["compute"].as_bool(false)) continue;
      anyCompute = true;
      add([NSString stringWithFormat:@"•  %@",
              String(peer["name"].as_string())],
          12.5, NSFontWeightMedium, InkColor(), 6, 1, 1);
      body(String(peer["compute_model"].as_string()));
    }
    const std::vector<std::string> choices =
        ps5h::desktop_compute_peer_names(_peers);
    if (!anyCompute) {
      body(hasPeers ? @"No peer advertises shared compute. Start the other node with --share-compute."
                    : @"No peer sessions are configured. Add them in the config file.");
    }
    if (!choices.empty()) {
      [self.peerPopup removeAllItems];
      for (const std::string& choice : choices) {
        [self.peerPopup addItemWithTitle:choice == "auto"
                                         ? @"Auto (LAN pool)"
                                         : String(choice)];
      }
      self.peerPopup.hidden = NO;
      self.useButton.hidden = NO;
      self.useButton.enabled = ps5h::desktop_compute_peer_ready(_peers);
    }
    const std::string route = _state["provider"]["compute_peer"].as_string();
    if (!route.empty()) {
      section(@"Route");
      caption(@"Active route");
      value(route == "auto" ? @"Auto (LAN pool)" : String(route));
      self.stopButton.hidden = NO;
      self.returnButton.hidden = NO;
    }
  } else if ([self.panel isEqualToString:@"model"]) {
    title = @"Model";
    const Json& provider = _state["provider"];
    const ps5h::DesktopModelState current =
        ps5h::desktop_model_state(_model, _state);
    section(@"Current");
    caption(@"Model");
    value(String(provider["model"].as_string("unknown")));
    caption(@"Base URL");
    add(String(provider["base_url"].as_string("not set")), 12.0,
        NSFontWeightMedium, InkColor(), 0, 4, 2);
    caption(@"Mode");
    value(String(_state["mode"].as_string("full")));
    caption(@"Reply budget");
    value(String(ps5h::desktop_effort_label(
        current, ps5h::desktop_effort_index(current))));
    caption(@"Reasoning effort");
    value(String(ps5h::desktop_reasoning_label(current.reasoning_effort)));
    section(@"Tips");
    add(@"Change these in the sidebar pickers. They apply to the next turn.\n"
         "Custom endpoint… sets any OpenAI-compatible base URL, model ID and key source.\n"
         "⌘1–⌘5 open a panel · ⌘O opens a folder.",
        11.5, NSFontWeightRegular, DimColor(), 0, 4, 3);
    const std::string route = provider["compute_peer"].as_string();
    if (!route.empty()) {
      section(@"Peer route");
      value(route == "auto" ? @"Auto (LAN pool)" : String(route));
      self.returnButton.hidden = NO;
    } else {
      body(@"Using the configured provider.");
    }
  }

  self.peerAskRow.hidden = !(peerPanel && hasPeers);
  self.peerReplyLabel.hidden = !(peerPanel && hasPeers &&
                                 self.peerReplyLabel.stringValue.length > 0);
  self.inspectorTitle.stringValue = title;
  self.inspectorBody.textStorage.attributedString = out;
  [self.inspectorBody scrollRangeToVisible:NSMakeRange(0, 0)];
}

- (void)useCompute:(id)sender {
  (void)sender;
  if (self.peerPopup.hidden) return;
  std::string peer = self.peerPopup.titleOfSelectedItem.UTF8String ?: "";
  if (peer.empty()) return;
  if (peer == "Auto (LAN pool)") peer = "auto";
  __weak AppDelegate* weakSelf = self;
  dispatch_async(_workQueue, ^{
    std::string error;
    self->_client->use_compute(peer, &error);
    dispatch_async(dispatch_get_main_queue(), ^{
      AppDelegate* strongSelf = weakSelf;
      if (strongSelf == nil) return;
      if (!error.empty()) {
        strongSelf.errorLabel.stringValue = String(error);
        strongSelf.errorLabel.hidden = NO;
      }
      [strongSelf pollNow];
    });
  });
}

- (void)sendPeerAsk:(id)sender {
  (void)sender;
  if (self.peerAskRow.hidden) return;
  NSString* peerTitle = self.peerAskPopup.titleOfSelectedItem ?: @"";
  NSString* trimmed = [self.peerAskField.stringValue
      stringByTrimmingCharactersInSet:[NSCharacterSet
                                          whitespaceAndNewlineCharacterSet]];
  if (peerTitle.length == 0 || trimmed.length == 0) {
    [self showError:@"Choose a peer and enter a task."];
    return;
  }
  const std::string peer = peerTitle.UTF8String ? peerTitle.UTF8String : "";
  const std::string task = trimmed.UTF8String ? trimmed.UTF8String : "";
  self.askPeerButton.enabled = NO;
  self.peerReplyLabel.stringValue =
      [NSString stringWithFormat:@"Waiting for %@…", peerTitle];
  self.peerReplyLabel.hidden = NO;
  __weak AppDelegate* weakSelf = self;
  dispatch_async(_workQueue, ^{
    std::string error;
    Json result = self->_client->ask_peer(peer, task, &error, 120);
    if (error.empty() && result.is_object() &&
        !result["ok"].as_bool(false)) {
      error = result["error"].as_string("peer ask failed");
    }
    std::string answer = result["answer"].as_string();
    if (error.empty() && answer.empty()) answer = "(empty answer)";
    dispatch_async(dispatch_get_main_queue(), ^{
      AppDelegate* strongSelf = weakSelf;
      if (strongSelf == nil) return;
      strongSelf.askPeerButton.enabled = YES;
      if (!error.empty()) {
        strongSelf.peerReplyLabel.stringValue = String(error);
        [strongSelf showError:String(error)];
      } else {
        strongSelf.peerReplyLabel.stringValue =
            [NSString stringWithFormat:@"%@: %@", String(peer), String(answer)];
        strongSelf.peerAskField.stringValue = @"";
        strongSelf.errorLabel.hidden = YES;
      }
      strongSelf.peerReplyLabel.hidden = NO;
    });
  });
}

- (void)stopCompute:(id)sender {
  (void)sender;
  __weak AppDelegate* weakSelf = self;
  dispatch_async(_workQueue, ^{
    std::string error;
    self->_client->stop_compute(&error);
    dispatch_async(dispatch_get_main_queue(), ^{
      AppDelegate* strongSelf = weakSelf;
      if (strongSelf == nil) return;
      if (!error.empty()) {
        strongSelf.errorLabel.stringValue = String(error);
        strongSelf.errorLabel.hidden = NO;
      }
      [strongSelf pollNow];
    });
  });
}

- (void)windowWillClose:(NSNotification*)notification {
  (void)notification;
  [self.timer invalidate];
  if (_client) _client->shutdown();
  [NSApp terminate:nil];
}

- (void)applicationWillTerminate:(NSNotification*)notification {
  (void)notification;
  [self.timer invalidate];
  if (_client) _client->shutdown();
}

@end

namespace {

void PrintUsage(void) {
  std::printf("ps5h-desktop — native PS5 Harness window\n\n"
              "Usage:\n"
              "  ps5h-desktop [--config <file>] [harness options]\n"
              "  ps5h-desktop --smoke\n"
#if defined(PS5H_TEST_HOOKS)
              "  ps5h-desktop-test --control-test\n"
              "  ps5h-desktop-test --custom-snapshot <png>\n"
              "  ps5h-desktop-test --access-snapshot <png>\n"
#endif
              "\n"
              "The native app starts its own local harness backend. It does not\n"
              "use a browser, WebView or Electron.\n");
}

int RunSmoke(const std::vector<std::string>& extra) {
  DesktopClient client;
  std::string error;
  if (!client.launch(extra, &error)) {
    std::fprintf(stderr, "desktop smoke: failed: %s\n", error.c_str());
    return 1;
  }
  Json node = client.get("/api/node", &error);
  Json state = client.state(&error);
  if (!error.empty() || !state.is_object()) {
    std::fprintf(stderr, "desktop smoke: failed: %s\n",
                 error.empty() ? "backend did not return state" : error.c_str());
    client.shutdown();
    return 1;
  }
  std::printf("desktop smoke: ok node=%s model=%s sandbox=%s approvals=%s\n",
              node["node"].as_string("harness").c_str(),
              state["model"].as_string("unknown").c_str(),
              state["sandbox"]["mode"].as_string("unknown").c_str(),
              state["sandbox"]["approval_policy"].as_string("unknown").c_str());
  client.shutdown();
  return 0;
}

}  // namespace

int main(int argc, const char* argv[]) {
  std::vector<std::string> extra;
  bool smoke = false;
  std::string snapshot;
  std::string open_session;
#if defined(PS5H_TEST_HOOKS)
  bool control_test = false;
  std::string custom_snapshot;
  std::string access_snapshot;
#endif
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--smoke") {
      smoke = true;
    } else if (arg == "--snapshot" && i + 1 < argc) {
      snapshot = argv[++i];
    } else if (arg == "--open" && i + 1 < argc) {
      open_session = argv[++i];
#if defined(PS5H_TEST_HOOKS)
    } else if (arg == "--control-test") {
      control_test = true;
    } else if (arg == "--custom-snapshot" && i + 1 < argc) {
      custom_snapshot = argv[++i];
    } else if (arg == "--access-snapshot" && i + 1 < argc) {
      access_snapshot = argv[++i];
#endif
    } else if (arg == "--help" || arg == "-h") {
      PrintUsage();
      return 0;
    } else {
      extra.push_back(arg);
    }
  }
  if (smoke) return RunSmoke(extra);

#if defined(PS5H_TEST_HOOKS)
  std::string control_root;
  if (control_test) {
    control_root = MakeControlTestRoot();
    SeedControlWorkspace(control_root);
    ::setenv("PS5H_HOME", (control_root + "/home").c_str(), 1);
    const std::string backend =
        (std::filesystem::current_path() / "build" / "harness").string();
    if (!std::filesystem::is_regular_file(backend)) {
      std::fprintf(stderr, "macos controls: backend not found: %s\n",
                   backend.c_str());
      return 1;
    }
    ::setenv("PS5H_DESKTOP_BACKEND", backend.c_str(), 1);
    extra.push_back("--workspace");
    extra.push_back(control_root + "/ws1");
    extra.push_back("--sandbox");
    extra.push_back("workspace-write");
  }
#endif

  @autoreleasepool {
    NSApplication* application = [NSApplication sharedApplication];
    [application setActivationPolicy:NSApplicationActivationPolicyRegular];
    AppDelegate* delegate = [[AppDelegate alloc]
        initWithArgs:extra
        snapshot:snapshot.empty() ? nil : String(snapshot)
        open:open_session.empty() ? nil : String(open_session)];
#if defined(PS5H_TEST_HOOKS)
    delegate.controlTest = control_test;
    delegate.controlRoot = String(control_root);
    delegate.customSnapshotPath =
        custom_snapshot.empty() ? nil : String(custom_snapshot);
    delegate.accessSnapshotPath =
        access_snapshot.empty() ? nil : String(access_snapshot);
#endif
    application.delegate = delegate;
    [application run];
  }
  return 0;
}
