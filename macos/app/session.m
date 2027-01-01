#import "session.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../host/client.h"

@implementation Session {
    __weak id<SessionWatcher> _watcher;
    dispatch_queue_t _out;  // lines go out in order, and the first ones wait here until there is somebody to take them
    int _session, _display;
    NSString* _file;
    NSCondition* _copied;  // and what it protects: the answers about files, by their number, and whether none will come any more
    NSMutableDictionary<NSNumber*, NSNumber*>* _answers;
    int _asked;
    bool _gone;
}

- (instancetype)initWithHello:(NSString*)hello dpi:(int)dpi log:(NSString*)log watcher:(id<SessionWatcher>)watcher {
    self = [super init];
    static int count;
    NSString* name = [NSString stringWithFormat:@"mac.%d.%d", getpid(), count++];
    _watcher = watcher, _session = _display = -1, _copied = [NSCondition new], _answers = [NSMutableDictionary dictionary];
    _out = dispatch_queue_create("session", DISPATCH_QUEUE_SERIAL);
    dispatch_async(_out, ^{
        // What the kernel is told goes with the program that starts it (client.c passes on what begins with POCKETNT_).
        setenv("POCKETNT_SHARED", PNT_SHARED, 1);
        setenv("POCKETNT_DPI", @(dpi).stringValue.UTF8String, 1);
        const char* session[] = {"--no-console", "--log", log.fileSystemRepresentation, "--session", name.UTF8String, "-vv"};
        const int parts = getenv("POCKETNT_VERBOSE") ? 6 : 5;  // for whoever looks for a mistake: every call, in the log
        self->_session = start_program(parts, (char**)session, WINDOWS, NULL, (struct pnt_size){0});
        const char* display[] = {"/init", "display", name.UTF8String};
        self->_display = start_program(3, (char**)display, ALONE, NULL, (struct pnt_size){0});
        [NSThread detachNewThreadWithBlock:^{ [self followSession]; }];
        [NSThread detachNewThreadWithBlock:^{ [self followDisplay]; }];
    });
    [self send:@"E"], [self send:hello], [self send:@"g"];
    return self;
}

- (void)send:(NSString*)line {
    NSData* d = [[line stringByAppendingString:@"\n"] dataUsingEncoding:NSUTF8StringEncoding];
    dispatch_async(_out, ^{ write_all(self->_display, d.bytes, d.length); });
}

- (void)run:(NSArray<NSString*>*)program { [self send:[@"r\t" stringByAppendingString:[program componentsJoinedByString:@"\t"]]]; }

- (int)copy:(NSArray<NSString*>*)paths to:(NSString*)folder {
    [_copied lock];
    NSNumber* number = @(++_asked);
    [self send:[NSString stringWithFormat:@"E\t%@\t%@\t%@", number, folder, [paths componentsJoinedByString:@"\t"]]];
    while (!_answers[number] && !_gone) [_copied wait];
    const int error = _answers[number] ? _answers[number].intValue : EPIPE;
    [_answers removeObjectForKey:number];
    [_copied unlock];
    return error;
}

- (void)tellTime:(int64_t)more {
    dispatch_async(_out, ^{
        const uint64_t t = now() + (uint64_t)(more * 1000000);
        [self tellSession:PNT_TIME with:&t size:sizeof t];
    });
}

- (void)tellSession:(uint32_t)type with:(const void*)p size:(uint32_t)n {
    @synchronized(self) {
        const struct pnt_frame f = {type, n};
        if (write_all(_session, &f, sizeof f)) write_all(_session, p, n);
    }
}

// What the kernel prints, and the end.
- (void)followSession {
    struct pnt_frame f;
    char* data = malloc(PNT_FRAME_MAX);
    while (read_all(_session, &f, sizeof f) && f.size <= PNT_FRAME_MAX && read_all(_session, data, f.size) && f.type != PNT_ENDED) {
        if (f.type != PNT_OUTPUT && f.type != PNT_ERRORS) continue;
        write_all(2, data, f.size);
        [self tellSession:PNT_TAKEN with:&f.size size:sizeof f.size];
    }
    free(data);
    dispatch_async(dispatch_get_main_queue(), ^{
        if (self->_file) unlink(self->_file.fileSystemRepresentation);
        [self->_watcher sessionEnded];
    });
}

- (void)followDisplay {
    struct pnt_frame f;
    char* data = NULL;
    while (read_all(_display, &f, sizeof f)) {
        if (f.size > 64 << 20 || !(data = realloc(data, f.size + 1)) || !read_all(_display, data, f.size)) break;
        data[f.size] = 0;
        int x, y, w, h;
        if (f.type == PNT_PICTURE) {
            if (![self mapPicture:data]) break;
        } else if (sscanf(data, "f %d %d %d %d", &x, &y, &w, &h) == 4) {
            [_watcher pictureWidth:x height:y stride:w start:h];
        } else if (sscanf(data, "d %d %d %d %d", &x, &y, &w, &h) == 4) {
            [_watcher pictureChanged:NSMakeRect(x, y, w, h)];
        } else if (sscanf(data, "E %d %d", &x, &y) == 2) {  // somebody waits for it
            [_copied lock];
            _answers[@(x)] = @(y);
            [_copied broadcast];
            [_copied unlock];
        } else {
            NSString* s = [[NSString alloc] initWithBytes:data length:f.size encoding:NSUTF8StringEncoding];
            if (s.length) dispatch_async(dispatch_get_main_queue(), ^{ [self->_watcher sessionSays:s]; });
        }
    }
    free(data);
    [_copied lock];
    _gone = true;
    [_copied broadcast];
    [_copied unlock];
}

- (bool)mapPicture:(const char*)name {
    char path[PATH_MAX + 64];
    snprintf(path, sizeof path, "%s/shared/%s", g_machine.folder, name);
    const int file = strchr(name, '/') ? -1 : open(path, O_RDWR | O_CLOEXEC);
    struct stat st;
    if (file < 0 || fstat(file, &st) != 0) return perror(path), false;
    const size_t size = ((size_t)st.st_size + 0x3FFF) & ~(size_t)0x3FFF;  // the Mac's pages
    void* m = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
    close(file);
    _file = @(path);  // stays until the end: the machine opens it again for each part that it maps
    if (m == MAP_FAILED) return perror(path), false;
    [_watcher pictureIn:m size:size];
    return true;
}
@end
