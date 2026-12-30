#pragma once
#include "../nt.hpp"

namespace pn {

// States with a name that processes subscribe to (nt/wnf.cpp), for the kernel's own news.
u64 wnf_new_name(u32 lifetime, u32 scope);
void wnf_forget(u64 name);
NTSTATUS wnf_publish(u64 name, const u8* data, u32 size, const u32* stamp = nullptr);  // only if it was published `stamp` times

// States that every process knows by a number of 21 bits. The upper half of the name is 0, as 32-bit programs get only the lower one
// from NtPowerInformation.
u64 wnf_name(u32 number);
void wnf_set(u64 name, const void* data, u32 size);  // publishes it if the state does not hold that already

}  // namespace pn
