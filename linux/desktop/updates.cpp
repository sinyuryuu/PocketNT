#include "updates.hpp"

#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <thread>
#include <unistd.h>

namespace updates {
namespace {

constexpr const char* kPage = "https://github.com/everettjf/PocketNT/releases/latest";
constexpr const char* kTag = "/releases/tag/v";
constexpr long long kDay = 24 * 3600;

// What is remembered, each in a file of its own: when it was asked last, which version is not wanted, and whether it is turned off.
std::string read(const std::string& file) {
    std::ifstream in(file);
    std::string s;
    std::getline(in, s);
    return s;
}
void write(const std::string& file, const std::string& what) { std::ofstream(file) << what << '\n'; }

// The address that the page of the latest release leads to ends in its version. curl is there: setup.sh needs it, too.
std::string latest() {
    if (const char* pretend = std::getenv("POCKETNT_PRETEND_LATEST")) return pretend;  // for tests
    FILE* p = popen((std::string("curl -sS -I -m 20 -o /dev/null -w '%{redirect_url}' ") + kPage + " 2>/dev/null").c_str(), "re");
    if (!p) return {};
    char b[512];
    const size_t n = std::fread(b, 1, sizeof b, p);
    pclose(p);
    const std::string s(b, n);
    const size_t at = s.find(kTag);
    if (at == s.npos) return {};
    const std::string v = s.substr(at + std::strlen(kTag));
    return v.empty() || v.find_first_not_of("0123456789.") != v.npos ? std::string() : v;
}

}  // namespace

std::string mine() { return POCKETNT_VERSION; }

void look(const std::string& folder, std::function<void(const std::string&)> found) {
    const long long now = std::time(nullptr), last = std::atoll(read(folder + "/looked-for-updates").c_str());
    if (access((folder + "/no-updates").c_str(), F_OK) == 0 || (now >= last && now - last < kDay)) return;
    std::thread([=] {
        const std::string v = latest();
        if (v.empty()) return;  // another time
        write(folder + "/looked-for-updates", std::to_string(now));
        if (strverscmp(v.c_str(), POCKETNT_VERSION) > 0 && v != read(folder + "/skipped-update")) found(v);
    }).detach();
}

void offer(SDL_Window* window, const std::string& folder, const std::string& version) {
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Later"}, {0, 1, "Skip This Version"}, {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 2, "Open Download Page"}};
    const std::string title = "PocketNT " + version + " is out",
        text = "You have " + mine() + ". Unpack the new version over this folder: Windows, your programs and files stay.\n\n"
               "pocketnt-desktop --no-updates turns this question off.";
    const SDL_MessageBoxData box{SDL_MESSAGEBOX_INFORMATION, window, title.c_str(), text.c_str(), SDL_arraysize(buttons), buttons, nullptr};
    int chosen = 0;
    if (!SDL_ShowMessageBox(&box, &chosen)) return;
    if (chosen == 1) write(folder + "/skipped-update", version);
    if (chosen == 2) SDL_OpenURL(kPage);
}

void turn(const std::string& folder, bool on) {
    const std::string file = folder + "/no-updates";
    if (on) unlink(file.c_str());
    else write(file, "");
    std::printf("PocketNT %s for new versions.\n", on ? "looks once a day" : "does not look");
}

}  // namespace updates
