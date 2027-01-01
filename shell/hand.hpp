#pragma once

// The other way round than carry.hpp: files that a program drags to the edge of the desktop, as its user takes them out of the window that
// shows it. "pntshell.exe hand NUMBER LIST" writes their paths to LIST, as carry reads them, with "D " before those of folders and "F "
// before others, and tells the display. Nothing happens if no program drags files.
namespace hand {
int run(int number, const wchar_t *list);
}
