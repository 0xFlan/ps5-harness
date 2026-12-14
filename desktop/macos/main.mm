#import <Cocoa/Cocoa.h>

#include "ps5h/desktop_client.h"
#include "ps5h/desktop_sessions.h"
#include "ps5h/json.h"

#include <atomic>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using ps5h::DesktopClient;
using ps5h::DesktopSessionRow;
using ps5h::Json;

namespace {

NSColor* Color(int red, int green, int blue, CGFloat alpha = 1.0) {
  return [NSColor colorWithSRGBRed:red / 255.0
                              green:green / 255.0
                               blue:blue / 255.0
                              alpha:alpha];
}

NSColor* BgColor() { return Color(5, 8, 14); }
NSColor* PanelColor() { return Color(9, 15, 25); }
NSColor* LineColor() { return Color(26, 41, 64); }
NSColor* InkColor() { return Color(238, 244, 255); }
NSColor* MutedColor() { return Color(142, 163, 191); }
NSColor* DimColor() { return Color(95, 117, 146); }
NSColor* GoodColor() { return Color(66, 211, 146); }
NSColor* BadColor() { return Color(255, 107, 125); }

NSTextField* Label(NSString* text, CGFloat size, NSColor* color, BOOL bold = NO) {
  NSTextField* label = [NSTextField labelWithString:text];
  label.font = bold ? [NSFont systemFontOfSize:size weight:NSFontWeightSemibold]
                    : [NSFont systemFontOfSize:size];
  label.textColor = color;
  label.translatesAutoresizingMaskIntoConstraints = NO;
  return label;
}

NSButton* PlainButton(NSString* title, id target, SEL action) {
  NSButton* button = [NSButton buttonWithTitle:title target:target action:action];
  button.bezelStyle = NSBezelStyleRounded;
  button.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
  button.translatesAutoresizingMaskIntoConstraints = NO;
  return button;
}

NSTextView* TextView(void) {
  NSTextView* view = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 600, 300)];
  view.editable = NO;
  view.selectable = YES;
  view.drawsBackground = NO;
  view.textColor = InkColor();
  view.font = [NSFont systemFontOfSize:13];
  view.textContainerInset = NSMakeSize(8, 10);
  view.autoresizingMask = NSViewWidthSizable;
  view.textContainer.widthTracksTextView = YES;
  return view;
}

NSScrollView* Scroll(NSView* document) {
  NSScrollView* scroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
  scroll.hasVerticalScroller = YES;
  scroll.hasHorizontalScroller = NO;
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

}  // namespace

@interface AppDelegate : NSObject <NSApplicationDelegate, NSTextFieldDelegate, NSWindowDelegate, NSTableViewDataSource, NSTableViewDelegate>
@property(nonatomic, strong) NSWindow* window;
@property(nonatomic, strong) NSTextView* transcript;
@property(nonatomic, strong) NSTextField* input;
@property(nonatomic, strong) NSTextField* connection;
@property(nonatomic, strong) NSTextField* status;
@property(nonatomic, strong) NSTextField* errorLabel;
@property(nonatomic, strong) NSTextField* inspectorTitle;
@property(nonatomic, strong) NSTextView* inspectorBody;
@property(nonatomic, strong) NSButton* sendButton;
@property(nonatomic, strong) NSButton* cancelButton;
@property(nonatomic, strong) NSButton* refreshButton;
@property(nonatomic, strong) NSButton* forkButton;
@property(nonatomic, strong) NSButton* checkpointButton;
@property(nonatomic, strong) NSPopUpButton* peerPopup;
@property(nonatomic, strong) NSButton* useButton;
@property(nonatomic, strong) NSButton* stopButton;
@property(nonatomic, strong) NSButton* returnButton;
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
      strongSelf.connection.stringValue = @"Connected to local harness";
      strongSelf.connection.textColor = GoodColor();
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
  [NSApp setMainMenu:main];
}

- (void)buildWindow {
  NSRect frame = NSMakeRect(0, 0, 1180, 760);
  NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                            NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
  self.window = [[NSWindow alloc] initWithContentRect:frame styleMask:style
                                              backing:NSBackingStoreBuffered defer:NO];
  self.window.title = @"PS5 Harness";
  self.window.minSize = NSMakeSize(960, 620);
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
  sidebar.layer.backgroundColor = PanelColor().CGColor;
  inspector.layer.backgroundColor = PanelColor().CGColor;

  [NSLayoutConstraint activateConstraints:@[
    [sidebar.leadingAnchor constraintEqualToAnchor:root.leadingAnchor],
    [sidebar.topAnchor constraintEqualToAnchor:root.topAnchor],
    [sidebar.bottomAnchor constraintEqualToAnchor:root.bottomAnchor],
    [sidebar.widthAnchor constraintEqualToConstant:230],
    [center.leadingAnchor constraintEqualToAnchor:sidebar.trailingAnchor],
    [center.topAnchor constraintEqualToAnchor:root.topAnchor],
    [center.bottomAnchor constraintEqualToAnchor:root.bottomAnchor],
    [center.trailingAnchor constraintEqualToAnchor:inspector.leadingAnchor],
    [inspector.topAnchor constraintEqualToAnchor:root.topAnchor],
    [inspector.bottomAnchor constraintEqualToAnchor:root.bottomAnchor],
    [inspector.trailingAnchor constraintEqualToAnchor:root.trailingAnchor],
    [inspector.widthAnchor constraintEqualToConstant:300],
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
  stack.spacing = 6;
  stack.translatesAutoresizingMaskIntoConstraints = NO;
  [sidebar addSubview:stack];
  [NSLayoutConstraint activateConstraints:@[
    [stack.leadingAnchor constraintEqualToAnchor:sidebar.leadingAnchor constant:16],
    [stack.trailingAnchor constraintEqualToAnchor:sidebar.trailingAnchor constant:-16],
    [stack.topAnchor constraintEqualToAnchor:sidebar.topAnchor constant:26],
  ]];

  NSTextField* brand = Label(@"PS5 Harness", 18, InkColor(), YES);
  NSTextField* sub = Label(@"Native desktop", 10, DimColor());
  [stack addArrangedSubview:brand];
  [stack addArrangedSubview:sub];
  [stack setCustomSpacing:18 afterView:sub];

  NSButton* newSession = PlainButton(@"New session", self, @selector(newSession:));
  newSession.alignment = NSTextAlignmentLeft;
  [newSession.widthAnchor constraintEqualToConstant:198].active = YES;
  [stack addArrangedSubview:newSession];
  [stack setCustomSpacing:18 afterView:newSession];

  NSArray* names = @[@"Workspace", @"Activity", @"Tools", @"Compute", @"Model"];
  NSArray* keys = @[@"workspace", @"activity", @"tools", @"compute", @"model"];
  for (NSUInteger i = 0; i < names.count; ++i) {
    NSButton* button = PlainButton(names[i], self, @selector(navPressed:));
    button.tag = (NSInteger)i;
    button.alignment = NSTextAlignmentLeft;
    [button.widthAnchor constraintEqualToConstant:198].active = YES;
    button.contentTintColor = MutedColor();
    [stack addArrangedSubview:button];
    [_navButtons addObject:button];
    (void)keys[i];
  }

  NSTextField* historyLabel = Label(@"History", 9, DimColor(), YES);
  [stack addArrangedSubview:historyLabel];
  [stack setCustomSpacing:5 afterView:historyLabel];

  self.sessionTable = [[NSTableView alloc] init];
  self.sessionTable.headerView = nil;
  self.sessionTable.backgroundColor = [NSColor clearColor];
  self.sessionTable.gridStyleMask = NSTableViewGridNone;
  self.sessionTable.intercellSpacing = NSMakeSize(0, 3);
  self.sessionTable.rowHeight = 70;
  self.sessionTable.allowsEmptySelection = YES;
  self.sessionTable.focusRingType = NSFocusRingTypeNone;
  NSTableColumn* historyColumn = [[NSTableColumn alloc] initWithIdentifier:@"session"];
  historyColumn.width = 198;
  [self.sessionTable addTableColumn:historyColumn];
  self.sessionTable.dataSource = self;
  self.sessionTable.delegate = self;
  NSScrollView* historyScroll = Scroll(self.sessionTable);
  [historyScroll setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationVertical];
  [historyScroll.heightAnchor constraintGreaterThanOrEqualToConstant:140].active = YES;
  [stack addArrangedSubview:historyScroll];
  [historyScroll.widthAnchor constraintEqualToConstant:198].active = YES;

  self.connection = Label(@"Starting local harness…", 11, MutedColor());
  [stack addArrangedSubview:self.connection];
  [NSLayoutConstraint activateConstraints:@[
    [stack.bottomAnchor constraintEqualToAnchor:sidebar.bottomAnchor constant:-16],
  ]];
}

- (void)buildCenter:(NSView*)center {
  NSTextField* title = Label(@"Harness workspace", 24, InkColor(), YES);
  NSTextField* crumb = Label(@"PS HARNESS / DESKTOP", 9, DimColor());
  self.status = Label(@"Starting", 11, MutedColor());
  self.status.alignment = NSTextAlignmentRight;
  self.errorLabel = Label(@"", 11, BadColor());
  self.errorLabel.hidden = YES;

  NSView* topLine = [[NSView alloc] init];
  topLine.wantsLayer = YES;
  topLine.layer.backgroundColor = LineColor().CGColor;
  topLine.translatesAutoresizingMaskIntoConstraints = NO;

  self.transcript = TextView();
  NSScrollView* scroll = Scroll(self.transcript);

  self.input = [[NSTextField alloc] init];
  self.input.placeholderString = @"Send a message…";
  self.input.font = [NSFont systemFontOfSize:14];
  self.input.delegate = self;
  self.input.translatesAutoresizingMaskIntoConstraints = NO;
  self.sendButton = PlainButton(@"Send", self, @selector(sendPressed:));
  self.sendButton.keyEquivalent = @"\r";
  self.cancelButton = PlainButton(@"Stop", self, @selector(cancelPressed:));
  self.cancelButton.enabled = NO;

  for (NSView* view in @[title, crumb, self.status, topLine, scroll, self.errorLabel, self.input, self.cancelButton, self.sendButton]) {
    view.translatesAutoresizingMaskIntoConstraints = NO;
    [center addSubview:view];
  }

  [NSLayoutConstraint activateConstraints:@[
    [crumb.leadingAnchor constraintEqualToAnchor:center.leadingAnchor constant:28],
    [crumb.topAnchor constraintEqualToAnchor:center.topAnchor constant:20],
    [title.leadingAnchor constraintEqualToAnchor:crumb.leadingAnchor],
    [title.topAnchor constraintEqualToAnchor:crumb.bottomAnchor constant:3],
    [self.status.trailingAnchor constraintEqualToAnchor:center.trailingAnchor constant:-28],
    [self.status.centerYAnchor constraintEqualToAnchor:title.centerYAnchor],
    [self.status.leadingAnchor constraintGreaterThanOrEqualToAnchor:title.trailingAnchor constant:12],
    [topLine.leadingAnchor constraintEqualToAnchor:center.leadingAnchor],
    [topLine.trailingAnchor constraintEqualToAnchor:center.trailingAnchor],
    [topLine.topAnchor constraintEqualToAnchor:title.bottomAnchor constant:17],
    [topLine.heightAnchor constraintEqualToConstant:1],
    [scroll.leadingAnchor constraintEqualToAnchor:center.leadingAnchor constant:20],
    [scroll.trailingAnchor constraintEqualToAnchor:center.trailingAnchor constant:-20],
    [scroll.topAnchor constraintEqualToAnchor:topLine.bottomAnchor constant:8],
    [self.errorLabel.leadingAnchor constraintEqualToAnchor:scroll.leadingAnchor constant:8],
    [self.errorLabel.trailingAnchor constraintEqualToAnchor:scroll.trailingAnchor],
    [self.errorLabel.bottomAnchor constraintEqualToAnchor:self.input.topAnchor constant:-7],
    [self.input.leadingAnchor constraintEqualToAnchor:scroll.leadingAnchor],
    [self.input.trailingAnchor constraintEqualToAnchor:self.cancelButton.leadingAnchor constant:-9],
    [self.input.bottomAnchor constraintEqualToAnchor:center.bottomAnchor constant:-22],
    [self.input.heightAnchor constraintEqualToConstant:32],
    [self.cancelButton.trailingAnchor constraintEqualToAnchor:self.sendButton.leadingAnchor constant:-7],
    [self.cancelButton.centerYAnchor constraintEqualToAnchor:self.input.centerYAnchor],
    [self.cancelButton.widthAnchor constraintEqualToConstant:58],
    [self.sendButton.trailingAnchor constraintEqualToAnchor:scroll.trailingAnchor],
    [self.sendButton.centerYAnchor constraintEqualToAnchor:self.input.centerYAnchor],
    [self.sendButton.widthAnchor constraintEqualToConstant:72],
    [scroll.bottomAnchor constraintEqualToAnchor:self.errorLabel.topAnchor constant:-3],
  ]];
}

- (void)buildInspector:(NSView*)inspector {
  self.inspectorTitle = Label(@"Workspace", 11, MutedColor(), YES);
  self.refreshButton = PlainButton(@"Refresh", self, @selector(refreshPressed:));
  self.forkButton = PlainButton(@"Fork", self, @selector(forkPressed:));
  self.checkpointButton = PlainButton(@"Checkpoint", self, @selector(checkpointPressed:));
  self.inspectorBody = TextView();
  NSScrollView* scroll = Scroll(self.inspectorBody);

  self.peerPopup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
  self.peerPopup.translatesAutoresizingMaskIntoConstraints = NO;
  self.useButton = PlainButton(@"Use", self, @selector(useCompute:));
  self.stopButton = PlainButton(@"Stop compute", self, @selector(stopCompute:));
  self.returnButton = PlainButton(@"Return to provider", self, @selector(stopCompute:));

  NSStackView* actions = [[NSStackView alloc] init];
  actions.orientation = NSUserInterfaceLayoutOrientationVertical;
  actions.alignment = NSLayoutAttributeLeading;
  actions.spacing = 7;
  actions.translatesAutoresizingMaskIntoConstraints = NO;
  [actions addArrangedSubview:self.peerPopup];
  [actions addArrangedSubview:self.useButton];
  [actions addArrangedSubview:self.stopButton];
  [actions addArrangedSubview:self.returnButton];
  actions.hidden = YES;

  NSView* line = [[NSView alloc] init];
  line.wantsLayer = YES;
  line.layer.backgroundColor = LineColor().CGColor;
  line.translatesAutoresizingMaskIntoConstraints = NO;

  for (NSView* view in @[self.inspectorTitle, self.forkButton, self.checkpointButton,
                         self.refreshButton, scroll, line, actions]) {
    [inspector addSubview:view];
  }
  [NSLayoutConstraint activateConstraints:@[
    [self.inspectorTitle.leadingAnchor constraintEqualToAnchor:inspector.leadingAnchor constant:17],
    [self.inspectorTitle.topAnchor constraintEqualToAnchor:inspector.topAnchor constant:24],
    [self.inspectorTitle.trailingAnchor constraintLessThanOrEqualToAnchor:self.forkButton.leadingAnchor constant:-8],
    [self.refreshButton.trailingAnchor constraintEqualToAnchor:inspector.trailingAnchor constant:-17],
    [self.refreshButton.centerYAnchor constraintEqualToAnchor:self.inspectorTitle.centerYAnchor],
    [self.checkpointButton.trailingAnchor constraintEqualToAnchor:self.refreshButton.leadingAnchor constant:-6],
    [self.checkpointButton.centerYAnchor constraintEqualToAnchor:self.inspectorTitle.centerYAnchor],
    [self.forkButton.trailingAnchor constraintEqualToAnchor:self.checkpointButton.leadingAnchor constant:-6],
    [self.forkButton.centerYAnchor constraintEqualToAnchor:self.inspectorTitle.centerYAnchor],
    [scroll.leadingAnchor constraintEqualToAnchor:inspector.leadingAnchor constant:9],
    [scroll.trailingAnchor constraintEqualToAnchor:inspector.trailingAnchor constant:-9],
    [scroll.topAnchor constraintEqualToAnchor:self.inspectorTitle.bottomAnchor constant:12],
    [scroll.bottomAnchor constraintEqualToAnchor:actions.topAnchor constant:-8],
    [line.leadingAnchor constraintEqualToAnchor:inspector.leadingAnchor constant:17],
    [line.trailingAnchor constraintEqualToAnchor:inspector.trailingAnchor constant:-17],
    [line.bottomAnchor constraintEqualToAnchor:actions.topAnchor constant:-8],
    [line.heightAnchor constraintEqualToConstant:1],
    [actions.leadingAnchor constraintEqualToAnchor:inspector.leadingAnchor constant:17],
    [actions.trailingAnchor constraintEqualToAnchor:inspector.trailingAnchor constant:-17],
    [actions.bottomAnchor constraintEqualToAnchor:inspector.bottomAnchor constant:-18],
    [self.peerPopup.widthAnchor constraintEqualToAnchor:actions.widthAnchor],
  ]];
}

- (void)selectPanel:(NSString*)panel {
  self.panel = panel;
  NSArray* keys = @[@"workspace", @"activity", @"tools", @"compute", @"model"];
  for (NSUInteger i = 0; i < _navButtons.count; ++i) {
    const BOOL active = [keys[i] isEqualToString:panel];
    NSButton* button = _navButtons[i];
    button.contentTintColor = active ? InkColor() : MutedColor();
    button.state = active ? NSControlStateValueOn : NSControlStateValueOff;
  }
  [self renderInspector];
}

- (void)navPressed:(NSButton*)sender {
  NSArray* keys = @[@"workspace", @"activity", @"tools", @"compute", @"model"];
  if (sender.tag < 0 || sender.tag >= (NSInteger)keys.count) return;
  [self selectPanel:keys[sender.tag]];
}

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
  NSString* prefix = [NSString stringWithFormat:@"\n%@\n", role];
  NSString* existing = self.transcript.string ?: @"";
  NSMutableAttributedString* all =
      [[NSMutableAttributedString alloc] initWithString:existing];
  NSDictionary* prefixAttrs = @{
    NSFontAttributeName : [NSFont systemFontOfSize:9 weight:NSFontWeightSemibold],
    NSForegroundColorAttributeName : DimColor(),
  };
  NSDictionary* bodyAttrs = @{
    NSFontAttributeName : [NSFont systemFontOfSize:13],
    NSForegroundColorAttributeName : InkColor(),
  };
  [all appendAttributedString:[[NSAttributedString alloc] initWithString:prefix attributes:prefixAttrs]];
  [all appendAttributedString:[[NSAttributedString alloc] initWithString:[text stringByAppendingString:@"\n"]
                                                               attributes:bodyAttrs]];
  self.transcript.textStorage.attributedString = all;
  [self.transcript scrollRangeToVisible:NSMakeRange(all.length, 0)];
}

- (void)appendDelta:(NSString*)text {
  if (text.length == 0) return;
  NSMutableAttributedString* all =
      [[NSMutableAttributedString alloc] initWithString:self.transcript.string ?: @""];
  NSDictionary* bodyAttrs = @{
    NSFontAttributeName : [NSFont systemFontOfSize:13],
    NSForegroundColorAttributeName : InkColor(),
  };
  [all appendAttributedString:[[NSAttributedString alloc] initWithString:text
                                                               attributes:bodyAttrs]];
  self.transcript.textStorage.attributedString = all;
  [self.transcript scrollRangeToVisible:NSMakeRange(all.length, 0)];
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
    cell = [[NSTableCellView alloc] initWithFrame:NSMakeRect(0, 0, 198, 70)];
    cell.identifier = @"session-row";
    NSTextField* title = Label(@"", 11, InkColor(), YES);
    title.tag = 1001;
    title.lineBreakMode = NSLineBreakByTruncatingTail;
    NSTextField* identifier = Label(@"", 9, MutedColor());
    identifier.tag = 1002;
    identifier.lineBreakMode = NSLineBreakByTruncatingTail;
    NSTextField* meta = Label(@"", 9, MutedColor());
    meta.tag = 1003;
    meta.lineBreakMode = NSLineBreakByTruncatingTail;
    NSTextField* path = Label(@"", 9, DimColor());
    path.tag = 1004;
    path.lineBreakMode = NSLineBreakByTruncatingMiddle;
    for (NSTextField* field in @[title, identifier, meta, path]) [cell addSubview:field];
    [NSLayoutConstraint activateConstraints:@[
      [title.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:8],
      [title.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor constant:-8],
      [title.topAnchor constraintEqualToAnchor:cell.topAnchor constant:5],
      [identifier.leadingAnchor constraintEqualToAnchor:title.leadingAnchor],
      [identifier.trailingAnchor constraintEqualToAnchor:title.trailingAnchor],
      [identifier.topAnchor constraintEqualToAnchor:title.bottomAnchor constant:1],
      [meta.leadingAnchor constraintEqualToAnchor:title.leadingAnchor],
      [meta.trailingAnchor constraintEqualToAnchor:title.trailingAnchor],
      [meta.topAnchor constraintEqualToAnchor:identifier.bottomAnchor constant:1],
      [path.leadingAnchor constraintEqualToAnchor:title.leadingAnchor],
      [path.trailingAnchor constraintEqualToAnchor:title.trailingAnchor],
      [path.topAnchor constraintEqualToAnchor:meta.bottomAnchor constant:1],
    ]];
  }
  const DesktopSessionRow& session = _sessions[static_cast<std::size_t>(row)];
  [(NSTextField*)[cell viewWithTag:1001] setStringValue:String(session.title)];
  [(NSTextField*)[cell viewWithTag:1002] setStringValue:String(session.id)];
  [(NSTextField*)[cell viewWithTag:1003]
      setStringValue:String(ps5h::desktop_session_meta(session))];
  [(NSTextField*)[cell viewWithTag:1004]
      setStringValue:String(ps5h::desktop_session_directory(session))];
  cell.toolTip = String(ps5h::desktop_session_directory(session));
  return cell;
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
  NSMutableString* body = [NSMutableString string];
  self.peerPopup.hidden = YES;
  self.useButton.hidden = YES;
  self.stopButton.hidden = YES;
  self.returnButton.hidden = YES;

  if ([self.panel isEqualToString:@"workspace"]) {
    const Json& state = _state;
    title = @"Workspace";
    [body appendFormat:@"Workspace\n\nYour workspace is online.\nThe harness runs on this Mac. Files, tools and session stay local.\n\nMessages: %@\nContext: %@ / %@\nSteps: %@\n",
                      @(state["context"]["messages"].as_number(0)),
                      @(state["context"]["chars"].as_number(0)),
                      @(state["context"]["limit"].as_number(0)),
                      @(state["usage"]["steps"].as_number(0))];
  } else if ([self.panel isEqualToString:@"activity"]) {
    title = @"Activity";
    [body appendString:@"Recent activity\n"];
    const Json& events = _state["events"];
    if (!events.is_array() || events.items().empty()) {
      [body appendString:@"\nNo activity yet."];
    } else {
      for (const Json& event : events.items()) {
        [body appendFormat:@"\n• %@", String(event.as_string())];
      }
    }
  } else if ([self.panel isEqualToString:@"tools"]) {
    title = @"Tools";
    const Json& tools = _state["tools"];
    [body appendFormat:@"%lu tools registered\n", (unsigned long)tools.items().size()];
    for (const Json& tool : tools.items()) {
      [body appendFormat:@"\n%@\n%@", String(tool["name"].as_string()),
                         String(tool["description"].as_string())];
    }
    [body appendString:@"\n\nPeer sessions\n"];
    const Json& peers = _peers["peers"];
    if (!peers.is_array() || peers.items().empty()) {
      [body appendString:@"No peers configured."];
    } else {
      for (const Json& peer : peers.items()) {
        [body appendFormat:@"\n• %@  %@\n  %@",
                           String(peer["name"].as_string()),
                           String(peer["platform"].as_string()),
                           String(peer["error"].as_string("ready"))];
      }
    }
  } else if ([self.panel isEqualToString:@"compute"]) {
    title = @"LAN compute";
    const Json& local = _compute;
    const bool enabled = local["enabled"].as_bool(false);
    [body appendFormat:@"Local model: %@\n%@ · %@",
                      enabled ? @"shared" : @"not shared",
                      String(enabled ? "Ready for peer requests" : "Start this node with --share-compute and --local-model"),
                      String(local["model"].as_string("no local model"))];
    if (local["busy"].as_bool(false)) [body appendString:@"\nBusy with a peer request."];
    [body appendString:@"\n\nPeer compute\n"];
    std::vector<std::string> choices;
    for (const Json& peer : _peers["peers"].items()) {
      if (!peer["compute"].as_bool(false)) continue;
      choices.push_back(peer["name"].as_string());
      [body appendFormat:@"\n• %@\n  %@", String(peer["name"].as_string()),
                         String(peer["compute_model"].as_string())];
    }
    if (choices.empty()) {
      [body appendString:@"No peer advertises shared compute. Start the other node with --share-compute."];
    } else {
      [self.peerPopup removeAllItems];
      for (const std::string& choice : choices) {
        [self.peerPopup addItemWithTitle:String(choice)];
      }
      self.peerPopup.hidden = NO;
      self.useButton.hidden = NO;
    }
    const std::string route = _state["provider"]["compute_peer"].as_string();
    if (!route.empty()) {
      [body appendFormat:@"\n\nActive route: %@", String(route)];
      self.stopButton.hidden = NO;
      self.returnButton.hidden = NO;
    }
  } else if ([self.panel isEqualToString:@"model"]) {
    title = @"Model";
    const Json& provider = _state["provider"];
    [body appendFormat:@"Model\n%@\n\nBase URL\n%@\n\nMode\n%@",
                      String(provider["model"].as_string("unknown")),
                      String(provider["base_url"].as_string("not set")),
                      String(_state["mode"].as_string("full"))];
    const std::string route = provider["compute_peer"].as_string();
    if (!route.empty()) {
      [body appendFormat:@"\n\nPeer route: %@", String(route)];
      self.returnButton.hidden = NO;
    } else {
      [body appendString:@"\n\nUsing the configured provider."];
    }
  }

  self.inspectorTitle.stringValue = title;
  [self.inspectorBody setString:body];
  [self.inspectorBody scrollRangeToVisible:NSMakeRange(0, 0)];
}

- (void)useCompute:(id)sender {
  (void)sender;
  if (self.peerPopup.hidden) return;
  const std::string peer = self.peerPopup.titleOfSelectedItem.UTF8String ?: "";
  if (peer.empty()) return;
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
              "  ps5h-desktop --smoke\n\n"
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
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--smoke") {
      smoke = true;
    } else if (arg == "--snapshot" && i + 1 < argc) {
      snapshot = argv[++i];
    } else if (arg == "--open" && i + 1 < argc) {
      open_session = argv[++i];
    } else if (arg == "--help" || arg == "-h") {
      PrintUsage();
      return 0;
    } else {
      extra.push_back(arg);
    }
  }
  if (smoke) return RunSmoke(extra);

  @autoreleasepool {
    NSApplication* application = [NSApplication sharedApplication];
    [application setActivationPolicy:NSApplicationActivationPolicyRegular];
    AppDelegate* delegate = [[AppDelegate alloc]
        initWithArgs:extra
        snapshot:snapshot.empty() ? nil : String(snapshot)
        open:open_session.empty() ? nil : String(open_session)];
    application.delegate = delegate;
    [application run];
  }
  return 0;
}
