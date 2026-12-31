// Compiled shaders kept on disk across processes, checked on load, and turned off by environment variable.
#include <windows.h>

#include <GL/gl.h>
#include <GL/glext.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <vector>

#define NEEDS(X) \
    X(CREATESHADER, CreateShader) X(SHADERSOURCE, ShaderSource) X(COMPILESHADER, CompileShader) \
    X(GETSHADERIV, GetShaderiv) X(GETSHADERINFOLOG, GetShaderInfoLog) X(DELETESHADER, DeleteShader) \
    X(CREATEPROGRAM, CreateProgram) X(ATTACHSHADER, AttachShader) X(LINKPROGRAM, LinkProgram) \
    X(GETPROGRAMIV, GetProgramiv) X(GETPROGRAMINFOLOG, GetProgramInfoLog) X(USEPROGRAM, UseProgram) \
    X(GETUNIFORMLOCATION, GetUniformLocation) X(UNIFORM1I, Uniform1i) \
    X(GENVERTEXARRAYS, GenVertexArrays) X(BINDVERTEXARRAY, BindVertexArray) \
    X(GENFRAMEBUFFERS, GenFramebuffers) X(BINDFRAMEBUFFER, BindFramebuffer) \
    X(FRAMEBUFFERTEXTURE2D, FramebufferTexture2D)
#define X(a, b) static PFNGL##a##PROC gl##b;
NEEDS(X)
#undef X

static const char kAll[] = "vvoid main() { gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0); }";
static const char kBlue[] = "fout vec4 result; void main() { result = vec4(0.0, 0.0, 1.0, 1.0); }";
static const char kRed[] = "fout vec4 result; void main() { result = vec4(1.0, 0.0, 0.0, 1.0); }";
static const char kGreen[] = "fout vec4 result; void main() { result = vec4(0.0, 1.0, 0.0, 1.0); }";
static const char kGradient[] =
    "funiform sampler2D t; uniform int steps; out vec4 result;\n"
    "void main() {\n"
    "    vec2 uv = gl_FragCoord.xy * 0.01;\n"
    "    for (int i = 0; i < steps; ++i) {\n"
    "        if (uv.x > 0.5) break;\n"
    "        uv = texture(t, uv).xy;\n"
    "    }\n"
    "    result = steps < 0 ? vec4(uv, 0.0, 1.0) : vec4(texture(t, vec2(0.5)).rgb, 1.0);\n"
    "}";

static bool start_gl() {
    WNDCLASSW c{};
    c.style = CS_OWNDC, c.lpfnWndProc = DefWindowProcW, c.lpszClassName = L"gl_cache";
    RegisterClassW(&c);
    HWND w = CreateWindowW(L"gl_cache", L"gl_cache", WS_POPUP, 0, 0, 32, 32, nullptr, nullptr, nullptr, nullptr);
    HDC dc = GetDC(w);
    PIXELFORMATDESCRIPTOR d{sizeof d, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32};
    SetPixelFormat(dc, ChoosePixelFormat(dc, &d), &d);
    HGLRC gl = wglCreateContext(dc);
    if (!gl || !wglMakeCurrent(dc, gl)) return printf("no OpenGL: %lu\n", GetLastError()), false;
#define X(a, b) if (!(gl##b = (PFNGL##a##PROC)wglGetProcAddress("gl" #b))) return printf("no gl%s\n", #b), false;
    NEEDS(X)
#undef X
    GLuint array = 0, f = 0, color = 0;
    glGenVertexArrays(1, &array), glBindVertexArray(array);
    glGenTextures(1, &color), glBindTexture(GL_TEXTURE_2D, color);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &f), glBindFramebuffer(GL_FRAMEBUFFER, f);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
    glViewport(0, 0, 16, 16);
    return true;
}

static GLuint program(const char* v, const char* f) {
    const GLuint p = glCreateProgram();
    const char* const pair[2] = {v, f};
    for (const char* src : pair) {
        const GLuint s = glCreateShader(*src == 'v' ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
        const char* all[] = {"#version 330\n", src + 1};
        glShaderSource(s, 2, all, nullptr);
        glCompileShader(s);
        GLint ok = 0;
        char log[1024];
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) glGetShaderInfoLog(s, sizeof log, nullptr, log), printf("shader: %s\n", log);
        glAttachShader(p, s);
        glDeleteShader(s);
    }
    glLinkProgram(p);
    GLint ok = 0;
    char log[1024];
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) glGetProgramInfoLog(p, sizeof log, nullptr, log), printf("program: %s\n", log);
    glUseProgram(p);
    return p;
}

static uint32_t pixel() {
    BYTE p[4] = {};
    glReadPixels(8, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

static void look(const char* what) { printf("%s: %08x\n", what, pixel()); }

static GLuint make_tex() {
    const BYTE one[] = {0x20, 0x80, 0xE0, 0xFF};
    GLuint t = 0;
    glGenTextures(1, &t), glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, one);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return t;
}

static std::wstring shaders_dir(const std::wstring& root) { return root + L"\\PocketNT\\shaders"; }

static std::vector<std::wstring> list_dxbc(const std::wstring& dir) {
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*.dxbc").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return names;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) names.emplace_back(fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(names.begin(), names.end());
    return names;
}

static std::wstring added_dxbc(const std::wstring& dir, const std::vector<std::wstring>& before) {
    for (const auto& name : list_dxbc(dir))
        if (!std::binary_search(before.begin(), before.end(), name)) return dir + L"\\" + name;
    return L"";
}

static bool save_text(const std::wstring& path, const std::wstring& text) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    const DWORD want = DWORD(text.size() * sizeof(wchar_t));
    const BOOL ok = WriteFile(f, text.data(), want, &n, nullptr) && n == want;
    CloseHandle(f);
    return ok;
}

static std::wstring load_text(const std::wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return L"";
    const DWORD sz = GetFileSize(f, nullptr);
    std::wstring out(sz / sizeof(wchar_t), L'\0');
    DWORD got = 0;
    if (sz) ReadFile(f, out.data(), sz, &got, nullptr);
    CloseHandle(f);
    return out;
}

static bool flip_last_byte(const std::wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    const DWORD sz = GetFileSize(f, nullptr);
    if (sz <= 16) return CloseHandle(f), false;
    BYTE b = 0;
    DWORD n = 0;
    SetFilePointer(f, LONG(sz - 1), nullptr, FILE_BEGIN);
    const BOOL r = ReadFile(f, &b, 1, &n, nullptr) && n == 1;
    b ^= 0xFF;
    SetFilePointer(f, LONG(sz - 1), nullptr, FILE_BEGIN);
    const BOOL w = r && WriteFile(f, &b, 1, &n, nullptr) && n == 1;
    CloseHandle(f);
    return w;
}

static void remove_tree(const std::wstring& dir) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            const std::wstring p = dir + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) remove_tree(p);
            else DeleteFileW(p.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

static std::wstring env_of(const wchar_t* name) {
    wchar_t buf[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(name, buf, MAX_PATH);
    return (n > 0 && n < MAX_PATH) ? std::wstring(buf, n) : std::wstring();
}

static int child_cold(bool quiet = false) {
    if (!start_gl()) return 1;
    const std::wstring root = env_of(L"LOCALAPPDATA"), dir = shaders_dir(root);

    const GLuint bad = glCreateShader(GL_FRAGMENT_SHADER);
    const char* bad_src = "#version 330\nvoid main() { missing_name = 1; }\n";
    glShaderSource(bad, 1, &bad_src, nullptr);
    glCompileShader(bad);
    GLint ok = 1, len = 0;
    glGetShaderiv(bad, GL_COMPILE_STATUS, &ok);
    glGetShaderiv(bad, GL_INFO_LOG_LENGTH, &len);
    glDeleteShader(bad);
    if (!quiet) printf("invalid rejected: %d\n", !ok && len > 1);

    program(kAll, kBlue);
    auto before = list_dxbc(dir);
    program(kAll, kRed);
    const std::wstring red_file = added_dxbc(dir, before);
    glClear(GL_COLOR_BUFFER_BIT), glDrawArrays(GL_TRIANGLES, 0, 3);
    if (!quiet) look("cold red");

    before = list_dxbc(dir);
    program(kAll, kGreen);
    const std::wstring green_file = added_dxbc(dir, before);
    if (red_file.empty() || green_file.empty() || red_file == green_file) return printf("missing red/green dxbc\n"), 1;
    if (!save_text(root + L"\\red.path", red_file) || !save_text(root + L"\\green.path", green_file)) return 1;

    const GLuint tex = make_tex();
    const GLuint gp = program(kAll, kGradient);
    glUniform1i(glGetUniformLocation(gp, "t"), 0);
    glUniform1i(glGetUniformLocation(gp, "steps"), 1);
    glBindTexture(GL_TEXTURE_2D, tex);
    glClear(GL_COLOR_BUFFER_BIT), glDrawArrays(GL_TRIANGLES, 0, 3);
    if (!quiet) look("cold gradient");

    struct DiskHeader { uint32_t magic; uint8_t status, pad[3]; uint32_t size, fnv32; };
    int good = 0, negative = 0, other = 0;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            const std::wstring p = dir + L"\\" + fd.cFileName;
            HANDLE f = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            DiskHeader hdr{};
            DWORD got = 0;
            const DWORD total = f != INVALID_HANDLE_VALUE ? GetFileSize(f, nullptr) : 0;
            if (f != INVALID_HANDLE_VALUE) ReadFile(f, &hdr, sizeof hdr, &got, nullptr), CloseHandle(f);
            if (got == sizeof hdr && hdr.magic == 0x31434750u && hdr.size > 0 && total == sizeof hdr + hdr.size) {
                if (hdr.status == 1) ++good;
                else if (hdr.status == 2) ++negative;
                else ++other;
            } else ++other;
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    if (!quiet) printf("cached on disk: %d, negative: %d\n", good >= 10 && other == 0, negative);
    return (good >= 10 && negative == 1 && other == 0) ? 0 : 1;
}

static int child_warm() {
    if (!start_gl()) return 1;
    program(kAll, kRed);
    glClear(GL_COLOR_BUFFER_BIT), glDrawArrays(GL_TRIANGLES, 0, 3);
    look("warm disk hit");

    const GLuint tex = make_tex();
    const GLuint gp = program(kAll, kGradient);
    glUniform1i(glGetUniformLocation(gp, "t"), 0);
    glUniform1i(glGetUniformLocation(gp, "steps"), 1);
    glBindTexture(GL_TEXTURE_2D, tex);
    glClear(GL_COLOR_BUFFER_BIT), glDrawArrays(GL_TRIANGLES, 0, 3);
    look("warm gradient");
    return 0;
}

static int child_draw(const char* label, bool check_empty) {
    if (!start_gl()) return 1;
    program(kAll, kRed);
    glClear(GL_COLOR_BUFFER_BIT), glDrawArrays(GL_TRIANGLES, 0, 3);
    if (label) look(label);
    else if (pixel() != 0xff0000ffu) return printf("unexpected pixel: %08x\n", pixel()), 1;
    if (check_empty) {
        const auto files = list_dxbc(shaders_dir(env_of(L"LOCALAPPDATA")));
        printf("cache off writes none: %d\n", files.empty());
        return files.empty() ? 0 : 1;
    }
    return 0;
}

static bool run_child(const wchar_t* self, const wchar_t* mode) {
    wchar_t line[MAX_PATH * 2];
    swprintf(line, sizeof line / sizeof *line, L"\"%ls\" %ls", self, mode);
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, line, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi))
        return printf("no child (%ls): %lu\n", mode, GetLastError()), false;
    WaitForSingleObject(pi.hProcess, 30000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread), CloseHandle(pi.hProcess);
    return code == 0;
}

static std::wstring wide_arg(const char* s) {
    wchar_t buf[MAX_PATH] = {};
    MultiByteToWideChar(CP_UTF8, 0, s, -1, buf, MAX_PATH);
    return buf;
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc == 2) {
        if (!strcmp(argv[1], "--cold")) return child_cold();
        if (!strcmp(argv[1], "--warm")) return child_warm();
        if (!strcmp(argv[1], "--corrupt")) return child_draw("corrupt repaired", false);
        if (!strcmp(argv[1], "--off-existing")) return child_draw("cache off ignores disk", false);
        if (!strcmp(argv[1], "--off-empty")) return child_draw(nullptr, true);
    }
    // Cross-bitness verification helper: `--seed <dir>` seeds & swaps green over red; `--hit <dir>` verifies disk hit.
    if (argc == 3 && (!strcmp(argv[1], "--seed") || !strcmp(argv[1], "--hit"))) {
        const std::wstring dir = wide_arg(argv[2]);
        CreateDirectoryW(dir.c_str(), nullptr);
        SetEnvironmentVariableW(L"LOCALAPPDATA", dir.c_str());
        SetEnvironmentVariableW(L"POCKETNT_NO_SHADER_CACHE", nullptr);
        if (!strcmp(argv[1], "--hit")) return child_warm();
        if (child_cold(true) != 0) return 1;
        const std::wstring red_file = load_text(dir + L"\\red.path"), green_file = load_text(dir + L"\\green.path");
        return CopyFileW(green_file.c_str(), red_file.c_str(), FALSE) ? 0 : 1;
    }

    wchar_t self[MAX_PATH] = {}, tmp[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    GetTempPathW(MAX_PATH, tmp);
    wchar_t cdir[MAX_PATH], edir[MAX_PATH];
    swprintf(cdir, MAX_PATH, L"%lspnt_glc_%lu", tmp, GetCurrentProcessId());
    swprintf(edir, MAX_PATH, L"%lspnt_gle_%lu", tmp, GetCurrentProcessId());
    const std::wstring cache_dir = cdir, empty_dir = edir;
    remove_tree(cache_dir), remove_tree(empty_dir);
    CreateDirectoryW(cache_dir.c_str(), nullptr), CreateDirectoryW(empty_dir.c_str(), nullptr);

    SetEnvironmentVariableW(L"LOCALAPPDATA", cache_dir.c_str());
    SetEnvironmentVariableW(L"POCKETNT_NO_SHADER_CACHE", nullptr);
    bool ok = run_child(self, L"--cold");

    const std::wstring red_file = load_text(cache_dir + L"\\red.path"), green_file = load_text(cache_dir + L"\\green.path");
    ok = ok && !red_file.empty() && !green_file.empty() && CopyFileW(green_file.c_str(), red_file.c_str(), FALSE);
    ok = ok && run_child(self, L"--warm");
    ok = ok && flip_last_byte(red_file) && run_child(self, L"--corrupt");

    ok = ok && CopyFileW(green_file.c_str(), red_file.c_str(), FALSE);
    SetEnvironmentVariableW(L"POCKETNT_NO_SHADER_CACHE", L"1");
    ok = ok && run_child(self, L"--off-existing");
    SetEnvironmentVariableW(L"LOCALAPPDATA", empty_dir.c_str());
    ok = ok && run_child(self, L"--off-empty");

    remove_tree(cache_dir), remove_tree(empty_dir);
    printf("done: %d\n", ok ? 0 : 1);
    return ok ? 0 : 1;
}
