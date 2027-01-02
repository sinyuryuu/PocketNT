#pragma once

// Files of the computer outside that its user drags over Windows: "pntshell.exe carry NUMBER LIST" drags the same ones here, with the same
// pointer. LIST is a file with their paths, in UTF-16 and one on each line. Once it is gone, they were taken elsewhere.
namespace carry {
int run(int number, const wchar_t *list);
}
