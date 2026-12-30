#pragma once
#include <stdbool.h>

#include "machine.h"

extern struct machine g_machine;
extern void (*g_failed)(const char* text);  // is told why, before fail() ends this program

uint64_t now(void);    // microseconds since 1970
uint64_t awake(void);  // while the Mac was awake
bool write_all(int fd, const void* p, size_t n);
bool read_all(int fd, void* p, size_t n);

void find_machine(const char* home, const char* disk);
int stop_machine(void);
enum { WINDOWS, PLAIN, ALONE };  // struct pnt_run.plain
// The connection to it once it is about to start. `terminal`: which of 0, 1 and 2 are the terminal; NULL: none.
int start_program(int count, char** arguments, int how, const bool* terminal, struct pnt_size window);
