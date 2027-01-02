#pragma once
#include "ui.hpp"

// The taskbar's right-side system status cluster (network, volume, battery) and its quick-status flyout.
namespace status {

void init();
bool refresh();          // polls battery, volume and network; true if what is shown on the taskbar changed
enum class Room { Little, Some, Much };  // on the taskbar: for one picture, for all of them, or also for what is left of the battery as a number
int width(Room room);
int height_vertical();
int height_vertical_wide();
bool has_android();
bool mouse_mode();
void draw(Canvas &c, const RECT &r, bool hover, Room room);
void draw_vertical(Canvas &c, const RECT &r, bool hover);
void draw_vertical_wide(Canvas &c, const RECT &r, bool hover);
void tip(wchar_t *out, int cap);
bool shown();            // whether the quick-status flyout is open
void toggle();           // opens or closes the quick-status flyout
void open_mixer();       // opens the quick-status flyout directly on the per-app volume mixer
void hide();
void fit();              // to the screen and the colours as they are now
void wheel(int delta);   // adjusts master volume from a mouse wheel on the taskbar cluster

}  // namespace status
