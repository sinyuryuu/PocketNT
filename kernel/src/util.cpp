#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <vector>

#include "log.hpp"
#include "nt.hpp"

namespace pn {

int g_verbose = 0;
static int g_log_fd = 2;

void log_open(const char* path) {
    int fd = ::open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd >= 0) g_log_fd = fd;
}

int log_fd() { return g_log_fd; }

static char g_log_prefix[24];
static int g_log_prefix_len = 0;

void log_set_prefix(const char* prefix) {
    g_log_prefix_len = std::snprintf(g_log_prefix, sizeof(g_log_prefix), "%s", prefix);
}

static long log_limit() {
    static const long limit = [] {
        const char* v = std::getenv("POCKETNT_LOG_LIMIT");
        return v ? std::atol(v) : 0;
    }();
    return limit;
}

// How often this process has written the same line, of those that it writes again and again. One line, 19,500 times from one program,
// left no room in a user's log for what came after.
constexpr u32 kSameLine = 100;
static u32 times_written(const char* text, int n) {
    static std::atomic<u64> seen[1024];  // the line's hash, with the count in the low 16 bits
    u64 h = 0xCBF29CE484222325;
    for (int i = 0; i < n; ++i) h = (h ^ static_cast<u8>(text[i])) * 0x100000001B3;
    std::atomic<u64>& at = seen[h >> 54];
    u64 was = at.load(std::memory_order_relaxed), now;
    do {
        now = (was ^ h) >> 16 ? (h & ~u64{0xFFFF}) | 1 : was + ((was & 0xFFFF) < 0xFFFF);
    } while (!at.compare_exchange_weak(was, now, std::memory_order_relaxed));
    return now & 0xFFFF;
}

bool log_again(unsigned long long where) {
    if (g_verbose != 1 || log_limit() <= 0) return g_verbose >= 1;
    const u32 times = times_written(reinterpret_cast<const char*>(&where), sizeof where);
    if (times == kSameLine) logf("[log] %llx: %u times, not written again", static_cast<unsigned long long>(where), times);
    return times < kSameLine;
}

static void vlog(const char* fmt, va_list ap) {
    char buf[2048];
    std::memcpy(buf, g_log_prefix, g_log_prefix_len);
    int at = g_log_prefix_len;
    static const bool time = std::getenv("POCKETNT_LOGTIME");  // seconds since some start, for all processes
    if (time) {
        timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        at += std::snprintf(buf + at, 24, "%4ld.%03ld ", static_cast<long>(t.tv_sec % 10000), t.tv_nsec / 1000000);
    }
    int n = std::vsnprintf(buf + at, sizeof(buf) - 1 - at, fmt, ap);
    if (n < 0) return;
    if (g_verbose == 1 && log_limit() > 0) {
        const u32 times = times_written(buf + at, std::min<int>(n, sizeof(buf) - 1 - at));
        if (times > kSameLine) return;
        if (times == kSameLine && at + n < static_cast<int>(sizeof(buf)) - 64) n += std::snprintf(buf + at + n, 64, " (%u times, not written again)", times);
    }
    n += at;
    if (n > static_cast<int>(sizeof(buf)) - 2) n = sizeof(buf) - 2;
    if (n == 0 || buf[n - 1] != '\n') buf[n++] = '\n';
    ssize_t r = ::write(g_log_fd, buf, n);
    (void)r;
}

bool log_details() {
    const long limit = log_limit();
    if (g_verbose != 1 || limit <= 0) return g_verbose >= 1;
    static std::atomic<bool> full{false};
    if (full.load(std::memory_order_relaxed)) return false;
    struct stat st;
    if (fstat(g_log_fd, &st) != 0 || st.st_size < limit) return true;
    if (!full.exchange(true, std::memory_order_relaxed)) {
        logf("[log] detail limit reached (%ld bytes); keeping errors only", limit);
    }
    return false;
}

void logf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vlog(fmt, ap);
    va_end(ap);
}

void fatal(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vlog(fmt, ap);
    va_end(ap);
    _exit(127);
}

std::u16string read_ustr(u64 p) {
    if (!p) return {};
    auto* us = gp<UnicodeString>(p);
    if (!us->Buffer || !us->Length) return {};
    return std::u16string(gp<char16_t>(us->Buffer), us->Length / 2);
}

std::string narrow(const std::u16string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        uint32_t c = s[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10) + (s[i + 1] - 0xDC00);
            ++i;
        }
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | (c >> 12));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (c >> 18));
            out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

std::u16string widen(const std::string& s) {
    std::u16string out;
    for (size_t i = 0; i < s.size();) {
        uint32_t c = static_cast<unsigned char>(s[i]);
        int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (extra) c &= (0x3F >> extra);
        ++i;
        for (int k = 0; k < extra && i < s.size(); ++k, ++i) c = (c << 6) | (static_cast<unsigned char>(s[i]) & 0x3F);
        if (c >= 0x10000) {
            c -= 0x10000;
            out += static_cast<char16_t>(0xD800 + (c >> 10));
            out += static_cast<char16_t>(0xDC00 + (c & 0x3FF));
        } else {
            out += static_cast<char16_t>(c);
        }
    }
    return out;
}

std::u16string upcase(std::u16string s) {
    for (auto& c : s) {
        if (c >= u'a' && c <= u'z') c = static_cast<char16_t>(c - 32);
    }
    return s;
}

// l_intl.nls has 16-bit words: a version, the size of the table for capitals (with this word), and the table. It is looked up by
// the upper 8, the next 4 and the lower 4 bits, and has the distance to the capital.
static std::vector<u16> g_capitals;

bool read_case_table(const std::string& file) {
    std::ifstream f(file, std::ios::binary);
    u16 head[2] = {};
    f.read(reinterpret_cast<char*>(head), sizeof head);
    if (!f || head[1] <= 256) return false;
    std::vector<u16> t(head[1] - 1);
    f.read(reinterpret_cast<char*>(t.data()), static_cast<std::streamsize>(t.size() * 2));
    if (!f) return false;
    g_capitals = std::move(t);
    return true;
}

char16_t fold_beyond_ascii(char16_t c) {
    auto at = [](size_t i) -> size_t { return i < g_capitals.size() ? g_capitals[i] : 0; };
    return static_cast<char16_t>(c + at(at(at(c >> 8) + (c >> 4 & 15)) + (c & 15)));
}

std::u16string fold(std::u16string s) {
    for (auto& c : s) c = fold(c);
    return s;
}

bool parse_guid(const std::string& text, Guid& g) {
    unsigned a, b, c, d[8];
    if (std::sscanf(text.c_str(), " {%8x-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x}", &a, &b, &c, d, d + 1, d + 2, d + 3, d + 4, d + 5, d + 6, d + 7) != 11 ||
        b > 0xFFFF || c > 0xFFFF)
        return false;
    g = {a, b | c << 16, d[0] | d[1] << 8 | d[2] << 16 | d[3] << 24, d[4] | d[5] << 8 | d[6] << 16 | d[7] << 24};
    return true;
}

}  // namespace pn
