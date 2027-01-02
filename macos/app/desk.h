// The desktop of Windows as a view of the Mac: its picture, and what the user does with it.
#import <Metal/Metal.h>

#import "session.h"

@interface Desk : NSView <NSTextInputClient>
@property(nonatomic) Session* session;
@property(readonly) int dpi;
@property(readonly) NSString* hello;    // the line with its size
@property(nonatomic) bool seen;         // Windows draws nothing for a window that is covered
- (void)pictureIn:(void*)memory size:(size_t)size;
- (void)pictureWidth:(int)w height:(int)h stride:(int)stride start:(int)start;
- (void)pictureChanged:(NSRect)part;
- (bool)says:(NSString*)line;           // whether the line was for the view
- (void)press:(int)key down:(bool)down;  // a virtual key of Windows
- (void)letGo;                          // of all keys and buttons
@property(nonatomic, weak) id<NSDraggingDestination> taker;  // of files that are dragged over the view
- (void)pointAt:(NSPoint)inWindow held:(bool)held;  // the mouse, while it drags something of the Mac
@property(nonatomic, copy) void (^left)(NSEvent*);   // the pointer has gone out with the left button held
@property(readonly) bool outside;       // it is still there
@property(nonatomic) bool asking;       // whether files are dragged out: a button that goes up meanwhile does so for Windows when that is known
- (void)drop;                           // the left button goes up, for Windows
- (bool)save:(NSString*)path;           // the picture, as PNG
- (NSCursor*)pointer;                   // as it looks over the view now
@end
