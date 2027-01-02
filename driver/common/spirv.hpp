// A shader in other words, for a driver whose compiler gives up on it.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <initializer_list>
#include <map>
#include <mutex>
#include <vector>

namespace spirv {

using Code = std::vector<uint32_t>;

// Numbers without a sign are compared as ones with a sign, after their highest bit is turned over: the result is the same. PowerVR's
// compiler (Pixel 10 Pro) fails with VK_ERROR_UNKNOWN when a loop's end is moved by a loop within it that can be left early, such as
//   for (uint e = hi; e > s; e--) while (s < e) { if (full(s)) break; s++; }
// and takes it in this form. Empty: there is nothing to change.
inline Code other_comparisons(const uint32_t* p, size_t n) {
    enum : uint32_t { Name = 5, MemberName = 6, String = 7, Line = 8, TypeInt = 21, Constant = 43, Function = 54, Decorate = 71, GroupMemberDecorate = 75,
                      UGreaterThan = 172, SGreaterThan = 173, ULessThanEqual = 178, SLessThanEqual = 179, BitwiseXor = 198 };
    if (n < 5 || p[0] != 0x07230203) return {};
    uint32_t next = p[3];
    std::map<uint32_t, uint32_t> highest;  // the constant 0x80000000 of each type of 32-bit numbers
    std::map<uint32_t, uint32_t> types;    // of the numbers of these types
    Code constants, out(p, p + 5);
    bool any = false, begun = false;
    auto put = [](Code& c, uint32_t op, std::initializer_list<uint32_t> words) {
        c.push_back(uint32_t(words.size() + 1) << 16 | op);
        c.insert(c.end(), words);
    };
    for (size_t i = 5; i < n;) {
        const uint32_t *at = p + i, words = *at >> 16, op = *at & 0xFFFF;
        if (!words || i + words > n) return {};
        i += words;
        if (op == TypeInt && words == 4 && at[2] == 32) {
            put(constants, Constant, {at[1], next, 0x80000000});
            highest[at[1]] = next++;
        } else if (words >= 3 && !(op >= Name && op <= Line) && !(op >= Decorate && op <= GroupMemberDecorate) && highest.count(at[1])) {
            types[at[2]] = at[1];
        }
        if (op == Function && !begun) {
            begun = true;
            out.insert(out.end(), constants.begin(), constants.end());
        }
        // 172, 174, 176 and 178 compare without a sign, and the number after each with one.
        if (op >= UGreaterThan && op <= ULessThanEqual && op % 2 == 0 && words == 5) {
            const auto a = types.find(at[3]), b = types.find(at[4]);
            if (a != types.end() && b != types.end()) {
                put(out, BitwiseXor, {a->second, next, at[3], highest[a->second]});
                put(out, BitwiseXor, {b->second, next + 1, at[4], highest[b->second]});
                put(out, op + 1, {at[1], at[2], next, next + 1});
                next += 2;
                any = true;
                continue;
            }
        }
        out.insert(out.end(), at, at + words);
    }
    if (!any) return {};
    out[3] = next;
    return out;
}

// How many words of an instruction, from its start, can be numbers of other values, and where literals are among them: {first, end}, with
// everything else a value's number. False: an instruction that is not known here.
inline bool literals(const uint32_t* at, uint32_t words, uint32_t& first, uint32_t& end) {
    const uint32_t op = *at & 0xFFFF;
    first = end = words;
    switch (op) {
        case 1:                                  // OpUndef
        case 77: case 78: case 80: case 83: case 84:  // taken from a vector, put into one, made of parts, copied, transposed
        case 65: case 66:                        // access chains
        case 86: case 100: case 103: case 104: case 106: case 107:  // of images and samplers
            return true;
        case 61: first = 4; return words <= 5;   // OpLoad: how the memory is used
        case 62: first = 3; return words <= 4;   // OpStore
        case 81: first = 4; return true;         // OpCompositeExtract
        case 82: case 79: first = 5; return true;  // OpCompositeInsert, OpVectorShuffle
        case 12: first = 4, end = 5; return true;  // OpExtInst: which one of the set
        case 87: case 88: case 91: case 92: case 95: case 98: first = 5, end = 6; return true;  // samples and fetches: what follows
        case 89: case 90: case 93: case 94: case 96: case 97: first = 6, end = 7; return true;  // and the same with a number before
    }
    return (op >= 109 && op <= 191 && op != 125) || (op >= 194 && op <= 205) || (op >= 207 && op <= 215);  // numbers, and derivatives
}

// The same for everything that a function can have in it.
inline bool any_literals(const uint32_t* at, uint32_t words, uint32_t& first, uint32_t& end) {
    const uint32_t op = *at & 0xFFFF;
    first = end = words;
    switch (op) {
        case 54: first = 3, end = 4; return true;   // OpFunction: how it is to be compiled
        case 55: case 56: case 57: case 248: case 249: case 252: case 253: case 254: case 255: case 4416: case 5380:  // parameters, calls, labels, ways out
        case 60: case 224: case 225: case 245: case 317:  // OpImageTexelPointer, barriers, OpPhi, OpNoLine
            return true;
        case 59: first = 3, end = 4; return true;   // OpVariable: where it is
        case 63: first = 3; return words <= 4;      // OpCopyMemory
        case 68: case 246: first = op == 68 ? 4 : 3; return true;  // OpArrayLength, OpLoopMerge
        case 247: first = 2; return true;           // OpSelectionMerge
        case 250: first = 4; return true;           // OpBranchConditional
        case 99: first = 4, end = 5; return true;   // OpImageWrite
        case 8: first = 2; return true;             // OpLine
    }
    return (op >= 227 && op <= 242) || literals(at, words, first, end);  // and what is done in one go with others
}

// The number of the value that an instruction of a function makes, 0: it makes none.
inline uint32_t made_by(const uint32_t* at) {
    const uint32_t op = *at & 0xFFFF, words = *at >> 16;
    if (op == 248) return at[1];  // OpLabel
    const bool none = op == 8 || op == 62 || op == 63 || op == 99 || op == 224 || op == 225 || op == 228 || (op >= 246 && op <= 255);
    return words > 2 && !none ? at[2] : 0;
}

// Functions that are given a texture or a sampler get one of their own for each that they are given, and name it themselves. Mali's compiler
// (Pixel 6) ends the process for some functions that read a texture they were given. Empty: there is nothing to change.
inline Code own_textures(const uint32_t* p, size_t n) {
    enum : uint32_t { Name = 5, MemberName = 6, TypePointer = 32, TypeFunction = 33, Function = 54, FunctionParameter = 55, FunctionEnd = 56, FunctionCall = 57,
                      Variable = 59, Decorate = 71, Switch = 251 };
    struct Body {
        std::vector<const uint32_t*> code;
        std::vector<uint32_t> parameters, given_textures;  // the second: 1 for each that is one
    };
    if (n < 5 || p[0] != 0x07230203) return {};
    std::map<uint32_t, Body> bodies;
    std::map<uint32_t, bool> texture_pointers, textures;
    std::map<uint32_t, std::vector<const uint32_t*>> said;
    std::map<std::vector<uint32_t>, uint32_t> function_types;  // what a function returns and takes
    std::map<uint32_t, std::vector<uint32_t>> takes;
    std::vector<uint32_t> order;
    Body* in = nullptr;
    size_t decorated = 0, begun = 0;
    bool any = false;
    for (size_t i = 5; i < n;) {
        const uint32_t *at = p + i, words = *at >> 16, op = *at & 0xFFFF;
        if (!words || i + words > n) return {};
        if (op == Decorate) said[at[1]].push_back(at);
        if (op == TypePointer && at[2] == 0) texture_pointers[at[1]] = true;  // UniformConstant
        if (op == Variable && at[3] == 0 && !in) textures[at[2]] = true;
        if (op == TypeFunction) {
            std::vector<uint32_t> t(at + 2, at + words);
            function_types[t] = at[1];
            takes[at[1]] = t;
        }
        if (op >= 19 && op <= 39 && !decorated) decorated = i;  // the first type comes after the last decoration
        if (op == Function) {
            if (!begun) begun = i;
            order.push_back(at[2]);
            in = &bodies[at[2]];
        }
        if (in) in->code.push_back(at);
        if (in && op == FunctionParameter) {
            const bool t = texture_pointers.count(at[1]);
            in->parameters.push_back(at[2]);
            in->given_textures.push_back(t);
            any |= t;
        }
        if (op == FunctionEnd) in = nullptr;
        i += words;
    }
    if (!any || !begun || !decorated) return {};

    uint32_t next = p[3];
    Code decorations, types, functions;
    bool failed = false;
    struct Own { uint32_t of, number; std::vector<uint32_t> textures; };  // 0 for a parameter that stays
    std::vector<Own> wanted;
    std::map<std::vector<uint32_t>, uint32_t> made;  // the function and its textures: its number
    for (uint32_t f : order) {
        bool stays = true;
        for (uint32_t t : bodies[f].given_textures) stays &= !t;
        if (stays) wanted.push_back({f, f, std::vector<uint32_t>(bodies[f].parameters.size())});
    }
    for (size_t w = 0; w < wanted.size() && !failed; ++w) {
        const Own own = wanted[w];
        const Body& b = bodies[own.of];
        const bool other = own.number != own.of;
        std::map<uint32_t, uint32_t> names;
        for (size_t i = 0; i < own.textures.size(); ++i)
            if (own.textures[i]) names[b.parameters[i]] = own.textures[i];
        // Every value of one that is written once more has a number of its own, and the same is said of it.
        for (const uint32_t* c : b.code) {
            const uint32_t op = *c & 0xFFFF, words = *c >> 16;
            uint32_t first, end;
            if (!any_literals(c, words, first, end) && op != Switch) return {};
            if (!other || op == Function) continue;
            const uint32_t value = made_by(c);
            if (!value || names.count(value)) continue;
            for (const uint32_t* d : said[value]) {
                decorations.insert(decorations.end(), d, d + (*d >> 16));
                decorations[decorations.size() - (*d >> 16) + 1] = next;
            }
            names[value] = next++;
        }
        auto named = [&](uint32_t v) {
            const auto it = names.find(v);
            return it == names.end() ? v : it->second;
        };
        size_t parameter = 0;
        for (const uint32_t* c : b.code) {
            const uint32_t op = *c & 0xFFFF, words = *c >> 16;
            if (op == FunctionParameter && own.textures[parameter++]) continue;
            const size_t start = functions.size();
            functions.insert(functions.end(), c, c + words);
            uint32_t first = words, end = words;
            if (op == Switch) {  // numbers and labels in turn
                if (words % 2 == 0) return {};  // numbers of 64 bits
                functions[start + 1] = named(c[1]), functions[start + 2] = named(c[2]);
                for (uint32_t i = 4; i < words; i += 2) functions[start + i] = named(c[i]);
                continue;
            }
            any_literals(c, words, first, end);
            for (uint32_t i = 1; i < words; ++i)
                if (i < first || i >= end) functions[start + i] = named(c[i]);
            if (op == Function && other) {
                const auto& t = takes[c[4]];
                std::vector<uint32_t> less{t[0]};
                for (size_t i = 1; i < t.size(); ++i)
                    if (!own.textures[i - 1]) less.push_back(t[i]);
                uint32_t& type = function_types[less];
                if (!type) {
                    type = next++;
                    types.push_back(uint32_t(less.size() + 2) << 16 | TypeFunction);
                    types.push_back(type);
                    types.insert(types.end(), less.begin(), less.end());
                }
                functions[start + 2] = own.number;
                functions[start + 4] = type;
            }
            if (op == FunctionCall) {
                const Body& called = bodies[c[3]];
                std::vector<uint32_t> key{c[3]}, given(words - 4), kept;
                if (given.size() != called.parameters.size()) return {};
                bool needs = false;
                for (size_t i = 0; i < given.size(); ++i) {
                    const uint32_t v = named(c[4 + i]);
                    if (!called.given_textures[i]) {
                        kept.push_back(v);
                        continue;
                    }
                    if (!textures.count(v)) return {};  // one of several, chosen as it runs
                    given[i] = v;
                    needs = true;
                }
                if (!needs) continue;
                key.insert(key.end(), given.begin(), given.end());
                uint32_t& number = made[key];
                if (!number) {
                    if (wanted.size() > 1000) return {};
                    number = next++;
                    wanted.push_back({c[3], number, given});
                }
                functions.resize(start + 4);
                functions[start] = uint32_t(kept.size() + 4) << 16 | FunctionCall;
                functions[start + 3] = number;
                functions.insert(functions.end(), kept.begin(), kept.end());
            }
        }
        if (functions.size() > (1u << 21)) return {};
    }
    // The ones that took a texture are gone, and what was said about their values with them.
    std::map<uint32_t, bool> gone;
    for (auto& [f, b] : bodies) {
        bool stays = true;
        for (uint32_t t : b.given_textures) stays &= !t;
        for (const uint32_t* c : b.code)
            if (!stays) gone[made_by(c)] = true;
    }
    Code out(p, p + 5);
    for (size_t i = 5; i < begun;) {
        const uint32_t words = p[i] >> 16, op = p[i] & 0xFFFF;
        if (i == decorated) out.insert(out.end(), decorations.begin(), decorations.end());
        const bool about = op == Name || op == MemberName || (op == Decorate && gone.count(p[i + 1]));
        if (!about) out.insert(out.end(), p + i, p + i + words);
        i += words;
    }
    out.insert(out.end(), types.begin(), types.end());
    out.insert(out.end(), functions.begin(), functions.end());
    out[3] = next;
    return out;
}

// Functions that go straight from their start to their end are put where they are called. PowerVR's compiler fails as above when such a one
// is called from several cases of a switch and every case returns. Empty: there is nothing to change.
inline Code inlined(const uint32_t* p, size_t n) {
    enum : uint32_t { Name = 5, MemberName = 6, Line = 8, EntryPoint = 15, ExecutionMode = 16, Function = 54, FunctionParameter = 55, FunctionEnd = 56, FunctionCall = 57,
                      Decorate = 71, MemberDecorate = 72, CopyObject = 83, Label = 248, Branch = 249, Return = 253, ReturnValue = 254, NoLine = 317, ExecutionModeId = 331, DecorateId = 332 };
    struct Body {
        std::vector<uint32_t> parameters;
        std::vector<const uint32_t*> code;
        uint32_t result = 0;  // the value it returns, 0: none
        bool straight = true, entry = false, ended = false;
    };
    if (n < 5 || p[0] != 0x07230203) return {};
    std::map<uint32_t, Body> bodies;
    std::map<uint32_t, std::vector<const uint32_t*>> said;  // the decorations of each value
    std::vector<uint32_t> entries;
    Body* in = nullptr;
    uint32_t next_label = 0;
    for (size_t i = 5; i < n;) {
        const uint32_t *at = p + i, words = *at >> 16, op = *at & 0xFFFF;
        if (!words || i + words > n) return {};
        i += words;
        if (op == EntryPoint && words >= 3) entries.push_back(at[2]);
        if (op == Decorate) said[at[1]].push_back(at);
        if (op == Function) {
            in = &bodies[at[2]];
            next_label = 0;
        } else if (op == FunctionEnd) {
            if (in && !in->ended) in->straight = false;
            in = nullptr;
        } else if (in) {
            uint32_t a, b;
            if (op == FunctionParameter) in->parameters.push_back(at[2]);
            else if (op == Label) in->straight &= !next_label || next_label == at[1];
            else if (op == Branch) next_label = at[1];
            else if (op == Return) in->ended = true;
            else if (op == ReturnValue) in->ended = true, in->result = at[1];
            else if (op == Line || op == NoLine) continue;
            else if (op == FunctionCall || literals(at, words, a, b)) in->code.push_back(at);
            else in->straight = false;
        }
    }
    for (uint32_t e : entries) bodies[e].straight = false;

    uint32_t next = p[3];
    Code out(p, p + 5), decorations;
    bool any = false, failed = false;
    using Names = std::map<uint32_t, uint32_t>;
    // Writes a call with what the function does. Its values have new numbers each time.
    auto call = [&](auto& self, const uint32_t* at, uint32_t type, uint32_t result, const std::vector<uint32_t>& given, int depth) -> void {
        const Body& b = bodies[at[3]];
        if (depth > 16 || out.size() > (1u << 20) || given.size() != b.parameters.size()) {
            failed = true;
            return;
        }
        Names names;
        for (size_t i = 0; i < given.size(); ++i) names[b.parameters[i]] = given[i];
        auto named = [&](uint32_t v) {
            const auto it = names.find(v);
            return it == names.end() ? v : it->second;
        };
        auto fresh = [&](uint32_t v) {
            for (const uint32_t* d : said[v]) {
                decorations.insert(decorations.end(), d, d + (*d >> 16));
                decorations[decorations.size() - (*d >> 16) + 1] = next;
            }
            return names[v] = next++;
        };
        for (const uint32_t* c : b.code) {
            const uint32_t words = *c >> 16, op = *c & 0xFFFF;
            if (op == FunctionCall && bodies[c[3]].straight) {
                std::vector<uint32_t> more;
                for (uint32_t i = 4; i < words; ++i) more.push_back(named(c[i]));
                self(self, c, c[1], fresh(c[2]), more, depth + 1);
                continue;
            }
            uint32_t first = words, end = words;
            if (op == FunctionCall) first = 3, end = 4;  // the function's number is nobody else's
            else literals(c, words, first, end);
            const bool stores = op == 62;
            const size_t start = out.size();
            out.insert(out.end(), c, c + words);
            for (uint32_t i = stores ? 1 : 3; i < words; ++i)
                if (i < first || i >= end) out[start + i] = named(c[i]);
            if (!stores) out[start + 2] = fresh(c[2]);
        }
        if (b.result) {
            const uint32_t copy[] = {4u << 16 | CopyObject, type, result, named(b.result)};
            out.insert(out.end(), copy, copy + 4);
        }
        any = true;
    };
    size_t decorated = 0;  // where decorations can be added
    bool gone = false;     // in a function that nobody calls any more
    for (size_t i = 5; i < n && !failed;) {
        const uint32_t *at = p + i, words = *at >> 16, op = *at & 0xFFFF;
        i += words;
        if (op == Name || op == MemberName || op == Line || op == NoLine) continue;  // they may name what is gone
        if (op == Function) gone = bodies[at[2]].straight;
        if (gone) {
            if (op == FunctionEnd) gone = false;
            continue;
        }
        if (op == FunctionCall && bodies[at[3]].straight) {
            call(call, at, at[1], at[2], std::vector<uint32_t>(at + 4, at + words), 0);
            continue;
        }
        out.insert(out.end(), at, at + words);
        if (op == Decorate || op == MemberDecorate || op == DecorateId || op == EntryPoint || op == ExecutionMode || op == ExecutionModeId) decorated = out.size();
    }
    if (!any || failed) return {};
    // What was said about values of functions that are gone is said about nobody.
    Code kept(out.begin(), out.begin() + 5);
    std::map<uint32_t, bool> dropped;
    for (auto& [f, b] : bodies) {
        if (!b.straight) continue;
        dropped[f] = true;
        for (uint32_t v : b.parameters) dropped[v] = true;
        for (const uint32_t* c : b.code)
            if ((*c & 0xFFFF) != 62) dropped[c[2]] = true;
    }
    for (size_t i = 5; i < out.size();) {
        const uint32_t words = out[i] >> 16, op = out[i] & 0xFFFF;
        if (!(op == Decorate && dropped.count(out[i + 1]))) kept.insert(kept.end(), out.begin() + i, out.begin() + i + words);
        i += words;
        if (i == decorated) kept.insert(kept.end(), decorations.begin(), decorations.end());
    }
    kept[3] = next;
    return kept;
}

constexpr uint32_t kPowerVR = 0x1010, kMali = 0x13B5;  // their numbers as makers

// The ways there are, one after the other: each by itself, then both.
inline Code in_other_words(const Code& c, int way) {
    if (way == 0) return other_comparisons(c.data(), c.size());
    Code r = inlined(c.data(), c.size());
    if (way == 1 || r.empty()) return way == 1 ? r : Code{};
    return other_comparisons(r.data(), r.size());
}

// The code of the modules there are, to have it when a pipeline fails. Include Vulkan's types before this file.
struct Modules {
    std::mutex lock;
    std::map<VkShaderModule, Code> all;
    void add(VkShaderModule m, const uint32_t* code, size_t words) {
        std::lock_guard g(lock);
        all[m].assign(code, code + words);
    }
    void drop(VkShaderModule m) {
        std::lock_guard g(lock);
        all.erase(m);
    }
    // Makes the pipeline once more, with the stages in other words. `make_module(code)` and `drop_module(m)` are Vulkan's, without its other
    // parameters; `make(stages)` is the pipeline, and what it returns is what this one does.
    template <class MakeModule, class DropModule, class Make>
    VkResult again(VkResult failed, const VkPipelineShaderStageCreateInfo* stages, uint32_t count, MakeModule make_module, DropModule drop_module, Make make) {
        VkResult r = failed;
        for (int way = 0; way < 3 && r < 0; ++way) {
            std::vector<VkPipelineShaderStageCreateInfo> other(stages, stages + count);
            std::vector<VkShaderModule> made;
            for (auto& s : other) {
                Code code;
                {
                    std::lock_guard g(lock);
                    if (auto it = all.find(s.module); it != all.end()) code = in_other_words(it->second, way);
                }
                if (code.empty()) continue;
                if (VkShaderModule m = make_module(code)) {
                    s.module = m;
                    made.push_back(m);
                }
            }
            if (!made.empty()) r = make(other.data());
            for (VkShaderModule m : made) drop_module(m);
        }
        if (r < 0) keep(stages, count);
        return r;
    }
    // For finding out why: POCKETNT_FAILED_SPIRV=/a/directory keeps the shaders that failed. With a name, those of the last pipeline that
    // each thread has begun.
    void keep(const VkPipelineShaderStageCreateInfo* stages, uint32_t count, const char* called = nullptr) {
        const char* to = getenv("POCKETNT_FAILED_SPIRV");
        std::lock_guard g(lock);
        static int failures = 0, threads = 0;
        thread_local const int thread = threads++;
        const int number = called ? thread : failures++;
        for (uint32_t i = 0; to && i < count; ++i) {
            const auto it = all.find(stages[i].module);
            if (it == all.end()) continue;
            char name[512];
            snprintf(name, sizeof name, "%s/%s%d.%x.spv", to, called ? called : "failed", number, unsigned(stages[i].stage));
            if (FILE* f = fopen(name, "wb")) fwrite(it->second.data(), 4, it->second.size(), f), fclose(f);
        }
    }
};

}  // namespace spirv
