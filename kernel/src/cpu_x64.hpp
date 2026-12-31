// What an x64 processor is, and reading its instructions.
#pragma once
#ifdef __x86_64__
#include <ucontext.h>

#include <string>

#include "nt.hpp"

namespace pn {

struct ProcessorX64 {
    char vendor[13] = {};
    std::string name;
    u32 signature = 0;  // CPUID 1: eax
    u32 family = 0, model = 0, stepping = 0;
    u32 ecx1 = 0, edx1 = 0, ebx7 = 0, ecx7 = 0, edx7 = 0, ecx81 = 0, edx81 = 0;
    // The registers beyond SSE's that a signal's context has: XCR0's bits of them, without those that a program has to ask Linux for.
    u64 xstate = 0;
    u32 xstate_size = 64;            // of them, with their header, from byte 512 of an XSAVE area on
    u32 at[64] = {}, bytes[64] = {};  // where each is in an XSAVE area
};
const ProcessorX64& cpu_x64();

// KUSER_SHARED_DATA's part about the processor.
void setup_processor(u8* kusd);
bool can_write_fs();  // WRFSBASE and the like: the processor has them and Linux has turned them on

struct Instruction {
    u32 length = 0;
    u32 size = 0;           // of its operands
    bool memory = false;    // it has one in memory, or is one of the string instructions
    bool vex = false;
    bool high_byte = false;
    int to_register = -1;   // what it loads, if that is an integer register
    int to_vector = -1;     // or a vector register
    u32 string = 0;         // 1: writes at rdi, 2: reads at rsi, 4: compares at rdi
    bool repeated = false;
};
// Whether it is one that can be passed over: what it reads is taken for zeros, what it writes is lost. Those that jump, divide or
// are atomic are not.
bool decode_x64(const u8* code, Instruction& out, bool x86 = false);  // x86: it is 32-bit code
bool privileged_x64(const u8* code);
bool divides_by_zero(ucontext_t* uc);  // of a DIV or IDIV that failed

}  // namespace pn
#endif
