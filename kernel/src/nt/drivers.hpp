#pragma once
#include "../nt.hpp"

namespace pn {

// The driver store's database (nt/drivers.cpp). A request to the Plug and Play manager, and room for its answer, both there.
// False if it is about something else.
bool driver_database(u32 code, u64 in, u32 in_len, u64 out, u32 room);

}  // namespace pn
