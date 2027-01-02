// PocketNT as an app of the Mac: the desktop of Windows in one window (docs/macos.md). The virtual machine and the programs in it are
// those of the command, which is inside the app as well (Contents/Resources/pocketnt).
#import <Cocoa/Cocoa.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <signal.h>
#include <sys/attr.h>
#include <unistd.h>

#include "../host/client.h"
#import "desk.h"
#import "session.h"
#import "setup.h"
#import "status.h"

@interface App : NSObject <NSApplicationDelegate, NSWindowDelegate, NSDraggingDestination, NSDraggingSource, SessionWatcher>
@end

static bool g_test;

// A name of the Mac as Windows has it, and back: what no name there can have is the character 0xF000 above it, and letters are one with
// their marks (shown_name in kernel/src/fs.cpp).
static NSString* renamed(NSString* name, bool to_windows) {
    if (to_windows) name = name.precomposedStringWithCanonicalMapping;
    NSMutableString* s = [name mutableCopy];
    for (NSUInteger i = 0; i < s.length; i++) {
        const unichar is = [s characterAtIndex:i], c = to_windows ? is : is - 0xF000;
        const bool last = i + 1 == s.length;
        if ((c && c < 32) || (c < 128 && c && strchr("\"*:<>?\\|", c)) || (last && (c == ' ' || c == '.')))
            [s replaceCharactersInRange:NSMakeRange(i, 1) withString:[NSString stringWithFormat:@"%C", (unichar)(to_windows ? is + 0xF000 : c)]];
    }
    return [s isEqual:@"."] || [s isEqual:@".."] ? name : s;  // no way out of the folder
}
// The name of a file of Windows, for the Mac
static NSString* leaf(NSString* path) { return renamed([path componentsSeparatedByString:@"\\"].lastObject, false); }
// What Windows calls a file of the Mac
static NSString* on_z(NSString* path) {
    NSMutableArray<NSString*>* names = [NSMutableArray array];
    for (NSString* n in [path componentsSeparatedByString:@"/"]) [names addObject:renamed(n, true)];
    return [@"Z:" stringByAppendingString:[names componentsJoinedByString:@"\\"]];
}
static NSString* temporary(NSString* name) { return [NSTemporaryDirectory() stringByAppendingPathComponent:[NSBundle.mainBundle.bundleIdentifier stringByAppendingString:name]]; }

// Files of Windows, copied to a folder of their own there: the first is in FOLDER/0, the next in FOLDER/1. Takes its time.
static int fetch(Session* session, NSArray<NSString*>* paths, NSString** folder) {
    NSFileManager* m = NSFileManager.defaultManager;
    NSString* to = [temporary(@".copied") stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
    char real[PATH_MAX];
    int error = [m createDirectoryAtPath:to withIntermediateDirectories:YES attributes:@{NSFilePosixPermissions: @0700} error:nil] && realpath(to.fileSystemRepresentation, real) ? 0 : EIO;
    if (!error) error = [session copy:paths to:on_z(@(real))];
    if (error) [m removeItemAtPath:to error:nil];
    else *folder = to;
    return error;
}
// What an app before this one has left there
static void tidy(void) {
    NSFileManager* m = NSFileManager.defaultManager;
    NSString *all = temporary(@".copied"), *lists = temporary(@"").lastPathComponent;
    for (NSString* n in [m contentsOfDirectoryAtPath:all error:nil]) {
        NSString* old = [all stringByAppendingPathComponent:n];
        if ([[m attributesOfItemAtPath:old error:nil].fileModificationDate timeIntervalSinceNow] < -3600) [m removeItemAtPath:old error:nil];
    }
    for (NSString* n in [m contentsOfDirectoryAtPath:NSTemporaryDirectory() error:nil])
        if (([n hasPrefix:[lists stringByAppendingString:@".carry."]] || [n hasPrefix:[lists stringByAppendingString:@".hand."]]) && kill((pid_t)[n componentsSeparatedByString:@"."].lastObject.intValue, 0))
            [m removeItemAtPath:[NSTemporaryDirectory() stringByAppendingPathComponent:n] error:nil];
}

// Files on C:, which is within the machine's disk: they are copied out when somebody pastes them, and not before.
@interface Fetched : NSObject <NSPasteboardItemDataProvider> {
@public
    Session* session;
    NSWindow* window;  // says that it is under way
    NSMutableArray<NSString*>* paths;
    NSMutableArray<NSPasteboardItem*>* items;
    NSString* folder;  // once they are there
    _Atomic bool busy;
    bool failed, left;
}
@end

@implementation Fetched
- (instancetype)init {
    if ((self = [super init])) paths = [NSMutableArray array], items = [NSMutableArray array];
    return self;
}
// The clipboard has something else. Whoever pastes them may still be reading.
- (void)leave {
    NSString* old = folder;
    left = true;
    if (old) dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 600 * NSEC_PER_SEC), dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{ [NSFileManager.defaultManager removeItemAtPath:old error:nil]; });
}
// Who pastes wants the answer from here, and waits. The desktop goes on meanwhile.
- (void)wait {
    const NSTimeInterval from = NSProcessInfo.processInfo.systemUptime;
    while (busy) {
        NSEvent* e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:0.02] inMode:NSDefaultRunLoopMode dequeue:YES];
        if (e) [NSApp sendEvent:e];
        if (busy && NSProcessInfo.processInfo.systemUptime - from > 0.5 && !window.subtitle.length) window.subtitle = @"Copying files to the Mac…";
    }
}
- (void)fetch {
    __block int error = 0;
    busy = true;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSString* to = nil;
        error = fetch(self->session, self->paths, &to);
        self->folder = to, self->failed = error, self->busy = false;
    });
    [self wait];
    window.subtitle = @"";
    if (folder && left) [self leave];
    if (!error) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (g_test) { printf("not copied: %s\n", strerror(error)), fflush(stdout); return; }
        NSAlert* a = [NSAlert new];
        a.messageText = @"The files could not be copied from Windows", a.informativeText = @(strerror(error));
        [a runModal];
    });
}
- (void)pasteboard:(NSPasteboard*)b item:(NSPasteboardItem*)i provideDataForType:(NSPasteboardType)type {
    const NSUInteger n = [items indexOfObjectIdenticalTo:i];
    if (n == NSNotFound) return;
    if (busy) [self wait];  // somebody else asks, too
    else if (!folder && !failed) [self fetch];
    if (failed) return;
    [i setString:[NSURL fileURLWithPath:[NSString stringWithFormat:@"%@/%lu/%@", folder, (unsigned long)n, leaf(paths[n])]].absoluteString forType:type];
}
@end

// The same for files that are dragged out of the window: each goes where it is dropped, while the Finder shows that it is on its way.
@interface Handed : NSObject <NSFilePromiseProviderDelegate> {
@public
    Session* session;
    NSOperationQueue* queue;
}
@end

@implementation Handed
- (NSString*)filePromiseProvider:(NSFilePromiseProvider*)p fileNameForType:(NSString*)type { return leaf(p.userInfo); }
- (NSOperationQueue*)operationQueueForFilePromiseProvider:(NSFilePromiseProvider*)p { return queue; }
- (void)filePromiseProvider:(NSFilePromiseProvider*)p writePromiseToURL:(NSURL*)url completionHandler:(void (^)(NSError*))end {
    NSString* folder = nil;
    NSError* why = nil;
    const int error = fetch(session, @[p.userInfo], &folder);
    if (error) why = [NSError errorWithDomain:NSPOSIXErrorDomain code:error userInfo:nil];
    else [NSFileManager.defaultManager moveItemAtURL:[NSURL fileURLWithPath:[NSString stringWithFormat:@"%@/0/%@", folder, leaf(p.userInfo)]] toURL:url error:&why];
    if (folder) [NSFileManager.defaultManager removeItemAtPath:folder error:nil];
    end(why);
}
@end

// What the system says of a drag, for tests
@interface Dragged : NSObject
@property NSPasteboard* draggingPasteboard;
@property NSPoint draggingLocation;
@property id draggingSource;
@property(readonly) NSDragOperation draggingSourceOperationMask;
@end
@implementation Dragged
- (NSDragOperation)draggingSourceOperationMask { return NSDragOperationEvery; }
@end

@implementation App {
    NSString *_home, *_disk;
    NSWindow* _window;
    Desk* _desk;
    Session* _session;
    NSTextField* _wait;
    NSMutableArray<NSArray<NSString*>*>* _later;  // programs to start once the shell is there
    bool _there, _ended, _again, _asked;
    NSInteger _copied;  // which state of the Mac's clipboard both sides have
    id _awake;
    Fetched* _fetched;
    // Files that are dragged over the window: which ones, counted from 1, and the list of them that pntshell.exe has.
    int _carry;
    NSString* _list;
    NSPoint _at;
    NSTimeInterval _since;
    bool _held, _dropped;     // Windows has them in its hand; the user has let go
    NSDragOperation _effect;  // of the window under the pointer
    NSTimer* _statusTimer;
    NSString *_lastBattery, *_lastStatus;
    // Files that are dragged out of it: the same the other way round, and where the pointer went out
    int _hand;
    NSString* _handed;
    NSEvent* _out;
    NSArray<NSString*>* _mine;  // those that are on their way now
    Handed* _giver;
    NSString* _into;  // in tests, the folder that they are dropped on
}

// Tests (scripts/test_macos_app.sh) must not disturb who works at this Mac meanwhile: they have a clipboard of their own, and a window that
// stays behind the others and does not see the mouse.
static NSPasteboard* clipboard(void) {
    static NSPasteboard* own;
    if (!g_test) return NSPasteboard.generalPasteboard;
    return own = own ?: [NSPasteboard pasteboardWithUniqueName];
}

// ---- start ----

static void failed(const char* text) {
    NSString* s = @(text) ?: @"";
    void (^show)(void) = ^{
        NSAlert* a = [NSAlert new];
        a.messageText = @"PocketNT cannot go on", a.informativeText = s;
        [a runModal];
        _exit(2);
    };
    if (NSThread.isMainThread) show();
    else dispatch_sync(dispatch_get_main_queue(), show);
}

- (void)applicationWillFinishLaunching:(NSNotification*)n {
    _later = [NSMutableArray array];
    [self makeMenus];
}

// Lists of files that were dragged when an app before this one did not end by itself
static void tidy(void) {
    NSFileManager* m = NSFileManager.defaultManager;
    for (NSString* n in [m contentsOfDirectoryAtPath:NSTemporaryDirectory() error:nil])
        if ([n hasPrefix:[NSBundle.mainBundle.bundleIdentifier stringByAppendingString:@".carry."]] && kill((pid_t)[n componentsSeparatedByString:@"."].lastObject.intValue, 0))
            [m removeItemAtPath:[NSTemporaryDirectory() stringByAppendingPathComponent:n] error:nil];
}
- (void)applicationDidFinishLaunching:(NSNotification*)n {
    tidy();
    _home = [NSBundle.mainBundle.resourcePath stringByAppendingPathComponent:@"pocketnt"];
    const char* disk = getenv("POCKETNT_DISK");
    NSURL* support = [NSFileManager.defaultManager URLForDirectory:NSApplicationSupportDirectory inDomain:NSUserDomainMask appropriateForURL:nil create:YES error:nil];
    _disk = disk && *disk ? @(disk) : [support.path stringByAppendingPathComponent:@"PocketNT/windows.img"];
    g_failed = failed;
    if ([NSFileManager.defaultManager fileExistsAtPath:_disk]) [self open];
    else install_windows(_home, _disk, ^{ [self open]; });
    [self lookForUpdates:nil];
    if (!g_test) [NSApp activateIgnoringOtherApps:YES];
}

- (void)open {
    tidy();
    find_machine(_home.fileSystemRepresentation, _disk.fileSystemRepresentation);
    _window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 1280, 800)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable backing:NSBackingStoreBuffered defer:NO];
    _window.releasedWhenClosed = NO, _window.delegate = self, _window.title = @"PocketNT", _window.contentMinSize = NSMakeSize(640, 400);
    _window.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary, _window.acceptsMouseMovedEvents = YES;
    _window.backgroundColor = NSColor.blackColor;
    [_window center];
    _window.frameAutosaveName = @"Desktop";
    _desk = [[Desk alloc] initWithFrame:_window.contentView.bounds];
    _window.contentView = _desk, _desk.taker = self;
    __weak App* me = self;
    _desk.left = ^(NSEvent* e) { [me pointerLeft:e]; };
    [_window makeFirstResponder:_desk];
    [NSWorkspace.sharedWorkspace.notificationCenter addObserver:self selector:@selector(woken:) name:NSWorkspaceDidWakeNotification object:nil];
    [self say:@"Starting Windows…"];
    if (g_test) _window.ignoresMouseEvents = YES, [_window orderBack:nil];
    else [_window makeKeyAndOrderFront:nil];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        const bool ready = update_drivers(self->_home, self->_disk);
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!ready) failed("The Windows that is installed did not get the drivers of this version. Try again after \"pocketnt --stop\", or restart the Mac.");
            [self begin];
        });
    });
}

- (void)begin {
    _there = _ended = _asked = _again = false, _copied = -1;
    NSString* logs = [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Logs/PocketNT"];
    [NSFileManager.defaultManager createDirectoryAtPath:logs withIntermediateDirectories:YES attributes:nil error:nil];
    // One log for each start, and that of the last one.
    NSString *log = [logs stringByAppendingPathComponent:@"kernel.log"], *last = [logs stringByAppendingPathComponent:@"kernel.last.log"];
    rename(log.fileSystemRepresentation, last.fileSystemRepresentation);
    _session = [[Session alloc] initWithHello:_desk.hello dpi:_desk.dpi log:log watcher:self];
    _desk.session = _session;
    [_session run:@[@"pntshell.exe"]];
}

- (void)say:(NSString*)text {
    [_wait removeFromSuperview];
    _wait = nil;
    if (!text) return;
    _wait = [NSTextField labelWithString:text];
    _wait.textColor = NSColor.whiteColor, _wait.font = [NSFont systemFontOfSize:17], _wait.translatesAutoresizingMaskIntoConstraints = NO;
    [_desk addSubview:_wait];
    [_wait.centerXAnchor constraintEqualToAnchor:_desk.centerXAnchor].active = [_wait.centerYAnchor constraintEqualToAnchor:_desk.centerYAnchor].active = YES;
}

// Without the shell, Explorer takes itself for the desktop, and ends.
- (void)run:(NSArray<NSString*>*)program {
    if (_there) [_session run:program];
    else [_later addObject:program];
}

// The folders that both have (macos/host/machine.c)
static bool shared(NSString* path) { return [path hasPrefix:@"/Users/"] || [path hasPrefix:@"/Volumes/"] || [path hasPrefix:@"/private/"]; }
static NSString* on_mac(NSString* path) {  // nil for what only Windows has
    if (![path hasPrefix:@"Z:\\"]) return nil;
    NSMutableArray<NSString*>* names = [NSMutableArray array];
    for (NSString* n in [[path substringFromIndex:2] componentsSeparatedByString:@"\\"]) [names addObject:renamed(n, false)];
    NSString* p = [names componentsJoinedByString:@"/"];
    return shared(p) ? p : nil;
}

- (void)application:(NSApplication*)a openURLs:(NSArray<NSURL*>*)urls {
    for (NSURL* u in urls)
        if (u.fileURL) [self run:@[@"pntshell.exe", @"open", on_z(u.path)]];
}

// What is behind the first two letters of a line, with its line ends
static NSString* plain(NSString* line) {
    // In place: a text may have millions of letters.
    const NSUInteger n = line.length - 2;
    unichar* c = malloc((n + 1) * sizeof *c);
    [line getCharacters:c range:NSMakeRange(2, n)];
    NSUInteger to = 0;
    for (NSUInteger i = 0; i < n; i++) c[to++] = c[i] != '\\' || i + 1 == n ? c[i] : c[++i] == 'n' ? '\n' : c[i];
    return [[NSString alloc] initWithCharactersNoCopy:c length:to freeWhenDone:YES];
}

// ---- what the session says ----

- (void)pictureIn:(void*)memory size:(size_t)size { [_desk pictureIn:memory size:size]; }
- (void)pictureWidth:(int)w height:(int)h stride:(int)stride start:(int)start { [_desk pictureWidth:w height:h stride:stride start:start]; }
- (void)pictureChanged:(NSRect)part { [_desk pictureChanged:part]; }

- (void)pushHostStatus:(BOOL)force {
    if (g_test || !_there || !_session) return;
    NSString* bat = @"B 0", *st = @"";
    host_status_query(&bat, &st);
    if (force || ![bat isEqual:_lastBattery]) {
        _lastBattery = bat;
        [_session send:bat];
    }
    if (force || ![st isEqual:_lastStatus]) {
        _lastStatus = st;
        [_session send:st];
    }
}

- (void)sessionSays:(NSString*)line {
    if (g_test) printf("< %s\n", [line substringToIndex:MIN(line.length, 300)].UTF8String), fflush(stdout);
    if ([_desk says:line]) return;
    if ([line hasPrefix:@"h "]) {
        _there = true;
        [self say:nil];
        [self giveClipboard];
        [self pushHostStatus:YES];
        if (!g_test && !_statusTimer) {
            __weak App* weakSelf = self;
            _statusTimer = [NSTimer scheduledTimerWithTimeInterval:5.0 repeats:YES block:^(NSTimer* t) {
                (void)t;
                [weakSelf pushHostStatus:NO];
            }];
        }
        for (NSArray* p in _later) [_session run:p];
        [_later removeAllObjects];
    } else if ([line hasPrefix:@"p "]) {
        // In place: a text may have millions of letters.
        const NSUInteger n = line.length - 2;
        unichar* c = malloc((n + 1) * sizeof *c);
        [line getCharacters:c range:NSMakeRange(2, n)];
        NSUInteger to = 0;
        for (NSUInteger i = 0; i < n; i++) c[to++] = c[i] != '\\' || i + 1 == n ? c[i] : c[++i] == 'n' ? '\n' : c[i];
        NSString* t = [[NSString alloc] initWithCharactersNoCopy:c length:to freeWhenDone:YES];
        [self take:@{NSPasteboardTypeString: [t dataUsingEncoding:NSUTF8StringEncoding]}];
    } else if ([line hasPrefix:@"P "]) {
        [self takeFiles:[plain(line) componentsSeparatedByString:@"\n"]];
    } else if ([line hasPrefix:@"I "]) {
        // A picture as Windows has it there, a DIB, in hexadecimal. With this in front it is a BMP file.
        const size_t n = (line.length - 2) / 2;
        NSMutableData* d = [NSMutableData dataWithLength:14 + n];
        unsigned char* p = d.mutableBytes;
        const char* s = line.UTF8String + 2;
        for (size_t i = 0; i < n; i++) p[14 + i] = (unsigned char)(digittoint(s[2 * i]) << 4 | digittoint(s[2 * i + 1]));
        if (n < 40) return;
        uint32_t header, compression;
        memcpy(&header, p + 14, 4), memcpy(&compression, p + 30, 4);
        const uint32_t size = (uint32_t)(14 + n), start = 14 + header + (header == 40 && compression == 3 ? 12 : 0);
        p[0] = 'B', p[1] = 'M', memcpy(p + 2, &size, 4), memcpy(p + 10, &start, 4);
        NSData* png = [[NSBitmapImageRep imageRepWithData:d] representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        if (png) [self take:@{NSPasteboardTypePNG: png}];
    } else if ([line hasPrefix:@"y "]) {
        if (_awake) [NSProcessInfo.processInfo endActivity:_awake];
        _awake = [line isEqual:@"y 1"] ? [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityIdleDisplaySleepDisabled | NSActivityUserInitiated reason:@"A program of Windows plays a video"] : nil;
    } else if ([line hasPrefix:@"s menu"]) {
        // Not from here: the menu stays until something is chosen, and the session has to be read meanwhile.
        if (!g_test) [self performSelector:@selector(openMenu) withObject:nil afterDelay:0];
    } else if ([line hasPrefix:@"s status"]) {
        [self pushHostStatus:YES];
    } else if ([line hasPrefix:@"s open http://"] || [line hasPrefix:@"s open https://"]) {
        NSURL* u = [NSURL URLWithString:[line substringFromIndex:7]];
        if (u) [NSWorkspace.sharedWorkspace openURL:u];
    } else if ([line hasPrefix:@"s carried "]) [self carried:line];
    else if ([line hasPrefix:@"s handed "]) [self handed:line];
    else if ([line hasPrefix:@"x "]) {
        _ended = true, _again = ![line isEqual:@"x 0"];
    }
}

- (void)sessionEnded {
    if (_again) return [self say:@"Starting Windows…"], [self begin];
    if (_ended || _asked) exit(0);
    failed([NSString stringWithFormat:@"Windows has ended. The virtual machine's log is in %s, that of Windows in ~/Library/Logs/PocketNT.", g_machine.folder].UTF8String);
}

// ---- new versions ----

// The address that the page of the latest release leads to ends in its version. At most once a day, unless the user asks.
static NSString* const kLatest = @"https://github.com/everettjf/PocketNT/releases/latest";

- (void)lookForUpdates:(id)sender {
    NSUserDefaults* d = NSUserDefaults.standardUserDefaults;
    NSString* pretend = g_test ? NSProcessInfo.processInfo.environment[@"POCKETNT_PRETEND_LATEST"] : nil;
    if (!sender && !pretend) {
        const NSTimeInterval since = -[[d objectForKey:@"LookedForUpdates"] ?: NSDate.distantPast timeIntervalSinceNow];
        if (g_test || [d boolForKey:@"NoUpdates"] || (since >= 0 && since < 24 * 3600)) return;
    }
    if (pretend) return [self latest:pretend asked:false];
    NSMutableURLRequest* r = [NSMutableURLRequest requestWithURL:[NSURL URLWithString:kLatest] cachePolicy:NSURLRequestReloadIgnoringLocalCacheData timeoutInterval:20];
    r.HTTPMethod = @"HEAD";
    [[NSURLSession.sharedSession dataTaskWithRequest:r completionHandler:^(NSData* data, NSURLResponse* answer, NSError* error) {
        NSString* page = answer.URL.path ?: @"", *v = nil;
        const NSRange at = [page rangeOfString:@"/releases/tag/v"];
        if (at.length) v = [page substringFromIndex:NSMaxRange(at)];
        if (!v.length || [v rangeOfCharacterFromSet:[NSCharacterSet characterSetWithCharactersInString:@"0123456789."].invertedSet].length) v = nil;
        dispatch_async(dispatch_get_main_queue(), ^{ [self latest:v asked:sender != nil]; });
    }] resume];
}
- (void)latest:(NSString*)v asked:(bool)asked {
    NSUserDefaults* d = NSUserDefaults.standardUserDefaults;
    NSString* mine = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"];
    if (v && !g_test) [d setObject:NSDate.date forKey:@"LookedForUpdates"];
    const bool newer = v && [v compare:mine options:NSNumericSearch] == NSOrderedDescending;
    if (g_test) {
        if (newer) printf("new version %s\n", v.UTF8String), fflush(stdout);
        return;
    }
    if (!asked && (!newer || [v isEqual:[d stringForKey:@"SkippedUpdate"]])) return;
    NSAlert* a = [NSAlert new];
    if (!newer) {
        a.messageText = v ? @"You have the latest version" : @"GitHub does not answer";
        a.informativeText = [NSString stringWithFormat:@"This is PocketNT %@.", mine];
        [a runModal];
        return;
    }
    a.messageText = [NSString stringWithFormat:@"PocketNT %@ is out", v];
    a.informativeText = [NSString stringWithFormat:@"You have %@. Put the new app in the place of the old one: Windows, your programs and files stay.", mine];
    [a addButtonWithTitle:@"Open Download Page"], [a addButtonWithTitle:@"Later"], [a addButtonWithTitle:@"Skip This Version"];
    const NSModalResponse r = [a runModal];
    if (r == NSAlertFirstButtonReturn) [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:kLatest]];
    if (r == NSAlertThirdButtonReturn) [d setObject:v forKey:@"SkippedUpdate"];
}
- (void)turnUpdates:(id)sender {
    NSUserDefaults* d = NSUserDefaults.standardUserDefaults;
    [d setBool:![d boolForKey:@"NoUpdates"] forKey:@"NoUpdates"];
}

// ---- the clipboard ----

- (void)take:(NSDictionary<NSPasteboardType, NSData*>*)what {
    NSPasteboard* b = clipboard();
    [_fetched leave], _fetched = nil;
    [b clearContents];
    for (NSPasteboardType t in what) [b setData:what[t] forType:t];
    _copied = b.changeCount;
}
// Files that were copied in Windows, with their names as text, as the Finder has them there.
- (void)takeFiles:(NSArray<NSString*>*)paths {
    NSMutableArray<NSPasteboardItem*>* items = [NSMutableArray array];
    [_fetched leave];
    Fetched* f = _fetched = [Fetched new];
    f->session = _session, f->window = _window;
    for (NSString* p in paths) {
        NSString *name = leaf(p), *here = on_mac(p);
        if (!name.length) continue;  // a whole drive
        NSPasteboardItem* i = [NSPasteboardItem new];
        if (here) [i setString:[NSURL fileURLWithPath:here].absoluteString forType:NSPasteboardTypeFileURL];
        else [f->paths addObject:p], [f->items addObject:i], [i setDataProvider:f forTypes:@[NSPasteboardTypeFileURL]];
        [i setString:name forType:NSPasteboardTypeString];
        [items addObject:i];
    }
    if (!items.count) return;
    NSPasteboard* b = clipboard();
    [b clearContents], [b writeObjects:items];
    _copied = b.changeCount;
}
- (void)giveClipboard {
    NSPasteboard* b = clipboard();
    if (!_there || b.changeCount == _copied) return;
    _copied = b.changeCount;
    [_fetched leave], _fetched = nil;
    if ([self giveFiles:b]) return;
    NSString* s = [b stringForType:NSPasteboardTypeString];
    if (!s) return [self givePicture:b];
    if (s.length > 8 << 20) return;
    s = [[s stringByReplacingOccurrencesOfString:@"\\" withString:@"\\\\"] stringByReplacingOccurrencesOfString:@"\r\n" withString:@"\n"];
    s = [[s stringByReplacingOccurrencesOfString:@"\r" withString:@"\n"] stringByReplacingOccurrencesOfString:@"\n" withString:@"\\n"];
    [_session send:[@"p " stringByAppendingString:s]];
}
// The path with the names as the disk has them: a URL takes ü and the letters of Korean apart. Does not open the file.
static NSString* on_disk(NSString* path) {
    struct attrlist ask = {.bitmapcount = ATTR_BIT_MAP_COUNT, .commonattr = ATTR_CMN_FULLPATH};
    struct __attribute__((packed, aligned(4))) { uint32_t size; attrreference_t at; char text[4096]; } is;
    if (getattrlist(path.fileSystemRepresentation, &ask, &is, sizeof is, FSOPT_NOFOLLOW) || is.size > sizeof is) return path;
    return @((const char*)&is.at + is.at.attr_dataoffset) ?: path;
}
// Files that were copied in the Finder, which has their names there as text, too. Windows sees those on drive Z: (folders in macos/host/machine.c).
static NSArray<NSString*>* files_in(NSPasteboard* b) {
    NSMutableArray<NSString*>* paths = [NSMutableArray array];
    for (NSURL* u in [b readObjectsForClasses:@[NSURL.class] options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}]) {
        NSString* p = u.filePathURL.path;
        if (p) p = on_disk(p);
        if (shared(p)) [paths addObject:on_z(p)];
    }
    return paths;
}
- (bool)giveFiles:(NSPasteboard*)b {
    NSString* s = [files_in(b) componentsJoinedByString:@"\n"];
    s = [[s stringByReplacingOccurrencesOfString:@"\\" withString:@"\\\\"] stringByReplacingOccurrencesOfString:@"\n" withString:@"\\n"];
    if (s.length) [_session send:[@"P " stringByAppendingString:s]];
    return s.length;
}
- (void)givePicture:(NSPasteboard*)b {
    NSData* d = [b dataForType:NSPasteboardTypePNG] ?: [b dataForType:NSPasteboardTypeTIFF];
    NSBitmapImageRep* from = d ? [NSBitmapImageRep imageRepWithData:d] : nil;
    if (from.pixelsWide <= 0 || from.pixelsHigh <= 0) return;
    // The kernel takes 12 MB, and 4096 pixels each way (valid_dib in kernel/src/win32k/clipboard.cpp). What has more, as the screenshot
    // of a whole screen, is made smaller, as pictures are on the other way.
    const double most = 3 << 20, W = (double)from.pixelsWide, H = (double)from.pixelsHigh, by = MAX(MAX(1, sqrt(W * H / most)), MAX(W, H) / 4096);
    const NSInteger w = MAX(1, (NSInteger)(W / by)), h = MAX(1, (NSInteger)(H / by));
    NSBitmapImageRep* to = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:w pixelsHigh:h bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES
        isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:w * 4 bitsPerPixel:32];
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:to];
    [from drawInRect:NSMakeRect(0, 0, w, h)];
    [NSGraphicsContext restoreGraphicsState];
    const uint32_t header[10] = {40, (uint32_t)w, (uint32_t)h, 1 | 32 << 16, 0, (uint32_t)(w * h * 4)};
    NSMutableData* dib = [NSMutableData dataWithBytes:header length:sizeof header];
    for (NSInteger y = h - 1; y >= 0; y--) {
        unsigned char* p = to.bitmapData + y * w * 4;
        for (NSInteger x = 0; x < w; x++, p += 4) {
            const unsigned char c[4] = {p[2], p[1], p[0], 255};
            [dib appendBytes:c length:4];
        }
    }
    char* s = malloc(dib.length * 2 + 3), *at = s + 2;
    memcpy(s, "I ", 2);
    const unsigned char* p = dib.bytes;
    for (NSUInteger i = 0; i < dib.length; i++) *at++ = "0123456789abcdef"[p[i] >> 4], *at++ = "0123456789abcdef"[p[i] & 15];
    *at = 0;
    [_session send:@(s)];
    free(s);
}

// ---- files that are dragged from the Finder ----

// A program of ours in Windows drags the same files there, with this pointer (shell/carry.cpp). So each window gets them as from File Explorer,
// and says whether it takes them. It hears that the user has gone elsewhere by the list, which is deleted then.
- (void)letFilesGo {
    if (!_list) return;
    [NSFileManager.defaultManager removeItemAtPath:_list error:nil], _list = nil;
    [_desk pointAt:_at held:false];
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)d {
    [self letFilesGo];
    const bool mine = _mine && d.draggingSource == self;
    NSArray<NSString*>* paths = !_there ? nil : mine ? _mine : files_in(d.draggingPasteboard);
    if (!paths.count) return NSDragOperationNone;
    char folder[PATH_MAX];
    if (!realpath(NSTemporaryDirectory().fileSystemRepresentation, folder)) return NSDragOperationNone;
    NSString* list = [NSString stringWithFormat:@"%s/%@.carry.%d.%d", folder, NSBundle.mainBundle.bundleIdentifier, ++_carry, getpid()];
    if (![[[paths componentsJoinedByString:@"\n"] dataUsingEncoding:NSUTF16LittleEndianStringEncoding] writeToFile:list atomically:YES]) return NSDragOperationNone;
    _list = list, _held = _dropped = false, _effect = NSDragOperationCopy, _since = NSProcessInfo.processInfo.systemUptime;
    NSArray<NSString*>* program = @[@"pntshell.exe", @"carry", @(_carry).stringValue, on_z(list)];
    [_session run:mine ? [program arrayByAddingObject:@"mine"] : program];
    return [self draggingUpdated:d];
}
- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)d {
    if (!_list) return NSDragOperationNone;
    _at = d.draggingLocation;
    [_desk pointAt:_at held:_held];
    // Windows is not ready as long as it copies others that were dropped before.
    if (!_held && NSProcessInfo.processInfo.systemUptime - _since > 1.5) return NSDragOperationNone;
    return _effect & d.draggingSourceOperationMask;
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)d {
    if (!_list) return NO;
    _at = d.draggingLocation, _dropped = true;
    if (_held) return [self drop], YES;
    // They come a moment later, but not when something else may be there.
    NSString* list = _list;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{ if (self->_list == list) [self letFilesGo]; });
    return YES;
}
- (void)draggingExited:(id<NSDraggingInfo>)d { if (!_dropped) [self letFilesGo]; }
- (void)draggingEnded:(id<NSDraggingInfo>)d { if (!_dropped) [self letFilesGo]; }
- (void)drop {
    [_desk pointAt:_at held:true], [_desk pointAt:_at held:false];
    _list = nil;  // it is read, and deleted there
}
- (void)carried:(NSString*)line {
    int number = 0, effect = -1;
    if (sscanf(line.UTF8String, "s carried %d %d", &number, &effect) < 1 || number != _carry || !_list) return;
    if (effect >= 0) _effect = effect & 1 ? NSDragOperationCopy : effect & 2 ? NSDragOperationMove : effect & 4 ? NSDragOperationLink : NSDragOperationNone;
    if (_held) return;
    _held = true;
    if (_dropped) [self drop];
    else [_desk pointAt:_at held:true];
}

// ---- files that are dragged to the Finder ----

// A program of Windows drags something, and the pointer leaves the window: shell/hand.cpp looks whether it is files, and which ones.
- (void)pointerLeft:(NSEvent*)e {
    char folder[PATH_MAX];
    if (!_there || !realpath(NSTemporaryDirectory().fileSystemRepresentation, folder)) return;
    if (_handed) [NSFileManager.defaultManager removeItemAtPath:_handed error:nil];
    _handed = [NSString stringWithFormat:@"%s/%@.hand.%d.%d", folder, NSBundle.mainBundle.bundleIdentifier, ++_hand, getpid()], _out = e;
    [_session run:@[@"pntshell.exe", @"hand", @(_hand).stringValue, on_z(_handed)]];
    _desk.asking = true;
    const int number = _hand;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{ if (self->_hand == number) self->_desk.asking = false; });
}
// The Mac drags them from here on, and Windows nothing.
- (void)handed:(NSString*)line {
    int number = 0, files = 1;
    sscanf(line.UTF8String, "s handed %d %d", &number, &files);
    if (!_handed || number != _hand) return;
    if (!files) { _handed = nil, _desk.asking = false; return; }
    NSString* all = [[NSString alloc] initWithData:[NSData dataWithContentsOfFile:_handed] ?: [NSData data] encoding:NSUTF16LittleEndianStringEncoding];
    [NSFileManager.defaultManager removeItemAtPath:_handed error:nil], _handed = nil;
    const bool here = _desk.outside && NSEvent.pressedMouseButtons & 1;
    _desk.asking = false;
    if (g_test ? !_into.length : !here) return;
    if (!_giver) _giver = [Handed new], _giver->queue = [NSOperationQueue new], _giver->queue.maxConcurrentOperationCount = 1;
    _giver->session = _session;
    NSMutableArray<NSString*>* paths = [NSMutableArray array];
    NSMutableArray<NSDraggingItem*>* items = [NSMutableArray array];
    const NSPoint at = [_desk convertPoint:_window.mouseLocationOutsideOfEventStream fromView:nil];
    for (NSString* l in [all componentsSeparatedByString:@"\n"]) {
        NSString *path = l.length > 2 ? [l substringFromIndex:2] : @"", *name = leaf(path), *here = on_mac(path);
        if (!name.length) continue;
        UTType* type = [l hasPrefix:@"D"] ? UTTypeFolder : [UTType typeWithFilenameExtension:name.pathExtension] ?: UTTypeData;
        NSFilePromiseProvider* later = here ? nil : [[NSFilePromiseProvider alloc] initWithFileType:type.identifier delegate:_giver];
        later.userInfo = path;
        NSDraggingItem* i = [[NSDraggingItem alloc] initWithPasteboardWriter:later ?: [NSURL fileURLWithPath:here]];
        const double by = MIN(items.count, 5) * 4;
        [i setDraggingFrame:NSMakeRect(at.x - 16 + by, at.y - 16 + by, 32, 32) contents:[NSWorkspace.sharedWorkspace iconForContentType:type]];
        [items addObject:i], [paths addObject:path];
    }
    if (!items.count) return;
    _mine = paths;
    [_desk drop];
    if (g_test) return [self giveAll:items];
    NSDraggingSession* s = [_desk beginDraggingSessionWithItems:items event:_out source:self];
    s.animatesToStartingPositionsOnCancelOrFail = NO;
}
- (NSDragOperation)draggingSession:(NSDraggingSession*)s sourceOperationMaskForDraggingContext:(NSDraggingContext)c { return c == NSDraggingContextWithinApplication ? NSDragOperationEvery : NSDragOperationCopy; }
- (void)draggingSession:(NSDraggingSession*)s endedAtPoint:(NSPoint)p operation:(NSDragOperation)o { _mine = nil; }
- (void)giveAll:(NSArray<NSDraggingItem*>*)items {  // tests, in the place of the Finder
    __block NSUInteger left = items.count;
    void (^one)(NSString*) = ^(NSString* s) {
        printf("given %s\n", s.UTF8String);
        if (!--left) printf("given all\n");
        fflush(stdout);
    };
    for (NSDraggingItem* i in items) {
        NSFilePromiseProvider* p = i.item;
        if ([p isKindOfClass:NSURL.class]) { one(((NSURL*)p).path); continue; }
        NSURL* to = [[NSURL fileURLWithPath:_into] URLByAppendingPathComponent:[_giver filePromiseProvider:p fileNameForType:p.fileType]];
        [_giver->queue addOperationWithBlock:^{
            [self->_giver filePromiseProvider:p writePromiseToURL:to completionHandler:^(NSError* e) { dispatch_async(dispatch_get_main_queue(), ^{ one(e ? e.localizedDescription : to.path); }); }];
        }];
    }
}

// ---- the window ----

- (void)windowDidBecomeKey:(NSNotification*)n { [self toFront]; }
- (void)toFront { [self giveClipboard], [_session send:@"f"]; }
- (void)windowDidResignKey:(NSNotification*)n { [_desk letGo]; }
- (void)windowDidChangeOcclusionState:(NSNotification*)n { if (!g_test) _desk.seen = _window.occlusionState & NSWindowOcclusionStateVisible; }
- (void)woken:(NSNotification*)n { [_session tellTime:0]; }
- (BOOL)windowShouldClose:(NSWindow*)w { return [NSApp terminate:nil], NO; }

// Windows shuts down as from Start: programs may ask what to do with work that is not saved, and stop it.
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)a {
    if (!_session || !_there) return NSTerminateNow;
    if (_asked) {
        [self turnOff:nil];
        return NSTerminateCancel;
    }
    _asked = true;
    [_session run:@[@"pntshell.exe", @"end"]];
    // Who has cancelled it in a program may ask again later.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 15 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{ self->_asked = false; });
    return NSTerminateCancel;
}
- (void)turnOff:(id)sender {
    NSAlert* a = [NSAlert new];
    a.messageText = @"Turn off Windows at once?";
    a.informativeText = @"What is not saved in its programs is lost. If a program asks whether to save something, answer it instead, and Windows shuts down.";
    [a addButtonWithTitle:@"Cancel"], [a addButtonWithTitle:@"Turn Off"];
    if ([a runModal] == NSAlertSecondButtonReturn) exit(0);
}

// ---- menus ----

- (void)strike:(NSArray<NSNumber*>*)keys {
    for (NSNumber* k in keys) [_desk press:k.intValue down:true];
    for (NSNumber* k in keys.reverseObjectEnumerator) [_desk press:k.intValue down:false];
}
- (void)showStart:(id)sender { [self strike:@[@0x5B]]; }
- (void)taskManager:(id)sender { [self run:@[@"taskmgr.exe"]]; }
- (void)explorer:(id)sender { [self run:@[@"explorer.exe"]]; }
- (void)restart:(id)sender { [self run:@[@"pntshell.exe", @"restart"]]; }
- (void)printScreen:(id)sender { [self strike:@[@0x2C]]; }
- (void)help:(id)sender { [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:@"https://github.com/everettjf/PocketNT/blob/main/docs/macos.md"]]; }

// What the button with the three lines in Windows' taskbar opens: a window over the whole screen has no menu bar.
- (void)openMenu {
    NSMenu* m = [NSMenu new];
    const BOOL full = (_window.styleMask & NSWindowStyleMaskFullScreen) != 0;
    [m addItemWithTitle:full ? @"Leave Full Screen" : @"Enter Full Screen" action:@selector(toggleFullScreen:) keyEquivalent:@""].target = _window;
    [m addItemWithTitle:@"Help" action:@selector(help:) keyEquivalent:@""].target = self;
    [m addItem:NSMenuItem.separatorItem];
    [m addItemWithTitle:@"Shut Down Windows and Quit" action:@selector(terminate:) keyEquivalent:@""];
    [m popUpMenuPositioningItem:nil atLocation:NSEvent.mouseLocation inView:nil];
}

- (void)makeMenus {
    NSMenu* bar = [NSMenu new];
    NSMenu* (^add)(NSString*) = ^(NSString* title) {
        NSMenuItem* i = [bar addItemWithTitle:title action:nil keyEquivalent:@""];
        return i.submenu = [[NSMenu alloc] initWithTitle:title];
    };
    NSMenu* m = add(@"PocketNT");
    [m addItemWithTitle:@"About PocketNT" action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
    [m addItemWithTitle:@"Check for a New Version…" action:@selector(lookForUpdates:) keyEquivalent:@""].target = self;
    [m addItemWithTitle:@"Check Once a Day" action:@selector(turnUpdates:) keyEquivalent:@""].target = self;
    [m addItem:NSMenuItem.separatorItem];
    [m addItemWithTitle:@"Hide PocketNT" action:@selector(hide:) keyEquivalent:@"h"];
    [m addItemWithTitle:@"Hide Others" action:@selector(hideOtherApplications:) keyEquivalent:@"h"].keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagOption;
    [m addItem:NSMenuItem.separatorItem];
    [m addItemWithTitle:@"Turn Off at Once…" action:@selector(turnOff:) keyEquivalent:@""].target = self;
    [m addItemWithTitle:@"Shut Down Windows and Quit" action:@selector(terminate:) keyEquivalent:@"q"];
    m = add(@"Windows");
    [m addItemWithTitle:@"Start" action:@selector(showStart:) keyEquivalent:@""].target = self;
    [m addItemWithTitle:@"File Explorer" action:@selector(explorer:) keyEquivalent:@""].target = self;
    [m addItemWithTitle:@"Task Manager" action:@selector(taskManager:) keyEquivalent:@""].target = self;
    [m addItemWithTitle:@"Print Screen" action:@selector(printScreen:) keyEquivalent:@""].target = self;
    [m addItem:NSMenuItem.separatorItem];
    [m addItemWithTitle:@"Restart Windows" action:@selector(restart:) keyEquivalent:@""].target = self;
    m = add(@"Window");
    [m addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [m addItemWithTitle:@"Enter Full Screen" action:@selector(toggleFullScreen:) keyEquivalent:@"f"].keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagControl;
    NSApp.windowsMenu = m;
    m = add(@"Help");
    [m addItemWithTitle:@"PocketNT on a Mac" action:@selector(help:) keyEquivalent:@""].target = self;
    NSApp.mainMenu = bar;
}
- (BOOL)validateMenuItem:(NSMenuItem*)i {
    if (i.action == @selector(turnUpdates:)) i.state = [NSUserDefaults.standardUserDefaults boolForKey:@"NoUpdates"] ? NSControlStateValueOff : NSControlStateValueOn;
    return i.action == @selector(help:) || i.action == @selector(lookForUpdates:) || i.action == @selector(turnUpdates:) || _there;
}

// ---- tests (scripts/test_macos_app.sh): POCKETNT_APP_TEST=1, and one command in each line of the input ----

- (void)test:(NSString*)line {
    NSString* verb = [line componentsSeparatedByString:@" "].firstObject;
    NSString* rest = line.length > verb.length ? [line substringFromIndex:verb.length + 1] : @"";
    NSArray<NSString*>* f = [rest componentsSeparatedByString:@" "];
    const NSTimeInterval t = NSProcessInfo.processInfo.systemUptime;
    if ([verb isEqual:@"send"]) [_session send:rest];
    else if ([verb isEqual:@"run"]) [self run:[rest componentsSeparatedByString:@"|"]];
    else if ([verb isEqual:@"save"]) printf("save %s\n", [_desk save:rest] ? "ok" : "failed");
    else if ([verb isEqual:@"pointer"]) {
        NSCursor* c = _desk.pointer;
        printf("pointer %g x %g at %g %g\n", c.image.size.width, c.image.size.height, c.hotSpot.x, c.hotSpot.y);
        if (rest.length) [[[NSBitmapImageRep imageRepWithData:c.image.TIFFRepresentation] representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:rest atomically:YES];
    } else if ([verb isEqual:@"size"]) [_window setContentSize:NSMakeSize(f[0].doubleValue, f[1].doubleValue)];
    else if ([verb isEqual:@"seen"]) _desk.seen = f[0].boolValue;
    else if ([verb isEqual:@"full"]) [_window toggleFullScreen:nil];
    else if ([verb isEqual:@"front"]) [self toFront];
    else if ([verb isEqual:@"copy"]) [clipboard() clearContents], [clipboard() setString:[rest stringByReplacingOccurrencesOfString:@"|" withString:@"\n"] forType:NSPasteboardTypeString];
    else if ([verb isEqual:@"files"]) {  // as the Finder copies them
        NSMutableArray<NSPasteboardItem*>* items = [NSMutableArray array];
        for (NSString* p in [rest componentsSeparatedByString:@"|"]) {
            NSPasteboardItem* i = [NSPasteboardItem new];
            [i setString:[NSURL fileURLWithPath:p].absoluteString forType:NSPasteboardTypeFileURL], [i setString:p.lastPathComponent forType:NSPasteboardTypeString];
            [items addObject:i];
        }
        [clipboard() clearContents], [clipboard() writeObjects:items];
    } else if ([verb isEqual:@"styled"]) {  // as Notes copies it
        [clipboard() clearContents], [clipboard() writeObjects:@[[[NSAttributedString alloc] initWithString:rest attributes:@{NSFontAttributeName: [NSFont boldSystemFontOfSize:20]}]]];
    } else if ([verb isEqual:@"paste"]) printf("clipboard %s\n", [[clipboard() stringForType:NSPasteboardTypeString] stringByReplacingOccurrencesOfString:@"\n" withString:@"|"].UTF8String);
    else if ([verb isEqual:@"types"]) printf("types %s\n", [clipboard().types componentsJoinedByString:@" "].UTF8String);
    else if ([verb isEqual:@"pasted"]) {  // the files, as the Finder asks for them
        for (NSURL* u in [clipboard() readObjectsForClasses:@[NSURL.class] options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}]) printf("file %s\n", u.path.UTF8String);
        printf("files %s\n", clipboard().name.UTF8String);
    }
    else if ([verb isEqual:@"hand"]) _into = rest, [self pointerLeft:nil];  // as if the pointer had left, and FOLDER were the Finder's
    else if ([verb isEqual:@"setup"]) test_setup(f);
    else if ([verb isEqual:@"quit"]) [NSApp terminate:nil];
    else if ([verb isEqual:@"woken"]) [self woken:nil];
    else if ([verb isEqual:@"late"]) [_session tellTime:-f[0].longLongValue];  // the clock of the machine is so many seconds late
    else if ([verb isEqual:@"type"]) [_desk insertText:rest replacementRange:NSMakeRange(NSNotFound, 0)];
    else if ([verb isEqual:@"mark"]) [_desk setMarkedText:rest selectedRange:NSMakeRange(0, 0) replacementRange:NSMakeRange(NSNotFound, 0)];
    else if ([verb isEqual:@"key"] && f.count == 3) {  // code, modifiers, character
        void (^flags)(NSUInteger) = ^(NSUInteger m) {
            [self->_window sendEvent:[NSEvent keyEventWithType:NSEventTypeFlagsChanged location:NSZeroPoint modifierFlags:m timestamp:t windowNumber:self->_window.windowNumber context:nil
                characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:55]];
        };
        flags((NSUInteger)f[1].longLongValue);
        for (int i = 0; i < 2; i++) {
            NSEvent* e = [NSEvent keyEventWithType:i ? NSEventTypeKeyUp : NSEventTypeKeyDown location:NSZeroPoint modifierFlags:(NSUInteger)f[1].longLongValue timestamp:t
                windowNumber:_window.windowNumber context:nil characters:f[2] charactersIgnoringModifiers:f[2] isARepeat:NO keyCode:(unsigned short)f[0].intValue];
            if (i || ![_desk performKeyEquivalent:e]) [_window sendEvent:e];
        }
        flags(0);
    } else if ([verb isEqual:@"click"]) {
        const NSPoint p = [_desk convertPoint:NSMakePoint(f[0].doubleValue, f[1].doubleValue) toView:nil];
        for (int i = 0; i < 3; i++)
            [_window sendEvent:[NSEvent mouseEventWithType:i == 0 ? NSEventTypeMouseMoved : i == 1 ? NSEventTypeLeftMouseDown : NSEventTypeLeftMouseUp location:p modifierFlags:0
                timestamp:t windowNumber:_window.windowNumber context:nil eventNumber:i clickCount:1 pressure:1]];
    } else if ([verb isEqual:@"drag"] || [verb isEqual:@"drop"] || [verb isEqual:@"dragout"]) {  // X Y FILE|FILE, as the Finder does it; "mine" in their place: those that Windows gave last
        static Dragged* d;
        if (f.count < 2) return;
        const bool first = f.count > 2;
        if (first) {
            d = [Dragged new];
            if ([f[2] isEqual:@"mine"]) d.draggingSource = self;
            NSMutableArray<NSURL*>* files = [NSMutableArray array];
            for (NSString* p in [[[f subarrayWithRange:NSMakeRange(2, f.count - 2)] componentsJoinedByString:@" "] componentsSeparatedByString:@"|"]) [files addObject:[NSURL fileURLWithPath:p]];
            d.draggingPasteboard = [NSPasteboard pasteboardWithUniqueName];
            [d.draggingPasteboard clearContents], [d.draggingPasteboard writeObjects:files];
        }
        const double scale = _desk.dpi / 96.0;
        d.draggingLocation = [_desk convertPoint:NSMakePoint(f[0].doubleValue / scale, f[1].doubleValue / scale) toView:nil];
        const NSDragOperation o = first ? [_desk draggingEntered:(id)d] : [_desk draggingUpdated:(id)d];
        if ([verb isEqual:@"dragout"]) [_desk draggingExited:(id)d];
        else if ([verb isEqual:@"drop"] && o) [_desk performDragOperation:(id)d];
        if (![verb isEqual:@"drag"]) [_desk draggingEnded:(id)d];
        printf("dragged %lu\n", (unsigned long)o);
    } else printf("? %s\n", line.UTF8String);
    fflush(stdout);
}
@end

int main(int argc, char** argv) {
    signal(SIGPIPE, SIG_IGN);
    @autoreleasepool {
        [NSApplication sharedApplication];
        static App* app;
        NSApp.delegate = app = [App new];
        g_test = getenv("POCKETNT_APP_TEST") != NULL;
        NSApp.activationPolicy = g_test ? NSApplicationActivationPolicyAccessory : NSApplicationActivationPolicyRegular;
        if (g_test) [NSThread detachNewThreadWithBlock:^{
            char* line = NULL;
            size_t room = 0;
            for (ssize_t n; (n = getline(&line, &room, stdin)) > 0;) {
                NSString* s = [@(line) stringByTrimmingCharactersInSet:NSCharacterSet.newlineCharacterSet];
                dispatch_async(dispatch_get_main_queue(), ^{ [app test:s]; });
            }
        }];
        [NSApp run];
    }
}
