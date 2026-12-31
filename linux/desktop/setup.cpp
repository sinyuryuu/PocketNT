#include "setup.hpp"

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>

#include "text.hpp"

namespace setup {
namespace {

std::string content(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

// The script as a group of processes of its own, so that all of it can be ended.
pid_t start(const std::string& home, std::vector<std::string> args, int* said) {
    int p[2] = {-1, -1};
    if (said && pipe2(p, O_CLOEXEC) != 0) return -1;
    args.insert(args.begin(), {"/bin/sh", home + "/setup.sh"});
    std::vector<char*> v;
    for (auto& a : args) v.push_back(a.data());
    v.push_back(nullptr);
    const pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        dup2(open("/dev/null", O_RDONLY), 0);
        if (said) dup2(p[1], 1), dup2(p[1], 2);
        execv(v[0], v.data());
        _exit(127);
    }
    if (said) close(p[1]), *said = p[0], fcntl(p[0], F_SETFL, O_NONBLOCK);
    return pid;
}

struct Language {
    std::string code, name;
    double bytes = 0;
};
std::vector<Language> languages(const std::string& home) {
    static const std::map<std::string, const char*> kNames{{"en", "English"}, {"zh", "简体中文"}, {"zh-Hant", "繁體中文"}, {"cs", "Čeština"}, {"de", "Deutsch"},
        {"es", "Español"}, {"fr", "Français"}, {"it", "Italiano"}, {"nl", "Nederlands"}, {"pl", "Polski"}, {"pt", "Português (Brasil)"}, {"ro", "Română"}, {"tr", "Türkçe"},
        {"ru", "Русский"}, {"uk", "Українська"}, {"th", "Thai"}, {"ar", "Arabic"}, {"ja", "日本語"}, {"ko", "한국어"}};
    std::vector<Language> all;
    std::istringstream list(content(home + "/windows-images.txt"));
    for (std::string line; std::getline(list, line);) {
        std::istringstream part(line);
        Language l;
        std::string url, bytes;
        std::getline(part, l.code, '\t'), std::getline(part, url, '\t'), std::getline(part, bytes, '\t');
        l.bytes = std::atof(bytes.c_str());
        const auto n = kNames.find(l.code);
        l.name = n == kNames.end() ? l.code : n->second;
        all.push_back(l);
    }
    return all;
}

size_t own_language(const std::vector<Language>& all) {
    int n = 0;
    std::string want = "en";
    if (SDL_Locale** l = SDL_GetPreferredLocales(&n)) {
        if (n && l[0]->language) {
            const std::string country = l[0]->country ? l[0]->country : "";
            want = l[0]->language;
            if (want == "zh" && (country == "TW" || country == "HK" || country == "MO")) want = "zh-Hant";
        }
        SDL_free(l);
    }
    for (const std::string& w : {want, std::string("en")})
        for (size_t i = 0; i < all.size(); ++i)
            if (all[i].code == w) return i;
    return 0;
}

double number_after(const std::string& s, const char* word) {
    const size_t at = s.rfind(word);
    return at == s.npos ? 0 : std::atof(s.c_str() + at + SDL_strlen(word));
}

constexpr SDL_Color kInk{32, 40, 52, 255}, kSoft{96, 106, 122, 255}, kWhite{255, 255, 255, 255}, kBlue{20, 120, 220, 255};

}  // namespace

bool update(const std::string& home, const std::string& root) {
    const std::string have = content(home + "/version");
    if (have.empty() || content(root + ".version") == have) return true;
    int status = 0;
    const pid_t p = start(home, {"--update", "--root", root}, nullptr);
    return p > 0 && waitpid(p, &status, 0) == p && status == 0;
}

bool install(SDL_Window* window, SDL_Renderer* to, const std::string& home, const std::string& root) {
    const std::vector<Language> all = languages(home);
    size_t chosen = own_language(all);
    bool accepted = false, leave = false;
    pid_t script = -1;
    int out = -1;
    std::string said, line, status;
    float mx = -1, my = -1;
    const bool test = std::getenv("POCKETNT_APP_TEST");
    if (test) accepted = true;
    auto begin = [&] {
        if (!accepted || script > 0 || all.empty()) return;
        said = line = status = "";
        script = start(home, {"--accept-license", "--edge", "--language", all[chosen].code, "--root", root}, &out);
    };
    auto stop = [&] {
        if (script <= 0) return;
        kill(-script, SIGTERM), waitpid(script, nullptr, 0), close(out);
        script = -1, status = "Cancelled. What has been downloaded is kept, and used the next time.";
    };
    while (!leave) {
        const float k = std::max(1.0f, SDL_GetWindowDisplayScale(window));
        int pw, ph;
        SDL_GetRenderOutputSize(to, &pw, &ph);
        const float left = std::max(24 * k, (static_cast<float>(pw) - 640 * k) / 2), wide = std::min(640 * k, static_cast<float>(pw) - 48 * k);
        bool clicked = false, enter = false;
        for (SDL_Event e; SDL_PollEvent(&e);) {
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) leave = true;
            SDL_ConvertEventToRenderCoordinates(to, &e);
            if (e.type == SDL_EVENT_MOUSE_MOTION) mx = e.motion.x, my = e.motion.y;
            if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == 1) mx = e.button.x, my = e.button.y, clicked = true;
            if (e.type == SDL_EVENT_KEY_DOWN && script <= 0) {
                if (e.key.key == SDLK_RETURN) enter = true;
                if (e.key.key == SDLK_SPACE) accepted = !accepted;
                if ((e.key.key == SDLK_DOWN || e.key.key == SDLK_RIGHT) && chosen + 1 < all.size()) ++chosen;
                if ((e.key.key == SDLK_UP || e.key.key == SDLK_LEFT) && chosen) --chosen;
            }
        }
        const auto inside = [&](const SDL_FRect& r) { return mx >= r.x && my >= r.y && mx < r.x + r.w && my < r.y + r.h; };
        const auto box = [&](const SDL_FRect& r, SDL_Color c) { SDL_SetRenderDrawColor(to, c.r, c.g, c.b, 255), SDL_RenderFillRect(to, &r); };

        double part = -1;
        if (script > 0) {
            char b[4096];
            ssize_t n;
            while ((n = read(out, b, sizeof b)) > 0)
                for (ssize_t i = 0; i < n; ++i) {
                    if (b[i] != '\n') line += b[i];
                    else said = line, line.clear();
                }
            const std::string folder = root.substr(0, root.rfind('/'));
            if (said.starts_with("Downloading")) {
                struct stat st{};
                const double have = stat((folder + "/windows-" + all[chosen].code + ".esd").c_str(), &st) == 0 ? static_cast<double>(st.st_size) : 0;
                char t[96];
                SDL_snprintf(t, sizeof t, "Downloading Windows from Microsoft: %.1f of %.1f GB", have / 1e9, all[chosen].bytes / 1e9);
                status = t, part = have / all[chosen].bytes;
            } else if (said.starts_with("Checking")) {
                status = "Checking the download", part = 1;
            } else if (said.starts_with("Installing")) {
                const std::string log = content(root + ".part.log");
                const double total = number_after(log, "total ");
                status = "Installing Windows", part = total > 0 ? number_after(log, "done ") / total : 0;
            } else status = "Starting", part = 0;
            int code = 0;
            if (waitpid(script, &code, WNOHANG) == script) {
                close(out), script = -1;
                if (code == 0) return true;
                if (!line.empty()) said = line;
                status = said.starts_with("setup: ") ? said.substr(7) : said.empty() ? "Windows was not installed." : said;
                if (test) return SDL_Log("setup: %s", status.c_str()), false;
            }
        } else if (test) begin();

        SDL_SetRenderDrawColor(to, 246, 249, 253, 255), SDL_RenderClear(to);
        float y = 28 * k, h = 0;
        text::draw(to, left, y, 28 * k, kInk, "Install Windows"), y += 46 * k;
        char size[16];
        SDL_snprintf(size, sizeof size, "%.1f GB", all.empty() ? 0 : all[chosen].bytes / 1e9);
        text::draw(to, left, y, 16 * k, kSoft, std::string("PocketNT contains no Windows. It gets Windows 11 from Microsoft, ") + size +
            ", checks it and installs what is needed. About 16 GB have to be free meanwhile. Microsoft's license terms apply to Windows.", wide, &h);
        y += h + 14 * k;
        text::draw(to, left, y, 16 * k, kInk, "Language of Windows"), y += 26 * k;
        const int columns = std::max(2, static_cast<int>(wide / (150 * k)));
        const float cell = wide / static_cast<float>(columns);
        for (size_t i = 0; i < all.size(); ++i) {
            const SDL_FRect r{left + static_cast<float>(static_cast<int>(i) % columns) * cell, y + static_cast<float>(static_cast<int>(i) / columns) * 32 * k, cell - 6 * k, 27 * k};
            if (clicked && inside(r) && script <= 0) chosen = i;
            box(r, i == chosen ? kBlue : inside(r) && script <= 0 ? SDL_Color{214, 228, 244, 255} : SDL_Color{230, 237, 246, 255});
            text::draw(to, r.x + 9 * k, r.y + 5 * k, 16 * k, i == chosen ? kWhite : kInk, all[i].name);
        }
        y += static_cast<float>((static_cast<int>(all.size()) + columns - 1) / columns) * 32 * k + 14 * k;
        const SDL_FRect tick{left, y, 20 * k, 20 * k}, tick_line{left, y, wide, 22 * k};
        if (clicked && inside(tick_line) && script <= 0) accepted = !accepted;
        box(tick, accepted ? kBlue : SDL_Color{190, 202, 218, 255});
        if (!accepted) box({tick.x + 2 * k, tick.y + 2 * k, tick.w - 4 * k, tick.h - 4 * k}, kWhite);
        else for (float d = 0; d < 11; d += 0.5f)  // a check mark
            box({tick.x + (d < 4 ? 4 + d : 4 + d) * k, tick.y + (d < 4 ? 9 + d : 17 - d) * k, 2.2f * k, 2.2f * k}, kWhite);
        text::draw(to, left + 30 * k, y + 1 * k, 16 * k, kInk, "I have a license for Windows 11 and accept Microsoft's license terms", wide - 30 * k, &h);
        y += std::max(h, 22 * k) + 16 * k;
        const SDL_FRect go{left, y, 130 * k, 36 * k};
        const bool can = accepted && !all.empty();
        box(go, script > 0 ? SDL_Color{120, 134, 152, 255} : can ? kBlue : SDL_Color{190, 202, 218, 255});
        const char* label = script > 0 ? "Cancel" : status.empty() || status.starts_with("Cancelled") ? "Install" : "Try Again";
        const float lw = text::draw(nullptr, 0, 0, 17 * k, kWhite, label);
        text::draw(to, go.x + (go.w - lw) / 2, go.y + 9 * k, 17 * k, kWhite, label);
        if (clicked && inside(go) && script > 0) stop();
        else if ((clicked && inside(go)) || enter) begin();
        if (part >= 0) {
            box({left + 150 * k, y + 14 * k, wide - 150 * k, 8 * k}, {218, 226, 236, 255});
            box({left + 150 * k, y + 14 * k, (wide - 150 * k) * static_cast<float>(std::clamp(part, 0.0, 1.0)), 8 * k}, kBlue);
        }
        y += 48 * k;
        text::draw(to, left, y, 16 * k, kSoft, status, wide);
        SDL_RenderPresent(to);
        SDL_WaitEventTimeout(nullptr, script > 0 ? 200 : 1000);
    }
    stop();
    return false;
}

}  // namespace setup
