// Queries for devices: what DevGetObjects and its kin (devquery.h) ask \Device\DeviceApi\Dev\Query for cfgmgr32.dll. pnputil lists with them.
//
// The first request says what is looked for. The answer to it says how large the next answer is, and so does each after it. They bring
// an object each (DEV_OBJECT), and after the last that this was all. Both sides are NDR behind the header of a pickled type.
#include <algorithm>
#include <cstring>
#include <deque>

#include "../log.hpp"
#include "devices.hpp"

namespace pn {

namespace {

constexpr u32 kAsk = 0x470000, kNext = 0x470004;
constexpr u32 kAllProperties = 2;                     // of DEV_QUERY_FLAGS
constexpr u32 kDevices = 3, kInstallerClasses = 7;    // of DEV_OBJECT_TYPE
constexpr u32 kState = 0, kAdd = 1, kEnumerated = 1;  // of DEV_QUERY_RESULT_ACTION, the last one of DEV_QUERY_STATE

struct Term {  // DEVPROP_FILTER_EXPRESSION
    u32 op;
    PropertyKey key;
    u32 type;
    std::vector<u8> value;
};
struct Query {
    std::deque<std::vector<u32>> answers;  // those not given yet
};

class Reader {
public:
    Reader(u64 at, u32 len) : at_(gp<u8>(at)), left_(len) {}
    u32 word() {
        u32 v = 0;
        if (left_ < 4) return left_ = 0;
        std::memcpy(&v, at_, 4);
        at_ += 4, left_ -= 4;
        return v;
    }
    Guid guid() { return {word(), word(), word(), word()}; }
    std::vector<u8> bytes(u32 n) {
        n = std::min(n, left_);
        std::vector<u8> v(at_, at_ + n);
        n = std::min((n + 3) & ~3u, left_);
        at_ += n, left_ -= n;
        return v;
    }
    std::u16string chars(u32 n) {
        const std::vector<u8> v = bytes(n < 0x8000 ? n * 2 : 0);
        return {reinterpret_cast<const char16_t*>(v.data()), v.size() / 2};
    }
    std::u16string text() {
        word(), word();  // the room, where it begins
        return chars(word());
    }

private:
    const u8* at_;
    u32 left_;
};

class Writer {
public:
    Writer(std::initializer_list<u32> w) : words(w) {}
    void put(std::initializer_list<u32> w) { words.insert(words.end(), w); }
    u32 pointer() { return ref_ += 4; }
    void bytes(const void* p, size_t n) {
        const size_t at = words.size();
        words.resize(at + (n + 3) / 4);
        std::memcpy(&words[at], p, n);
    }
    std::vector<u32> words;

private:
    u32 ref_ = 0x20000;
};

std::u16string text_of(const std::vector<u8>& data) { return {reinterpret_cast<const char16_t*>(data.data()), data.size() / 2}; }
// Whether one of the texts in a list, each with its end, is as wanted.
template <class F>
bool any_text(const std::u16string& all, const F& wanted) {
    for (size_t at = 0, end; (end = all.find(u'\0', at)) != all.npos && end > at; at = end + 1)
        if (wanted(all.substr(at, end - at))) return true;
    return false;
}

// ---- filters --------------------------------------------------------------------------------

bool matches(u32 how, const std::u16string& s, const std::u16string& wanted) {
    switch (how) {
        case 2: return s == wanted;
        case 9: return s.starts_with(wanted);
        case 10: return s.ends_with(wanted);
        case 11: return s.find(wanted) != s.npos;
    }
    return false;
}

// DEVPROP_OPERATOR: how to compare, from bit 12 the same for the parts of a list, 0x10000 not, 0x20000 whatever the case
bool holds(const Term& t, const DeviceProperty& p) {
    const u32 how = t.op & 0xFFF, in_list = t.op >> 12 & 0xF;
    bool yes = false;
    if (how == 1) {
        yes = nt_success(p.status);
    } else if (!nt_success(p.status)) {  // nothing to compare with
    } else if (in_list ? p.type == kStrings : p.type == kString || p.type == kIndirect) {
        std::u16string all = text_of(p.data), wanted = text_of(t.value);
        if (t.op & 0x20000) all = upcase(all), wanted = upcase(wanted);
        wanted.resize(std::min(wanted.size(), wanted.find(u'\0')));
        constexpr u32 kHow[] = {0, 2, 9, 10, 11};
        yes = any_text(all, [&](const std::u16string& one) { return matches(!in_list ? how : in_list < std::size(kHow) ? kHow[in_list] : 0, one, wanted); });
    } else if (how == 2) {
        yes = p.type == t.type && p.data == t.value;
    } else if (p.type == kUint32 && t.type == kUint32 && p.data.size() == 4 && t.value.size() == 4) {
        u32 a, b;
        std::memcpy(&a, p.data.data(), 4), std::memcpy(&b, t.value.data(), 4);
        yes = how == 3 ? a > b : how == 4 ? a < b : how == 5 ? a >= b : how == 6 ? a <= b : how == 7 ? (a & b) != 0 : how == 8 && (a | b) != 0;
    }
    return yes != ((t.op & 0x10000) != 0);
}

// A clause begins with an odd number in bits 20 to 27 and ends with the next: 1 all hold, 3 any, 5 not. Without one: all.
template <class F>
bool passes(const std::vector<Term>& terms, const F& property) {
    struct Clause {
        u32 kind;
        bool all = true, any = false;
        void add(bool yes) { all &= yes, any |= yes; }
    };
    std::vector<Clause> open{{1}};
    auto close = [&] {
        const Clause c = open.back();
        open.pop_back();
        open.back().add(c.kind == 3 ? c.any : c.kind == 5 ? !c.all : c.all);
    };
    for (const Term& t : terms) {
        const u32 logical = t.op >> 20 & 0xFF;
        if (logical % 2) open.push_back({logical});
        else if (!logical) open.back().add(holds(t, property(t.key)));
        else if (open.size() > 1) close();
        else break;
    }
    while (open.size() > 1) close();
    return open.back().all;
}

// ---- answers --------------------------------------------------------------------------------

std::vector<u32> object(u32 type, const std::u16string& name, const std::vector<PropertyKey>& keys, const std::vector<DeviceProperty>& values) {
    Writer w{0x20000, kAdd, kAdd, type};
    const u32 n = static_cast<u32>(keys.size()), chars = static_cast<u32>(name.size()) + 1;
    w.put({w.pointer(), n, n ? w.pointer() : 0, chars, 0, chars});
    w.bytes(name.c_str(), chars * 2);
    if (n) w.put({n});
    for (u32 i = 0; i < n; ++i) {
        const u32 size = static_cast<u32>(values[i].data.size());
        w.bytes(&keys[i], sizeof keys[i]);
        w.put({0, 0, values[i].type, size, size ? w.pointer() : 0});  // DEVPROP_STORE_SYSTEM, no locale
    }
    for (const DeviceProperty& v : values)
        if (const u32 size = static_cast<u32>(v.data.size())) w.put({size}), w.bytes(v.data.data(), size);
    return w.words;
}

std::shared_ptr<Query> ask(u64 in, u32 len) {
    Reader r(in, len);
    for (int i = 0; i < 4 + 5; ++i) r.word();  // the header; how many this is, whose
    const u32 type = r.word();
    // 0 all there are, 1 the one of this name, 2 those of a list
    const u32 scope = r.word();
    r.word();
    const u32 chars = scope == 2 ? r.word() : 0;
    const bool names = r.word();
    const u32 flags = r.word();
    r.word();
    const bool locales = r.word();
    std::vector<PropertyKey> keys(std::min(r.word(), len / 28));
    r.word();
    std::vector<Term> terms(std::min(r.word(), len / 44));
    r.word(), r.word(), r.word();
    // What was pointed to follows, in that order.
    std::u16string wanted;
    if (names && scope == 2) r.word(), wanted = upcase(r.chars(chars));
    else if (names) wanted = upcase(r.text());
    if (locales) r.chars(r.word());
    auto key = [&](PropertyKey& k) {  // DEVPROPCOMPKEY: whether a locale follows
        k = {r.guid(), r.word()};
        r.word();  // the store
        return r.word() != 0;
    };
    if (!keys.empty()) r.word();
    std::vector<bool> named;
    for (PropertyKey& k : keys) named.push_back(key(k));
    for (bool n : named)
        if (n) r.text();
    if (!terms.empty()) r.word();
    std::vector<std::pair<bool, bool>> more;
    for (Term& t : terms) {
        t.op = r.word();
        const bool locale = key(t.key);
        t.type = r.word();
        r.word();  // the size again
        more.push_back({locale, r.word() != 0});
    }
    for (size_t i = 0; i < terms.size(); ++i) {
        if (more[i].first) r.text();
        if (more[i].second) terms[i].value = r.bytes(r.word());
    }

    auto q = std::make_shared<Query>();
    if (type == kDevices || type == kInstallerClasses) {
        const Listed what = type == kDevices ? Listed::Device : Listed::Class;
        for (const std::u16string& name : all_listed(what)) {
            if (scope && !any_text(wanted, [n = upcase(name)](const std::u16string& one) { return one == n; })) continue;
            if (!passes(terms, [&](const PropertyKey& k) { return property_of(what, name, k); })) continue;
            const std::vector<PropertyKey> given = flags & kAllProperties ? properties_of(what, name) : keys;
            std::vector<DeviceProperty> values;
            for (const PropertyKey& k : given) values.push_back(property_of(what, name, k));
            q->answers.push_back(object(type, name, given, values));
        }
    }
    q->answers.push_back({0x20000, kState, kState, kEnumerated});
    return q;
}

}  // namespace

NTSTATUS devquery_ioctl(std::shared_ptr<void>& state, u32 code, u64 in, u32 in_len, u64 out, u32 out_len, u64& info) {
    if (code == kAsk) state = ask(in, in_len);
    auto* q = static_cast<Query*>(state.get());
    if (!q || (code != kAsk && code != kNext)) {
        PN_INFO("[devices] query 0x%x not supported", code);
        return st::INVALID_DEVICE_REQUEST;
    }
    constexpr u32 kHead = 8;  // words: what to ask next and how large that is, 0, 0; the header, the length, 0
    auto size = [](const std::vector<u32>& body) { return static_cast<u32>((kHead + ((body.size() + 1) & ~size_t{1})) * 4); };
    std::vector<u32> answer;
    if (code == kAsk) {
        answer = {kNext, size(q->answers.front())};
    } else {
        if (q->answers.empty()) return st::PENDING;  // for news of them, which there is none of
        const std::vector<u32>& body = q->answers.front();
        answer = {kNext, q->answers.size() > 1 ? size(q->answers[1]) : 0x400, 0, 0, 0x81001, 0xCCCCCCCC, size(body) - kHead * 4, 0};
        answer.insert(answer.end(), body.begin(), body.end());
        answer.resize(size(body) / 4);
    }
    if (out_len < answer.size() * 4) return st::BUFFER_TOO_SMALL;
    std::memcpy(gp<void>(out), answer.data(), info = answer.size() * 4);
    if (code == kNext) q->answers.pop_front();
    return st::SUCCESS;
}

}  // namespace pn
