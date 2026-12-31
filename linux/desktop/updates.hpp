// Whether there is a newer PocketNT (docs/linux.md, "New versions").
#pragma once
#include <functional>
#include <string>

struct SDL_Window;

namespace updates {

// At most once a day, in a thread of its own: `found` gets the version if there is a newer one that the user has not said no to.
void look(const std::string& folder, std::function<void(const std::string&)> found);
// Asks what to do with it.
void offer(SDL_Window* window, const std::string& folder, const std::string& version);
void turn(const std::string& folder, bool on);
std::string mine();

}  // namespace updates
