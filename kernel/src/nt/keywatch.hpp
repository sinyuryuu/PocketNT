#pragma once
// NtNotifyChangeKey: hearing of what changes in the registry (keywatch.cpp).
#include <memory>
#include <string>
#include <vector>

#include "../syscall.hpp"

namespace pn {

struct KeyWatch;  // what a key's handle keeps from its first request on
void end_key_watch(KeyWatch& w);  // the handle is closed

struct KeyRequest {
    u64 event, apc, context, iosb;
    u32 filter;
    bool tree, async;
};
// `paths`: the key's, and that of the second key of NtNotifyChangeMultipleKeys if there is one.
NTSTATUS watch_keys(Call& c, std::shared_ptr<KeyWatch>& at, std::vector<std::u16string> paths, const KeyRequest& r);

}  // namespace pn
