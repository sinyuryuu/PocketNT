// The window that gets Windows from Microsoft and installs it, with setup.sh as the command does.
#import <Cocoa/Cocoa.h>

void install_windows(NSString* home, NSString* disk, void (^done)(void));  // `done` once Windows is there; closing the window ends the app
// Gives a Windows that is there the drivers of this version, if it has those of another. False if that failed.
bool update_drivers(NSString* home, NSString* disk);
void keep_version(NSString* home, NSString* disk);
void test_setup(NSArray<NSString*>* line);
