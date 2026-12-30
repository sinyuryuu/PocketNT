#pragma once
#include "../nt.hpp"

namespace pn {

// Services that start because of an event (nt/triggers.cpp).
// What a provider of events hands in to register, and gets back. True if services start by its events: it is told that they are wanted.
bool provider_of_triggers(u64 registration);
// An event of that provider.
void trigger_services(u64 fields, u32 size);

}  // namespace pn
