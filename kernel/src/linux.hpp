#pragma once
// What an ordinary Linux does in another way than Android. The kernel is one and the same program on both; it asks
// here where it is. On Android nothing of this is used.
#include <ctime>
#include <string>
#include <vector>

#include "nt.hpp"

namespace pn {

bool on_linux();  // not on Android

// Whether programs can run here. Ends with a message that says what is missing if not. For the first process only.
void linux_check(const std::string& root);
// Lets the other processes of the session read and write this one's memory, where Linux keeps that to parents (Yama).
void linux_allow_peers();

// Windows' code reads the processor's cycle counter and its neighbours (PMCCNTR_EL0, ...). Processors report a fault then,
// and trap.cpp answers it. Some virtual machines have no answer to the instruction and end as a whole. So the kernel's copies
// of images get another one in its place, which is illegal everywhere: this changes `bytes` of code.
void linux_replace_counters(u8* code, u64 bytes);
// The instruction that stands behind such a one; any other is given back as it is.
u32 linux_counter(u32 instruction);
// For tests: a read by code that was not changed is to end the program, as it would end such a machine (POCKETNT_NO_COUNTER=1).
bool linux_no_counter();

// The time zone: its name ("Europe/Berlin"; empty if there is none), and what it adds to UTC, in seconds.
std::string linux_zone();
i32 linux_seconds_east(time_t t);

// Has the computer's name servers answer a DNS packet. There is always a reply, if only that none of them could be reached.
std::string linux_ask_dns(const std::string& packet);

// The file with all certificate authorities the computer trusts, as PEM.
std::string linux_authorities();

}  // namespace pn
