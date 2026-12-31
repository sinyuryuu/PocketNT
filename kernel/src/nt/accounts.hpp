#pragma once
// The user's account (accounts.cpp).
#include <string>

namespace pn {

// Before lsass.exe runs: its databases are put in order, if there are any.
void prepare_accounts(const std::u16string& image);
// Whether this process is an lsass.exe that makes them. It ends when it is done, and the host starts another.
bool making_accounts();
void accounts_event(const std::u16string& name);  // an event was set
// Waits until the user is logged on.
void wait_for_logon();

// The service that knows the sessions has heard that the user is logged on (stand_in_connect in alpc.cpp).
void user_announced();
bool user_is_announced();

}  // namespace pn
