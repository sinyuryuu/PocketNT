#import "setup.h"

#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>

extern char** environ;

// Starts setup.sh in a process group of its own, so that all it has started can be ended with it. `output` gets what it says.
static pid_t start_script(NSString* home, NSArray<NSString*>* arguments, int output) {
    NSString* script = [home stringByAppendingPathComponent:@"setup.sh"];
    const char* args[16] = {"/bin/sh", script.fileSystemRepresentation};
    for (NSUInteger i = 0; i < arguments.count && i < 12; i++) args[2 + i] = arguments[i].UTF8String;
    posix_spawn_file_actions_t files;
    posix_spawnattr_t how;
    posix_spawn_file_actions_init(&files), posix_spawnattr_init(&how);
    posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&files, output, 1), posix_spawn_file_actions_adddup2(&files, output, 2);
    posix_spawnattr_setflags(&how, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_CLOEXEC_DEFAULT);
    pid_t p = 0;
    if (posix_spawn(&p, args[0], &files, &how, (char**)args, environ)) p = 0;
    posix_spawn_file_actions_destroy(&files), posix_spawnattr_destroy(&how);
    return p;
}

static NSString* version_file(NSString* disk) { return [disk stringByAppendingPathExtension:@"version"]; }
static NSString* version_of(NSString* home) { return [NSString stringWithContentsOfFile:[home stringByAppendingPathComponent:@"version"] encoding:NSUTF8StringEncoding error:nil] ?: @""; }
void keep_version(NSString* home, NSString* disk) { [version_of(home) writeToFile:version_file(disk) atomically:YES encoding:NSUTF8StringEncoding error:nil]; }
bool update_drivers(NSString* home, NSString* disk) {
    if ([version_of(home) isEqual:[NSString stringWithContentsOfFile:version_file(disk) encoding:NSUTF8StringEncoding error:nil]]) return true;
    const pid_t p = start_script(home, @[@"--update", @"--disk", disk], 2);
    int status = 1;
    if (!p || waitpid(p, &status, 0) != p || status) return false;
    keep_version(home, disk);
    return true;
}

@interface Setup : NSObject <NSWindowDelegate>
@end

@implementation Setup {
    NSString *_home, *_disk, *_code;
    void (^_done)(void);
    NSWindow* _window;
    NSPopUpButton* _language;
    NSButton *_accept, *_go;
    NSProgressIndicator* _bar;
    NSTextField* _status;
    NSArray<NSArray<NSString*>*>* _images;
    NSString* _said;  // the last line of the script
    NSTimer* _timer;
    pid_t _script;
    double _size;  // of the download
}

- (instancetype)initWithHome:(NSString*)home disk:(NSString*)disk done:(void (^)(void))done {
    self = [super init];
    _home = home, _disk = disk, _done = done;
    NSMutableArray* images = [NSMutableArray array];
    for (NSString* line in [[NSString stringWithContentsOfFile:[home stringByAppendingPathComponent:@"windows-images.txt"] encoding:NSUTF8StringEncoding error:nil] componentsSeparatedByString:@"\n"]) {
        NSArray* f = [line componentsSeparatedByString:@"\t"];
        if (f.count >= 4) [images addObject:f];
    }
    _images = images;

    NSTextField* title = [NSTextField labelWithString:@"Install Windows"];
    title.font = [NSFont systemFontOfSize:22 weight:NSFontWeightSemibold];
    NSTextField* text = [NSTextField wrappingLabelWithString:
        @"PocketNT contains no Windows. It gets Windows 11 for ARM64 from Microsoft, 6.4 GB, checks it and installs what is needed. "
        @"About 16 GB have to be free meanwhile. Microsoft's license terms apply to Windows."];
    text.preferredMaxLayoutWidth = 440;
    _language = [NSPopUpButton new];
    NSString* own = NSLocale.preferredLanguages.firstObject.lowercaseString ?: @"en";
    NSInteger best = 0;
    NSUInteger length = 0;
    for (NSArray<NSString*>* f in _images) {
        NSString* code = f[0];
        [_language addItemWithTitle:[[NSLocale localeWithLocaleIdentifier:code] localizedStringForLocaleIdentifier:code].localizedCapitalizedString ?: code];
        if (([own hasPrefix:code.lowercaseString] && code.length > length) || (!length && [code isEqual:@"en"]))
            best = _language.numberOfItems - 1, length = [own hasPrefix:code.lowercaseString] ? code.length : 0;
        if (!length && [code hasPrefix:@"zh"] && [own hasPrefix:@"zh"] && ([own containsString:@"hant"] == ([code.lowercaseString containsString:@"tw"] || [code.lowercaseString containsString:@"hant"])))
            best = _language.numberOfItems - 1, length = 2;
    }
    [_language selectItemAtIndex:best];
    _accept = [NSButton checkboxWithTitle:@"I have a license for Windows 11 and accept Microsoft's license terms" target:self action:@selector(accept:)];
    _go = [NSButton buttonWithTitle:@"Install" target:self action:@selector(go:)];
    _go.keyEquivalent = @"\r", _go.enabled = NO;
    _bar = [NSProgressIndicator new];
    _bar.indeterminate = NO, _bar.maxValue = 1, _bar.hidden = YES;
    _status = [NSTextField wrappingLabelWithString:@""];
    _status.textColor = NSColor.secondaryLabelColor, _status.preferredMaxLayoutWidth = 440;
    NSStackView* row = [NSStackView stackViewWithViews:@[[NSTextField labelWithString:@"Language of Windows:"], _language]];
    NSStackView* all = [NSStackView stackViewWithViews:@[title, text, row, _accept, _bar, _status, _go]];
    all.orientation = NSUserInterfaceLayoutOrientationVertical, all.alignment = NSLayoutAttributeLeading, all.spacing = 14;
    all.edgeInsets = NSEdgeInsetsMake(24, 28, 24, 28);
    [_bar.widthAnchor constraintEqualToConstant:440].active = YES;
    _window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 496, 330) styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable backing:NSBackingStoreBuffered defer:NO];
    _window.releasedWhenClosed = NO, _window.title = @"PocketNT", _window.delegate = self, _window.contentView = all;
    [_window center];
    if (getenv("POCKETNT_APP_TEST")) _window.ignoresMouseEvents = YES, [_window orderBack:nil];
    else [_window makeKeyAndOrderFront:nil];
    return self;
}

// Tests: "accept", "go" (which is also "Cancel"), "language CODE", "state", "save FILE".
- (void)test:(NSArray<NSString*>*)f {
    NSString* verb = f[0];
    if ([verb isEqual:@"accept"]) [_accept performClick:nil];
    else if ([verb isEqual:@"go"]) [_go performClick:nil];
    else if ([verb isEqual:@"language"] && f.count > 1) {
        for (NSUInteger i = 0; i < _images.count; i++) if ([_images[i][0] isEqual:f[1]]) [_language selectItemAtIndex:(NSInteger)i];
    } else if ([verb isEqual:@"save"] && f.count > 1) {
        NSView* v = _window.contentView.superview;  // with the background
        NSBitmapImageRep* b = [v bitmapImageRepForCachingDisplayInRect:v.bounds];
        [v cacheDisplayInRect:v.bounds toBitmapImageRep:b];
        printf("setup save %s\n", [[b representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:f[1] atomically:YES] ? "ok" : "failed");
    }
    printf("setup %s, %s, %.2f, %s, %s\n", _go.title.UTF8String, _go.enabled ? "on" : "off", _bar.hidden ? -1 : _bar.doubleValue, _language.titleOfSelectedItem.UTF8String, _status.stringValue.UTF8String);
}

- (void)accept:(id)sender { _go.enabled = _accept.state == NSControlStateValueOn; }

- (void)go:(id)sender {
    if (_script) {  // it says "Cancel" now
        kill(-_script, SIGTERM);
        _go.enabled = NO;
        return;
    }
    NSArray<NSString*>* f = _images[(NSUInteger)_language.indexOfSelectedItem];
    _code = f[0], _size = f[2].doubleValue, _said = @"";
    [NSFileManager.defaultManager createDirectoryAtPath:_disk.stringByDeletingLastPathComponent withIntermediateDirectories:YES attributes:nil error:nil];
    int out[2];
    if (pipe(out) != 0) return;
    for (int i = 0; i < 2; i++) fcntl(out[i], F_SETFD, FD_CLOEXEC);
    _script = start_script(_home, @[@"--accept-license", @"--edge", @"--language", _code, @"--disk", _disk], out[1]);
    close(out[1]);
    _language.enabled = _accept.enabled = NO, _bar.hidden = NO, _go.title = @"Cancel", _status.stringValue = @"";
    _timer = [NSTimer scheduledTimerWithTimeInterval:0.5 repeats:YES block:^(NSTimer* t) { [self look]; }];
    const pid_t script = _script;
    const int from = out[0];
    [NSThread detachNewThreadWithBlock:^{
        FILE* in = fdopen(from, "r");
        char* line = NULL;
        size_t room = 0;
        while (getline(&line, &room, in) > 0) {
            NSString* s = [[NSString stringWithUTF8String:line] ?: @"" stringByTrimmingCharactersInSet:NSCharacterSet.newlineCharacterSet];
            if (s.length) dispatch_async(dispatch_get_main_queue(), ^{ self->_said = s, [self look]; });
        }
        free(line), fclose(in);
        int status = 1;
        waitpid(script, &status, 0);
        dispatch_async(dispatch_get_main_queue(), ^{ [self endedWith:status]; });
    }];
}

static double number_after(NSString* text, NSString* word) {
    const NSRange r = [text rangeOfString:word options:NSBackwardsSearch];
    return r.location == NSNotFound ? 0 : [text substringFromIndex:NSMaxRange(r)].doubleValue;
}

- (void)look {
    if (!_script) return;
    NSString* folder = _disk.stringByDeletingLastPathComponent;
    double part = -1;
    if ([_said hasPrefix:@"Downloading"]) {
        NSString* file = [folder stringByAppendingPathComponent:[NSString stringWithFormat:@"windows-%@.esd", _code]];
        const double have = (double)[NSFileManager.defaultManager attributesOfItemAtPath:file error:nil].fileSize;
        part = _size > 0 ? have / _size : 0;
        _status.stringValue = [NSString stringWithFormat:@"Downloading Windows from Microsoft: %.1f of %.1f GB", have / 1e9, _size / 1e9];
    } else if ([_said hasPrefix:@"Installing"]) {
        NSString* log = [NSString stringWithContentsOfFile:[_disk stringByAppendingString:@".part.log"] encoding:NSUTF8StringEncoding error:nil] ?: @"";
        const double total = number_after(log, @"total ");
        if (total > 0) part = number_after(log, @"done ") / total;
        _status.stringValue = @"Installing Windows";
    } else {
        _status.stringValue = _said;
    }
    _bar.indeterminate = part < 0;
    if (part < 0) [_bar startAnimation:nil];
    else [_bar stopAnimation:nil], _bar.doubleValue = part;
}

- (void)endedWith:(int)status {
    [_timer invalidate];
    _script = 0;
    if (status == 0) {
        keep_version(_home, _disk);
        _window.delegate = nil;
        [_window close];
        return _done();
    }
    const bool cancelled = !_go.enabled;
    _language.enabled = _accept.enabled = _go.enabled = YES, _bar.hidden = YES, _go.title = cancelled ? @"Install" : @"Try Again";
    _status.stringValue = cancelled ? @"Cancelled. What has been downloaded is kept, and used the next time."
                                    : [_said hasPrefix:@"setup: "] ? [_said substringFromIndex:7] : _said.length ? _said : @"Windows was not installed.";
}

- (BOOL)windowShouldClose:(NSWindow*)w {
    if (_script) kill(-_script, SIGTERM), waitpid(_script, NULL, 0);
    exit(0);
}
@end

static Setup* setup;
void test_setup(NSArray<NSString*>* line) {
    if (setup) [setup test:line];
    else puts("setup closed");
}
void install_windows(NSString* home, NSString* disk, void (^done)(void)) {
    setup = [[Setup alloc] initWithHome:home disk:disk done:^{ done(), setup = nil; }];
}
