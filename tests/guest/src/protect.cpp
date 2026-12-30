// Data is protected as the first thing in a session, when lsass is only starting, and comes back as it was.
#include <windows.h>
#include <dpapi.h>

#include <cstdio>
#include <cstring>

int main() {
    char text[] = "a secret";
    DATA_BLOB in{sizeof text, reinterpret_cast<BYTE*>(text)}, kept{}, out{};
    SetLastError(0);
    const BOOL a = CryptProtectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &kept);
    printf("protected: %d, error %lu\n", a, a ? 0 : GetLastError());
    const BOOL b = CryptUnprotectData(&kept, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out);
    printf("back: %d, the same: %d\n", b, out.cbData == sizeof text && !memcmp(out.pbData, text, sizeof text));
}
