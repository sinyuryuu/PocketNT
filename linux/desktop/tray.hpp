// Mirrors Windows Shell_NotifyIcon icons to the Linux desktop via Freedesktop/KDE StatusNotifierItem over D-Bus.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace tray {

// Action: 0 = left-click (Activate), 1 = right-click (ContextMenu). Called from the D-Bus thread.
using Callback = std::function<void(uint64_t hwnd, uint32_t id, int action)>;

void start(Callback on_click);
void update(uint64_t hwnd, uint32_t id, int size, std::vector<uint32_t> argb, std::string tip);
void remove(uint64_t hwnd, uint32_t id);
void stop();

}  // namespace tray
