#import "desk.h"

#import <Carbon/Carbon.h>
#import <QuartzCore/QuartzCore.h>
#include <sys/mman.h>

enum { MOST = 3840 };  // pixels each way that Windows' screen can have (kScreenMost in kernel/src/win32k/host.hpp)

enum { SHIFT = 0x10, CONTROL = 0x11, ALT = 0x12, START = 0x5B, CAPS = 0x14 };

// The keys of a Mac by their place, as virtual keys of Windows. Letters are looked up again: they are where the layout has them.
static const unsigned char g_keys[128] = {
    'A', 'S', 'D', 'F', 'H', 'G', 'Z', 'X', 'C', 'V', 0xE2, 'B', 'Q', 'W', 'E', 'R', 'Y', 'T', '1', '2', '3', '4', '6', '5', 0xBB, '9', '7', 0xBD,
    '8', '0', 0xDD, 'O', 'U', 0xDB, 'I', 'P', 0x0D, 'L', 'J', 0xDE, 'K', 0xBA, 0xDC, 0xBC, 0xBF, 'N', 'M', 0xBE, 0x09, ' ', 0xC0, 0x08, 0, 0x1B,
    [65] = 0x6E, [67] = 0x6A, [69] = 0x6B, [71] = 0x90, [75] = 0x6F, 0x0D, [78] = 0x6D,
    [82] = 0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, [91] = 0x68, 0x69,
    [96] = 0x74, 0x75, 0x76, 0x72, 0x77, 0x78, [103] = 0x7A, [105] = 0x2C, [107] = 0x91, [109] = 0x79, 0x5D, 0x7B, [113] = 0x13, 0x2D, 0x24, 0x21, 0x2E,
    0x73, 0x23, 0x71, 0x22, 0x70, 0x25, 0x27, 0x28, 0x26};

@implementation Desk {
    CAMetalLayer* _metal;
    id<MTLDevice> _gpu;
    id<MTLCommandQueue> _queue;
    // The connection's thread has these.
    id<MTLBuffer> _memory;
    id<MTLTexture> _picture;
    int _stride, _start;

    double _scale;  // pixels of Windows for a point
    int _buttons;
    bool _late;      // the left one is up, and Windows is not told yet
    double _wheel[2];
    bool _held;        // a game turns its view with the mouse, which stays where it is then
    NSCursor *_cursor, *_own;  // the latter: a program's
    int _shape;
    int _down[128];    // which key of Windows each key of the Mac is while it is down
    NSEventModifierFlags _flags;
    bool _winKey;      // the right Command key is down
    NSEvent* _key;     // the one that the input method has now
    bool _taken;       // it has become text, or part of some
    NSRect _caret;     // in the pixels of Windows
    NSString* _marked;  // text that is not final yet
    NSTextField* _shown;
}

- (instancetype)initWithFrame:(NSRect)r {
    self = [super initWithFrame:r];
    _gpu = MTLCreateSystemDefaultDevice(), _queue = [_gpu newCommandQueue];
    _metal = [CAMetalLayer layer];
    _metal.device = _gpu, _metal.pixelFormat = MTLPixelFormatBGRA8Unorm, _metal.opaque = YES, _metal.framebufferOnly = NO;
    _metal.contentsGravity = kCAGravityTopLeft, _metal.backgroundColor = NSColor.blackColor.CGColor;
    self.layer = _metal, self.wantsLayer = YES;
    _cursor = NSCursor.arrowCursor, _shape = 32512, _seen = true;
    [self fit];
    return self;
}
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent*)e { return YES; }

// ---- size ----

- (void)fit {
    const NSSize z = self.bounds.size;
    const double most = MAX(z.width, z.height);
    _scale = MIN(self.window.backingScaleFactor ?: NSScreen.mainScreen.backingScaleFactor ?: 2, most > 0 ? MOST / most : 2);
    _metal.contentsScale = _scale;
}
- (int)dpi { return MAX(96, (int)(96 * _scale + 0.5)); }
- (NSString*)hello {
    const NSSize z = self.bounds.size;
    return _seen ? [NSString stringWithFormat:@"z %d %d %d", (int)(z.width * _scale), (int)(z.height * _scale), self.dpi] : @"z 0 0";
}
- (void)tellSize {
    [self fit];
    [_session send:self.hello];
}
- (void)setFrameSize:(NSSize)z {
    [super setFrameSize:z];
    // While the user pulls at the window, Windows follows ten times a second, as each size has programs lay themselves out anew.
    [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(tellSize) object:nil];
    if (self.inLiveResize) [self performSelector:@selector(tellSize) withObject:nil afterDelay:0.1 inModes:@[NSRunLoopCommonModes]];
    else [self tellSize];
}
- (void)viewDidEndLiveResize { [super viewDidEndLiveResize], [self tellSize]; }
- (void)viewDidChangeBackingProperties { [super viewDidChangeBackingProperties], [self tellSize]; }
- (void)setSeen:(bool)seen {
    if (seen == _seen) return;
    _seen = seen;
    [_session send:self.hello];
}

// ---- the picture, on the connection's thread ----

- (void)pictureIn:(void*)memory size:(size_t)size {
    _memory = [_gpu newBufferWithBytesNoCopy:memory length:size options:MTLResourceStorageModeShared deallocator:^(void* p, NSUInteger n) { munmap(p, n); }];
}
- (void)pictureWidth:(int)w height:(int)h stride:(int)stride start:(int)start {
    _stride = stride, _start = start;
    MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:(NSUInteger)w height:(NSUInteger)h mipmapped:NO];
    d.storageMode = MTLStorageModePrivate;  // the GPU's own affair
    id<MTLTexture> t = [_gpu newTextureWithDescriptor:d];
    @synchronized(self) { _picture = t; }
    _metal.drawableSize = CGSizeMake(w, h);
}
- (void)pictureChanged:(NSRect)part {
    Session* from = _session;
    const NSRect r = NSIntersectionRect(part, NSMakeRect(0, 0, _picture.width, _picture.height));
    if (!_memory || NSIsEmptyRect(r)) return [from send:@"g"];
    @autoreleasepool {
        const MTLRegion q = MTLRegionMake2D((NSUInteger)r.origin.x, (NSUInteger)r.origin.y, (NSUInteger)r.size.width, (NSUInteger)r.size.height);
        id<MTLCommandBuffer> work = [_queue commandBuffer];
        id<MTLBlitCommandEncoder> copy = [work blitCommandEncoder];
        [copy copyFromBuffer:_memory sourceOffset:(NSUInteger)_start + q.origin.y * (NSUInteger)_stride + q.origin.x * 4 sourceBytesPerRow:(NSUInteger)_stride
            sourceBytesPerImage:0 sourceSize:q.size toTexture:_picture destinationSlice:0 destinationLevel:0 destinationOrigin:q.origin];
        [copy endEncoding];
        [work addCompletedHandler:^(id<MTLCommandBuffer> b) { [from send:@"g"]; }];
        [work commit];
        id<CAMetalDrawable> to = [_metal nextDrawable];
        if (!to || to.texture.width != _picture.width || to.texture.height != _picture.height) return;
        work = [_queue commandBuffer], copy = [work blitCommandEncoder];
        [copy copyFromTexture:_picture toTexture:to.texture];
        [copy endEncoding];
        [work presentDrawable:to];
        [work commit];
    }
}
- (bool)save:(NSString*)path {
    id<MTLTexture> t;
    @synchronized(self) { t = _picture; }
    if (!t) return false;
    NSBitmapImageRep* b = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:(NSInteger)t.width pixelsHigh:(NSInteger)t.height bitsPerSample:8
        samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:(NSInteger)t.width * 4 bitsPerPixel:32];
    // Copied by the GPU, in its turn: what the processor reads while a new picture is being written has blocks of nonsense in it.
    id<MTLBuffer> bytes = [_gpu newBufferWithLength:t.width * t.height * 4 options:MTLResourceStorageModeShared];
    id<MTLCommandBuffer> work = [_queue commandBuffer];
    id<MTLBlitCommandEncoder> copy = [work blitCommandEncoder];
    [copy copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(t.width, t.height, 1)
        toBuffer:bytes destinationOffset:0 destinationBytesPerRow:t.width * 4 destinationBytesPerImage:0];
    [copy endEncoding];
    [work commit], [work waitUntilCompleted];
    memcpy(b.bitmapData, bytes.contents, bytes.length);
    unsigned char* p = b.bitmapData;
    for (size_t i = 0; i < t.width * t.height; i++, p += 4) { const unsigned char c = p[0]; p[0] = p[2], p[2] = c, p[3] = 255; }
    return [[b representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:path atomically:YES];
}

// ---- what the session says of the pointer and the caret ----

static NSCursor* cursor_of(int shape) {
    switch (shape) {
        case 0: {
            static NSCursor* none;
            if (!none) none = [[NSCursor alloc] initWithImage:[[NSImage alloc] initWithSize:NSMakeSize(1, 1)] hotSpot:NSZeroPoint];
            return none;
        }
        case 32513: return NSCursor.IBeamCursor;
        case 32515: return NSCursor.crosshairCursor;
        case 32642: case 32643:
            if (@available(macOS 15.0, *))
                return [NSCursor frameResizeCursorFromPosition:shape == 32642 ? NSCursorFrameResizePositionBottomRight : NSCursorFrameResizePositionBottomLeft
                                                  inDirections:NSCursorFrameResizeDirectionsAll];
            return NSCursor.arrowCursor;
        case 32644: return NSCursor.resizeLeftRightCursor;
        case 32645: return NSCursor.resizeUpDownCursor;
        case 32646: return NSCursor.openHandCursor;
        case 32648: return NSCursor.operationNotAllowedCursor;
        case 32649: return NSCursor.pointingHandCursor;
        default: return NSCursor.arrowCursor;
    }
}
// One that a program brings itself: which of its pixels points, how many of them 32 points are, its width and height, and each as AARRGGBB.
static NSCursor* own_cursor(const char* s) {
    int x, y, unit, w, h, at = 0;
    if (sscanf(s, "r %d %d %d %d %d %n", &x, &y, &unit, &w, &h, &at) != 5 || unit < 1 || w < 1 || h < 1 || w > 256 || h > 256 || strlen(s + at) != (size_t)w * h * 8) return nil;
    NSBitmapImageRep* b = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:w pixelsHigh:h bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
        colorSpaceName:NSDeviceRGBColorSpace bitmapFormat:NSBitmapFormatAlphaFirst | NSBitmapFormatAlphaNonpremultiplied bytesPerRow:w * 4 bitsPerPixel:32];
    s += at;
    for (int i = 0; i < w * h * 4; i++) b.bitmapData[i] = (unsigned char)(digittoint(s[2 * i]) << 4 | digittoint(s[2 * i + 1]));
    const double scale = unit / 32.0;
    b.size = NSMakeSize(w / scale, h / scale);
    NSImage* image = [[NSImage alloc] initWithSize:b.size];
    [image addRepresentation:b];
    return [[NSCursor alloc] initWithImage:image hotSpot:NSMakePoint(x / scale, y / scale)];
}
- (NSCursor*)pointer { return _cursor; }
- (void)resetCursorRects { [self addCursorRect:self.bounds cursor:_cursor]; }
- (void)hold:(bool)held {
    if (held == _held) return;
    _held = held;
    CGAssociateMouseAndMouseCursorPosition(!held);
}
- (bool)says:(NSString*)line {
    int x, y, w, h;
    const char* s = line.UTF8String;
    const bool own = s[0] == 'r' && s[1] == ' ';
    if (own || sscanf(s, "q %d", &x) == 1) {
        if (own) _own = own_cursor(s);
        else _shape = x;
        _cursor = _shape == 1 && _own ? _own : cursor_of(_shape);
        [self.window invalidateCursorRectsForView:self];
    } else if (sscanf(s, "m %d", &x) == 1) {
        [self hold:x && self.window.keyWindow];
    } else if (sscanf(s, "i %d %d %d %d", &x, &y, &w, &h) == 4) {
        _caret = NSMakeRect(x, y, w, h);
        [self showMarked];
        [self.inputContext invalidateCharacterCoordinates];
    } else return false;
    return true;
}

// ---- mouse ----

- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    for (NSTrackingArea* a in self.trackingAreas) [self removeTrackingArea:a];
    [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:self.bounds options:NSTrackingMouseMoved | NSTrackingActiveInKeyWindow owner:self userInfo:nil]];
}
- (void)setAsking:(bool)asking {
    _asking = asking;
    if (!asking && _late) [self drop];
}
- (void)mouse:(NSEvent*)e {
    if (_late) [self drop];
    const NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    NSString* s = [NSString stringWithFormat:@"m %d %d %d", (int)(p.x * _scale), (int)(p.y * _scale), _buttons];
    const bool moved = e.type == NSEventTypeMouseMoved || e.type == NSEventTypeLeftMouseDragged || e.type == NSEventTypeRightMouseDragged || e.type == NSEventTypeOtherMouseDragged;
    if (_held) s = [s stringByAppendingFormat:@" %d %d", moved ? (int)(e.deltaX * _scale) : 0, moved ? (int)(e.deltaY * _scale) : 0];
    [_session send:s];
}
- (void)button:(int)b down:(bool)down of:(NSEvent*)e {
    _buttons = down ? _buttons | b : _buttons & ~b;
    [self mouse:e];
}
- (void)mouseMoved:(NSEvent*)e { [self mouse:e]; }
- (void)mouseDragged:(NSEvent*)e {
    [self mouse:e];
    const bool was = _outside;
    _outside = (_buttons & 1) && !_held && !NSPointInRect([self convertPoint:e.locationInWindow fromView:nil], self.bounds);
    if (_outside && !was && _left) _left(e);
}
- (void)drop {
    _buttons &= ~1, _outside = _late = false;
    [self pointAt:self.window.mouseLocationOutsideOfEventStream held:false];
}
- (void)rightMouseDragged:(NSEvent*)e { [self mouse:e]; }
- (void)otherMouseDragged:(NSEvent*)e { [self mouse:e]; }
- (void)mouseDown:(NSEvent*)e { [self button:1 down:true of:e]; }
- (void)mouseUp:(NSEvent*)e {
    if (_outside && _asking) _late = true;
    else _outside = false, [self button:1 down:false of:e];
}
- (void)rightMouseDown:(NSEvent*)e { [self button:2 down:true of:e]; }
- (void)rightMouseUp:(NSEvent*)e { [self button:2 down:false of:e]; }
// The middle one, and those at the side, which lead back and forward.
- (void)otherMouseDown:(NSEvent*)e { if (e.buttonNumber >= 2 && e.buttonNumber <= 4) [self button:1 << e.buttonNumber down:true of:e]; }
- (void)otherMouseUp:(NSEvent*)e { if (e.buttonNumber >= 2 && e.buttonNumber <= 4) [self button:1 << e.buttonNumber down:false of:e]; }
// What the software of some mice, and a touchpad, make of back and forward.
- (void)swipeWithEvent:(NSEvent*)e {
    if (!e.deltaX) return;
    const int b = e.deltaX > 0 ? 8 : 16;
    [self button:b down:true of:e], [self button:b down:false of:e];
}
- (void)pointAt:(NSPoint)inWindow held:(bool)held {
    const NSPoint p = [self convertPoint:inWindow fromView:nil];
    [_session send:[NSString stringWithFormat:@"m %d %d %d", (int)(p.x * _scale), (int)(p.y * _scale), held]];
}
- (void)setTaker:(id<NSDraggingDestination>)t { _taker = t, [self registerForDraggedTypes:@[NSPasteboardTypeFileURL]]; }
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)d { return [_taker draggingEntered:d]; }
- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)d { return [_taker draggingUpdated:d]; }
- (BOOL)performDragOperation:(id<NSDraggingInfo>)d { return [_taker performDragOperation:d]; }
- (void)draggingExited:(id<NSDraggingInfo>)d { [_taker draggingExited:d]; }
- (void)draggingEnded:(id<NSDraggingInfo>)d { [_taker draggingEnded:d]; }
- (void)scrollWheel:(NSEvent*)e {
    // A notch of a wheel is 120 for Windows. A touchpad says how many points the page is to move, of which a notch is about 48.
    const double unit = e.hasPreciseScrollingDeltas ? 2.5 : 120, by[2] = {e.scrollingDeltaY * unit, -e.scrollingDeltaX * unit};
    for (int i = 0; i < 2; i++) {
        _wheel[i] += by[i];
        const int d = (int)_wheel[i];
        if (d) _wheel[i] -= d, [_session send:[NSString stringWithFormat:@"%c %d", "wh"[i], d]];
    }
}

// ---- keys ----

- (void)press:(int)key down:(bool)down { [_session send:[NSString stringWithFormat:@"k %d %d", key, down]]; }

static int key_of(NSEvent* e) {
    const int k = e.keyCode < 128 ? g_keys[e.keyCode] : 0;
    if (!k || (k < 'A' || k > 'Z') && k < 0xBA) return k;
    NSString* s = e.charactersIgnoringModifiers.uppercaseString;
    const unichar c = s.length == 1 ? [s characterAtIndex:0] : 0;
    return c >= 'A' && c <= 'Z' ? c : k;
}
- (void)strike:(NSEvent*)e with:(unichar)c {
    if (e.keyCode >= 128) return;
    const int k = _down[e.keyCode] ?: key_of(e);
    if (!k) return c ? [self type:[NSString stringWithCharacters:&c length:1]] : (void)0;  // keys that only other keyboards have, as those of Japan
    _down[e.keyCode] = k;
    [_session send:c ? [NSString stringWithFormat:@"k %d 1 %d", k, c] : [NSString stringWithFormat:@"k %d 1", k]];
}
// Command is Windows' Ctrl, so that copying and pasting are where a Mac has them.
static const struct { NSEventModifierFlags flag; int key; } g_modifiers[] = {
    {NSEventModifierFlagShift, SHIFT}, {NSEventModifierFlagControl | NSEventModifierFlagCommand, CONTROL}, {NSEventModifierFlagOption, ALT}};

static bool plain_layout(void) {
    TISInputSourceRef s = TISCopyCurrentKeyboardInputSource();
    const bool plain = s && CFEqual(TISGetInputSourceProperty(s, kTISPropertyInputSourceType), kTISTypeKeyboardLayout);
    if (s) CFRelease(s);
    return plain;
}
static unichar layout_has(const UCKeyboardLayout* l, int key, UInt32 modifiers) {
    UInt32 dead = 0;
    UniChar c[4];
    UniCharCount n = 0;
    return UCKeyTranslate(l, (UInt16)key, kUCKeyActionDown, modifiers, LMGetKbdType(), kUCKeyTranslateNoDeadKeysMask, &dead, 4, &n, c) == noErr && n == 1 ? c[0] : 0;
}
// The right Option key types what the layout has there, as AltGr does. The left one is Alt, for the menus of Windows, unless it is the
// only way to a character that programs need: @ [ ] { } | \ ~ and others on most keyboards outside of America.
static bool option_types(NSEvent* e) {
    enum { SHIFTED = shiftKey >> 8, OPTION = optionKey >> 8 };
    if (e.modifierFlags & NX_DEVICERALTKEYMASK) return true;
    TISInputSourceRef s = TISCopyCurrentKeyboardLayoutInputSource();
    CFDataRef d = s ? TISGetInputSourceProperty(s, kTISPropertyUnicodeKeyLayoutData) : NULL;
    bool only = false;
    if (d) {
        const UCKeyboardLayout* l = (const UCKeyboardLayout*)CFDataGetBytePtr(d);
        const unichar c = layout_has(l, e.keyCode, OPTION | (e.modifierFlags & NSEventModifierFlagShift ? SHIFTED : 0));
        only = c > 32 && c < 127;
        for (int k = 0; only && k <= 50; k++) only = layout_has(l, k, 0) != c && layout_has(l, k, SHIFTED) != c;
    }
    if (s) CFRelease(s);
    return only;
}
// Text, for which Alt is not down. Alone it would have been for the menu bar; "k 0 1" says that it was not.
- (void)type:(NSString*)s {
    if (_flags & NSEventModifierFlagOption) [_session send:@"k 0 1"], [self press:ALT down:false];
    [_session send:[@"t " stringByAppendingString:s]];
}
- (void)keyDown:(NSEvent*)e {
    [NSCursor setHiddenUntilMouseMoves:YES];
    const NSEventModifierFlags m = e.modifierFlags;
    const unichar c = e.characters.length == 1 ? [e.characters characterAtIndex:0] : 0;
    const bool types = c >= 32 && c < 0xF700 && c != 127, dead = !e.characters.length, option = m & NSEventModifierFlagOption;
    if (m & (NSEventModifierFlagControl | NSEventModifierFlagCommand)) return [self strike:e with:0];
    if (!_marked && plain_layout()) {
        if (option && !option_types(e)) return [self strike:e with:0];
        if (!dead) return option && types ? [self type:e.characters] : [self strike:e with:types ? c : 0];
    }
    // The input method decides what becomes of it. What it does not want comes back in doCommandBySelector:.
    _key = e, _taken = false;
    [self interpretKeyEvents:@[e]];
    _key = nil;
}
- (void)keyUp:(NSEvent*)e {
    if (e.keyCode >= 128 || !_down[e.keyCode]) return;
    [self press:_down[e.keyCode] down:false];
    _down[e.keyCode] = 0;
}
- (BOOL)performKeyEquivalent:(NSEvent*)e {
    if (e.type != NSEventTypeKeyDown || !(e.modifierFlags & NSEventModifierFlagCommand) || self.window.firstResponder != self) return NO;
    NSString* s = e.charactersIgnoringModifiers.lowercaseString;
    if ([@[@"q", @"h", @"m"] containsObject:s] || (e.modifierFlags & NSEventModifierFlagControl && [s isEqual:@"f"])) return NO;  // the Mac's own
    [self strike:e with:0];
    [self keyUp:e];  // the Mac does not tell when it goes up
    return YES;
}
- (void)flagsChanged:(NSEvent*)e {
    if (e.keyCode == 57) return [self press:CAPS down:true], [self press:CAPS down:false];
    if (e.keyCode == 54) {  // the right Command key is the one with Windows' sign
        _winKey = e.modifierFlags & NX_DEVICERCMDKEYMASK;
        return [self press:START down:_winKey];
    }
    const NSEventModifierFlags now = e.modifierFlags & NX_DEVICERCMDKEYMASK && !(e.modifierFlags & NX_DEVICELCMDKEYMASK) ? e.modifierFlags & ~NSEventModifierFlagCommand : e.modifierFlags;
    for (int i = 0; i < 3; i++)
        if (!(_flags & g_modifiers[i].flag) != !(now & g_modifiers[i].flag)) [self press:g_modifiers[i].key down:(now & g_modifiers[i].flag) != 0];
    _flags = now;
}
- (void)letGo {
    [_session send:@"k 0 1"];  // neither Start nor a menu bar: it was for the Mac
    for (int i = 0; i < 128; i++) if (_down[i]) [self press:_down[i] down:false], _down[i] = 0;
    if (_winKey) [self press:START down:false], _winKey = false;
    for (int i = 0; i < 3; i++) if (_flags & g_modifiers[i].flag) [self press:g_modifiers[i].key down:false];
    _flags = 0;
    [self hold:false];
    [self.inputContext discardMarkedText], [self unmarkText];
    if (!_buttons) return;
    _buttons = 0;
    const NSPoint p = [self convertPoint:self.window.mouseLocationOutsideOfEventStream fromView:nil];
    [_session send:[NSString stringWithFormat:@"m %d %d 0", (int)(p.x * _scale), (int)(p.y * _scale)]];
}

// ---- input methods ----

- (void)showMarked {
    if (!_marked.length) {
        _shown.hidden = YES;
        return;
    }
    if (!_shown) {
        _shown = [NSTextField labelWithString:@""];
        _shown.drawsBackground = YES, _shown.backgroundColor = NSColor.textBackgroundColor;
        [self addSubview:_shown];
    }
    _shown.attributedStringValue = [[NSAttributedString alloc] initWithString:_marked attributes:@{
        NSUnderlineStyleAttributeName: @(NSUnderlineStyleSingle), NSForegroundColorAttributeName: NSColor.textColor,
        NSFontAttributeName: [NSFont systemFontOfSize:MAX(12, MIN(40, _caret.size.height / _scale * 0.75))]}];
    [_shown sizeToFit];
    const NSSize z = _shown.frame.size, all = self.bounds.size;
    [_shown setFrameOrigin:NSMakePoint(MAX(0, MIN(_caret.origin.x / _scale, all.width - z.width)), MAX(0, MIN(_caret.origin.y / _scale, all.height - z.height)))];
    _shown.hidden = NO;
}
- (void)insertText:(id)text replacementRange:(NSRange)r {
    NSString* s = [text isKindOfClass:NSAttributedString.class] ? [text string] : text;
    const bool same = _key && !_marked && s.length == 1 && [s isEqual:_key.characters];
    [self unmarkText];
    _taken = true;
    if (same && !(_key.modifierFlags & NSEventModifierFlagOption)) return [self strike:_key with:[s characterAtIndex:0]];  // nothing has changed it: programs may want the key itself
    if (same && !option_types(_key)) return [self strike:_key with:0];
    NSArray* lines = [s componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet];
    for (NSUInteger i = 0; i < lines.count; i++) {
        if (i) [self press:0x0D down:true], [self press:0x0D down:false];
        if ([lines[i] length]) [self type:lines[i]];
    }
}
- (void)doCommandBySelector:(SEL)s { if (_key && !_taken) [self strike:_key with:0]; }
- (void)setMarkedText:(id)text selectedRange:(NSRange)a replacementRange:(NSRange)b {
    NSString* s = [text isKindOfClass:NSAttributedString.class] ? [text string] : text;
    _marked = s.length ? s : nil, _taken = true;
    if (_flags & NSEventModifierFlagOption) [_session send:@"k 0 1"];  // as in type:
    [self showMarked];
}
- (void)unmarkText { _marked = nil, [self showMarked]; }
- (BOOL)hasMarkedText { return _marked != nil; }
- (NSRange)markedRange { return _marked ? NSMakeRange(0, _marked.length) : NSMakeRange(NSNotFound, 0); }
- (NSRange)selectedRange { return NSMakeRange(_marked.length, 0); }
- (NSArray<NSAttributedStringKey>*)validAttributesForMarkedText { return @[]; }
- (NSAttributedString*)attributedSubstringForProposedRange:(NSRange)r actualRange:(NSRangePointer)a { return nil; }
- (NSUInteger)characterIndexForPoint:(NSPoint)p { return NSNotFound; }
- (NSRect)firstRectForCharacterRange:(NSRange)r actualRange:(NSRangePointer)a {
    const NSRect at = NSMakeRect(_caret.origin.x / _scale, _caret.origin.y / _scale, 1, MAX(16, _caret.size.height / _scale));
    return [self.window convertRectToScreen:[self convertRect:at toView:nil]];
}
@end
