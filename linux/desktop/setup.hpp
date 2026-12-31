// The window that installs Windows when there is none: a face for setup.sh.
#pragma once
#include <SDL3/SDL.h>

#include <string>

namespace setup {

// Returns whether Windows is in `root` now; otherwise the user has closed the window. `home` has setup.sh.
bool install(SDL_Window* window, SDL_Renderer* to, const std::string& home, const std::string& root);
// Gives the Windows in `root` the drivers of this version, if it has others.
bool update(const std::string& home, const std::string& root);

}  // namespace setup
