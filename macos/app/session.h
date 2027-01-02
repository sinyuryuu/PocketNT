// The Windows of the app: a session in the virtual machine, and the connection to it as its display.
#import <Cocoa/Cocoa.h>

@protocol SessionWatcher
- (void)sessionSays:(NSString*)line;  // on the main thread; kernel/src/win32k/host.cpp has the lines
- (void)sessionEnded;                 // also there
// On the connection's thread. The memory with the picture, once; its size; and a part of it that is new. The session draws
// the next one after -send:@"g".
- (void)pictureIn:(void*)memory size:(size_t)size;
- (void)pictureWidth:(int)w height:(int)h stride:(int)stride start:(int)start;
- (void)pictureChanged:(NSRect)part;
@end

@interface Session : NSObject
- (instancetype)initWithHello:(NSString*)hello dpi:(int)dpi log:(NSString*)log watcher:(id<SessionWatcher>)watcher;
- (void)send:(NSString*)line;
- (void)run:(NSArray<NSString*>*)program;
// Files of Windows to a folder of the Mac's, the first as FOLDER/0/its name, the next in FOLDER/1. Waits, so not for the main thread; 0, or an errno.
- (int)copy:(NSArray<NSString*>*)paths to:(NSString*)folder;
- (void)tellTime:(int64_t)more;  // the Mac has slept; so many seconds more than it is, for tests
@end
