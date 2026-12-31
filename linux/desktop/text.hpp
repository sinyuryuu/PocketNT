// Text for the few things that PocketNT says itself: with a font of the system, or without one in SDL's own plain letters.
#pragma once
#include <SDL3/SDL.h>

#include <string>

namespace text {

// Draws lines of UTF-8 with the top left corner at x, y; `size` is the height of a line. Returns how wide the widest is.
// `width` breaks lines that are longer. A renderer of null only measures.
float draw(SDL_Renderer* to, float x, float y, float size, SDL_Color color, const std::string& s, float width = 0, float* height = nullptr);

}  // namespace text
