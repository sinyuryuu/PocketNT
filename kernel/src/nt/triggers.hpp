#pragma once
#include "../nt.hpp"

namespace pn {

// Services that start because of an event (nt/triggers.cpp).
// What a provider of events hands in to register, and gets back. True if services start by its events: it is told that they are wanted.
bool provider_of_triggers(u64 registration);
// An event of that provider.
void trigger_services(u64 fields, u32 size);
// The endpoint mapper finds no such key: true if it is one of its list that is to be there, and now is.
bool missing_trigger(const std::u16string& path);
// A service has a new value of this name: it may be disabled now, or no longer.
void service_set(struct RegNode& service, const std::u16string& name);

}  // namespace pn
