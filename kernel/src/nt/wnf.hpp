#pragma once
#include "../nt.hpp"

namespace pn {

// States with a name that processes subscribe to (nt/wnf.cpp), for the kernel's own news.
u64 wnf_new_name(u32 lifetime, u32 scope);
void wnf_forget(u64 name);
NTSTATUS wnf_publish(u64 name, const u8* data, u32 size, const u32* stamp = nullptr);  // only if it was published `stamp` times

}  // namespace pn
