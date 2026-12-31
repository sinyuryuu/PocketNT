#include "glsl.hpp"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <functional>
#include <set>
#include <optional>

namespace glsl {
namespace {

using Byte = unsigned char;
using std::string;
using std::to_string;
using std::vector;

struct Token { enum Kind { End, Name, Int, Float, Sign } kind = End; string s; int line = 1; };

struct Oops { string what; };

string upto(const string& s, size_t n) { return s.substr(0, n); }

Type number(Base b, int rows = 1, int cols = 1) { Type t; t.base = b; t.rows = rows; t.cols = cols; return t; }

const char* word(Base b) {
    switch (b) {
    case Base::Float: return "float";
    case Base::Int: return "int";
    case Base::Uint: return "uint";
    case Base::Bool: return "bool";
    default: return "void";
    }
}

struct Expression {
    string s;
    Type t;
    std::optional<long long> known;  // a constant whole number
    bool block = false;              // the name of a block, whose members have names of their own
    vector<string> parts;            // of an array constructor
    string whole, at;                // an element, by an index only known at run time, of this vector or matrix
};

bool built_in_type(const string& n, Type* t) {
    static const std::map<string, Type> all = [] {
        std::map<string, Type> m;
        m["void"] = Type{};
        m["float"] = m["double"] = number(Base::Float);
        m["int"] = number(Base::Int), m["uint"] = number(Base::Uint), m["bool"] = number(Base::Bool);
        for (int i = 2; i <= 4; ++i) {
            const string d = to_string(i);
            m["vec" + d] = m["dvec" + d] = number(Base::Float, i);
            m["ivec" + d] = number(Base::Int, i), m["uvec" + d] = number(Base::Uint, i), m["bvec" + d] = number(Base::Bool, i);
            m["mat" + d] = number(Base::Float, i, i);
            for (int j = 2; j <= 4; ++j) m["mat" + d + "x" + to_string(j)] = number(Base::Float, j, i);
        }
        for (const char* p : {"", "i", "u"})
            for (const char* k : {"1D", "2D", "3D", "Cube", "2DRect", "1DArray", "2DArray", "Buffer", "2DMS", "2DMSArray", "CubeArray"}) {
                Type t;
                t.base = Base::Sampler, t.sampler = string(p) + "sampler" + k;
                m[t.sampler] = t;
            }
        for (const char* k : {"1DShadow", "2DShadow", "CubeShadow", "2DRectShadow", "1DArrayShadow", "2DArrayShadow"}) {
            Type t;
            t.base = Base::Sampler, t.sampler = string("sampler") + k;
            m[t.sampler] = t;
        }
        return m;
    }();
    auto i = all.find(n);
    if (i == all.end()) return false;
    *t = i->second;
    return true;
}

bool shadow(const Type& t) { return t.sampler.size() > 6 && t.sampler.compare(t.sampler.size() - 6, 6, "Shadow") == 0; }
string kind_of(const Type& t) {  // "2DArray"
    string k = t.sampler.substr(t.sampler.find("sampler") + 7);
    return shadow(t) ? upto(k, k.size() - 6) : k;
}
Base texel(const Type& t) { return t.sampler[0] == 'i' ? Base::Int : t.sampler[0] == 'u' ? Base::Uint : Base::Float; }
string texture_type(const Type& t) {
    string k = kind_of(t);
    const char* e = texel(t) == Base::Int ? "<int4>" : texel(t) == Base::Uint ? "<uint4>" : "<float4>";
    if (k == "Buffer") return string("Buffer") + e;
    if (k == "2DRect") k = "2D";
    return "Texture" + k + e;
}
int coordinates(const string& kind) { return kind == "1D" || kind == "Buffer" ? 1 : kind == "2D" || kind == "1DArray" || kind == "2DRect" || kind == "2DMS" ? 2 : 3; }

string brackets(const Type& t) {
    string s;
    for (int d : t.dims) s += "[" + to_string(d) + "]";
    return s;
}
string plain(const vector<Struct>& structs, const Type& t) {  // without an array's sizes
    if (t.base == Base::Struct) return structs[t.of].name + "_";
    string s = word(t.base);
    if (t.cols > 1) return s + to_string(t.cols) + "x" + to_string(t.rows);
    return t.rows > 1 ? s + to_string(t.rows) : s;
}

// Members with fill between them, so that HLSL has them where std140 wants them.
string fields(const vector<Struct>& structs, const vector<Member>& members, int size) {
    string s;
    int at = 0, n = 0;  // where HLSL is
    auto fill = [&](int to) { for (; at < to; at += 4) s += "    float fill" + to_string(n++) + ";\n"; };
    for (const Member& m : members) {
        fill(m.offset);
        s += string("    ") + (m.row_major ? "column_major " : "") + plain(structs, m.type) + " " + m.name + "_" + brackets(m.type) + ";\n";
        Type one = m.type;
        int count = 1, align;
        for (int d : one.dims) count *= d;
        one.dims.clear();
        const int bytes = std140(structs, one, &align);
        // An array's or matrix's last register is not full for HLSL.
        const int last = one.cols > 1 ? (one.cols - 1) * 16 + one.rows * 4 : bytes;
        at = m.offset + (count > 1 || !m.type.dims.empty() ? (count - 1) * ((bytes + 15) / 16 * 16) : 0) + last;
    }
    fill(size);
    return s;
}

class Parser {
public:
    Parser(Stage stage, int version, const string& text) {
        out_.stage = stage, out_.version = version;
        split(text);
        // How many corners there are has to be known before the arrays that have one place for each.
        static const std::map<string, int> corners = {{"points", 1}, {"lines", 2}, {"lines_adjacency", 4}, {"triangles", 3}, {"triangles_adjacency", 6}};
        for (size_t i = 0; stage == Stage::Geometry && i < t_.size(); ++i) {
            if (t_[i].s != "layout") continue;
            int n = 0;
            for (; i < t_.size() && t_[i].s != ")"; ++i) if (auto c = corners.find(t_[i].s); c != corners.end()) n = c->second;
            if (n && i + 1 < t_.size() && t_[i + 1].s == "in") out_.corners = n;
        }
    }
    Shader run() {
        push();
        own_names();
        try {
            while (tok().kind != Token::End) global();
        } catch (Oops& e) {
            out_.error = "ERROR: 0:" + to_string(tok().line) + ": " + e.what + "\n";
        }
        out_.body = std::move(text_);
        return std::move(out_);
    }

private:
    struct Symbol { Type type; string name; std::optional<long long> known; bool block = false; };
    struct Function { Type result; vector<Type> args; vector<bool> writes; };

    Shader out_;
    vector<Token> t_;
    size_t at_ = 0;
    string text_;
    vector<std::map<string, Symbol>> scopes_;
    std::map<string, vector<Function>> functions_;
    std::map<string, int> structs_;
    Type returns_;
    int temporaries_ = 0;

    // ---- words -----------------------------------------------------------------------------

    void split(const string& s) {
        int line = 1;
        for (size_t i = 0; i < s.size();) {
            const char c = s[i];
            if (c == '\n') { ++line, ++i; continue; }
            if (isspace(Byte(c))) { ++i; continue; }
            if (c == '#') {  // #line and #pragma are left
                size_t e = s.find('\n', i);
                if (e == string::npos) e = s.size();
                const string l = s.substr(i, e - i);
                const size_t d = l.find_first_of("0123456789");
                if (l.compare(0, 5, "#line") == 0 && d != string::npos) line = atoi(l.c_str() + d) - 1;
                i = e;
                continue;
            }
            Token t;
            t.line = line;
            if (isalpha(Byte(c)) || c == '_') {
                size_t e = i;
                while (e < s.size() && (isalnum(Byte(s[e])) || s[e] == '_')) ++e;
                t.kind = Token::Name, t.s = s.substr(i, e - i), i = e;
            } else if (isdigit(Byte(c)) || (c == '.' && i + 1 < s.size() && isdigit(Byte(s[i + 1])))) {
                size_t e = i;
                const bool hex = c == '0' && i + 1 < s.size() && (s[i + 1] | 32) == 'x';
                bool real = false;
                if (hex) for (e += 2; e < s.size() && isxdigit(Byte(s[e]));) ++e;
                else {
                    while (e < s.size() && isdigit(Byte(s[e]))) ++e;
                    if (e < s.size() && s[e] == '.') for (real = true, ++e; e < s.size() && isdigit(Byte(s[e]));) ++e;
                    if (e < s.size() && (s[e] | 32) == 'e') {
                        real = true, ++e;
                        if (e < s.size() && (s[e] == '+' || s[e] == '-')) ++e;
                        while (e < s.size() && isdigit(Byte(s[e]))) ++e;
                    }
                }
                t.s = s.substr(i, e - i);
                if (!hex && e < s.size() && (s[e] | 32) == 'l') ++e;
                if (!hex && e < s.size() && (s[e] | 32) == 'f') real = true, ++e;
                else if (e < s.size() && (s[e] | 32) == 'u') t.s += "u", ++e;
                t.kind = real ? Token::Float : Token::Int, i = e;
            } else {
                static const char* const longer[] = {"<<=", ">>=", "++", "--", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||", "^^", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^="};
                t.kind = Token::Sign, t.s = string(1, c);
                for (const char* l : longer)
                    if (s.compare(i, strlen(l), l) == 0) { t.s = l; break; }
                i += t.s.size();
            }
            t_.push_back(t);
        }
        Token end;
        end.line = line;
        t_.push_back(end);
    }
    const Token& tok(size_t ahead = 0) const { return t_[std::min(at_ + ahead, t_.size() - 1)]; }
    bool is(const char* s, size_t ahead = 0) const { return tok(ahead).kind != Token::End && tok(ahead).s == s; }
    bool take(const char* s) { return is(s) ? ++at_, true : false; }
    void want(const char* s) { if (!take(s)) throw Oops{"'" + tok().s + "' : syntax error, '" + s + "' expected"}; }
    string name() {
        if (tok().kind != Token::Name) throw Oops{"'" + tok().s + "' : syntax error, a name expected"};
        return t_[at_++].s;
    }

    // ---- names -----------------------------------------------------------------------------

    void push() { scopes_.emplace_back(); }
    void pop() { scopes_.pop_back(); }
    void define(const string& n, const Type& t, const string& as, std::optional<long long> known = {}, bool block = false) { scopes_.back()[n] = {t, as, known, block}; }
    const Symbol* look(const string& n) const {
        for (auto s = scopes_.rbegin(); s != scopes_.rend(); ++s)
            if (auto i = s->find(n); i != s->end()) return &i->second;
        return nullptr;
    }
    string hlsl(const Type& t) const { return plain(out_.structs, t); }
    string declare(const Type& t, const string& n) const { return hlsl(t) + " " + n + brackets(t); }
    string zero(const Type& t) const { return "(" + hlsl(t) + brackets(t) + ")0"; }

    void own_names() {
        auto own = [&](const char* n, Type t) { scopes_.back()[n] = {t, n, {}, false}; };
        const Type f = number(Base::Float), i = number(Base::Int), v4 = number(Base::Float, 4), v3 = number(Base::Float, 3), m4 = number(Base::Float, 4, 4), m3 = number(Base::Float, 3, 3);
        Type coords = v4;
        coords.dims = {8};
        if (out_.stage == Stage::Vertex) {
            own("gl_Position", v4), own("gl_PointSize", f), own("gl_VertexID", i), own("gl_InstanceID", i), own("gl_ClipVertex", v4);
            Type clip = f;
            clip.dims = {8};
            own("gl_ClipDistance", clip);
            for (const char* n : {"gl_Vertex", "gl_Color", "gl_SecondaryColor", "gl_MultiTexCoord0", "gl_MultiTexCoord1", "gl_MultiTexCoord2", "gl_MultiTexCoord3", "gl_MultiTexCoord4",
                                  "gl_MultiTexCoord5", "gl_MultiTexCoord6", "gl_MultiTexCoord7"})
                own(n, v4);
            own("gl_Normal", v3), own("gl_FogCoord", f);
            for (const char* n : {"gl_FrontColor", "gl_BackColor", "gl_FrontSecondaryColor", "gl_BackSecondaryColor"}) own(n, v4);
        } else if (out_.stage == Stage::Geometry) {
            Type clip = f;
            clip.dims = {8};
            own("gl_Position", v4), own("gl_PointSize", f), own("gl_ClipDistance", clip), own("gl_PrimitiveIDIn", i), own("gl_PrimitiveID", i), own("gl_Layer", i);
            Struct vertex;
            vertex.name = "gl_PerVertex", vertex.members = {{"gl_Position", v4}, {"gl_PointSize", f}, {"gl_ClipDistance", clip}};
            vertex.size = lay_out(vertex.members);
            out_.structs.push_back(vertex);
            Type all;
            all.base = Base::Struct, all.of = 0, all.dims = {out_.corners};
            own("gl_in", all);
        } else {
            Type clip = f;
            clip.dims = {8};
            own("gl_ClipDistance", clip), own("gl_PrimitiveID", i), own("gl_Layer", i);
            own("gl_FragCoord", v4), own("gl_FrontFacing", number(Base::Bool)), own("gl_PointCoord", number(Base::Float, 2)), own("gl_FragDepth", f);
            own("gl_FragColor", v4), own("gl_Color", v4), own("gl_SecondaryColor", v4);
            own("gl_FragData", coords);
        }
        own("gl_TexCoord", coords), own("gl_FogFragCoord", f);
        for (const char* n : {"gl_ModelViewMatrix", "gl_ProjectionMatrix", "gl_ModelViewProjectionMatrix", "gl_ModelViewMatrixInverse", "gl_ProjectionMatrixInverse",
                              "gl_ModelViewProjectionMatrixInverse", "gl_ModelViewMatrixTranspose", "gl_ProjectionMatrixTranspose", "gl_ModelViewProjectionMatrixTranspose",
                              "gl_ModelViewMatrixInverseTranspose"})
            own(n, m4);
        own("gl_NormalMatrix", m3);
        Type matrices = m4;
        matrices.dims = {8};
        own("gl_TextureMatrix", matrices);
        auto constant = [&](const char* n, long long v) { scopes_.back()[n] = {i, to_string(v), v, false}; };
        constant("gl_MaxTextureUnits", 8), constant("gl_MaxTextureCoords", 8), constant("gl_MaxVertexAttribs", 16), constant("gl_MaxDrawBuffers", 8);
        constant("gl_MaxTextureImageUnits", 16), constant("gl_MaxVertexTextureImageUnits", 16), constant("gl_MaxCombinedTextureImageUnits", 32);
        constant("gl_MaxClipDistances", 8), constant("gl_MaxLights", 8), constant("gl_MaxClipPlanes", 8);
        constant("gl_MaxVertexUniformComponents", 4096), constant("gl_MaxFragmentUniformComponents", 4096), constant("gl_MaxVaryingFloats", 64), constant("gl_MaxVaryingComponents", 64);
    }

    // ---- types -----------------------------------------------------------------------------

    struct Qualifiers {
        bool constant = false, in = false, out = false, inout = false, uniform = false, flat = false, centroid = false, noperspective = false, row_major = false;
        int location = -1, binding = -1, index = 0, most = 0;
        string primitive;
    };
    Qualifiers qualifiers() {
        Qualifiers q;
        for (;; ++at_) {
            const string& s = tok().s;
            if (s == "const") q.constant = true;
            else if (s == "in") q.in = true;
            else if (s == "out") q.out = true;
            else if (s == "inout") q.inout = true;
            else if (s == "attribute") q.in = true;
            else if (s == "varying") (out_.stage == Stage::Vertex ? q.out : q.in) = true;
            else if (s == "uniform") q.uniform = true;
            else if (s == "flat") q.flat = true;
            else if (s == "centroid") q.centroid = true;
            else if (s == "noperspective") q.noperspective = true;
            else if (s == "layout" && is("(", 1)) {
                for (at_ += 2; !is(")");) {
                    const string what = name();
                    long long v = -1;
                    if (take("=")) v = constant();
                    if (what == "location") q.location = int(v);
                    else if (what == "binding") q.binding = int(v);
                    else if (what == "index") q.index = int(v);
                    else if (what == "max_vertices") q.most = int(v);
                    else if (what == "points" || what.compare(0, 4, "line") == 0 || what.compare(0, 8, "triangle") == 0) q.primitive = what;
                    else if (what == "row_major") q.row_major = true;
                    else if (what == "column_major") q.row_major = false;
                    if (!take(",")) break;
                }
                if (!is(")")) want(")");
            } else if (s != "smooth" && s != "invariant" && s != "precise" && s != "highp" && s != "mediump" && s != "lowp") return q;
        }
    }
    bool type_ahead(size_t ahead = 0) const {
        Type t;
        return tok(ahead).kind == Token::Name && (built_in_type(tok(ahead).s, &t) || (structs_.count(tok(ahead).s) && !is_variable(tok(ahead).s)) || is("struct", ahead));
    }
    bool is_variable(const string& n) const { return look(n) != nullptr; }
    void sizes(Type* t) {  // [3][2]
        vector<int> d;
        while (take("[")) {
            d.push_back(is("]") ? 0 : int(constant()));
            want("]");
        }
        t->dims.insert(t->dims.begin(), d.begin(), d.end());  // what is after the name is outside of what is after the type
    }
    Type type() {
        Type t;
        if (is("struct")) t = structure();
        else {
            const string n = name();
            if (!built_in_type(n, &t)) {
                auto i = structs_.find(n);
                if (i == structs_.end()) throw Oops{"'" + n + "' : undeclared type"};
                t.base = Base::Struct, t.of = i->second;
            }
        }
        sizes(&t);
        return t;
    }
    vector<Member> members(bool row_major) {
        vector<Member> all;
        want("{");
        while (!take("}")) {
            const Qualifiers q = qualifiers();
            const Type t = type();
            do {
                Member m;
                m.name = name(), m.type = t, m.row_major = q.row_major || row_major;
                sizes(&m.type);
                all.push_back(m);
            } while (take(","));
            want(";");
        }
        return all;
    }
    int lay_out(vector<Member>& all) const {
        int at = 0, most = 16;
        for (Member& m : all) {
            int align;
            const int size = std140(out_.structs, m.type, &align);
            m.offset = at = (at + align - 1) / align * align;
            at += size;
        }
        return (at + most - 1) / most * most;
    }
    Type structure() {
        want("struct");
        Struct s;
        s.name = tok().kind == Token::Name ? name() : "unnamed" + to_string(out_.structs.size());
        s.members = members(false);
        bool plain_data = true;
        for (auto& m : s.members) plain_data &= m.type.base != Base::Sampler;
        if (!plain_data) throw Oops{"'" + s.name + "' : samplers in structures are not supported"};
        s.size = lay_out(s.members);
        Type t;
        t.base = Base::Struct, t.of = int(out_.structs.size());
        structs_[s.name] = t.of;
        out_.structs.push_back(s);
        return t;
    }

    // ---- expressions -----------------------------------------------------------------------

    long long constant() {
        const Expression e = conditional();
        if (!e.known) throw Oops{"a constant whole number expected"};
        return *e.known;
    }
    static Expression made(string s, Type t) { Expression e; e.s = std::move(s), e.t = std::move(t); return e; }

    Expression expression() {
        Expression e = assignment();
        while (take(",")) {
            Expression r = assignment();
            e = made("(" + e.s + ", " + r.s + ")", r.t);
        }
        return e;
    }
    Expression assignment() {
        Expression l = conditional();
        static const char* const signs[] = {"=", "+=", "-=", "*=", "/=", "%=", "<<=", ">>=", "&=", "|=", "^="};
        for (const char* s : signs)
            if (take(s)) {
                Expression r = assignment();
                // Direct3D does not write to an element whose number it does not know.
                auto put = [&](const string& v) { return made(l.at.empty() ? "(" + l.s + " = " + v + ")" : "put(" + l.whole + ", " + l.at + ", " + v + ")", l.t); };
                return put(string(s) == "=" ? r.s : binary(upto(s, strlen(s) - 1), l, r).s);
            }
        return l;
    }
    Expression conditional() {
        Expression c = level(0);
        if (!take("?")) return c;
        const Expression a = expression();
        want(":");
        const Expression b = assignment();
        Expression e = made("(" + c.s + " ? " + a.s + " : " + b.s + ")", a.t.base == Base::Float || b.t.base != Base::Float ? a.t : b.t);
        if (c.known) e.known = *c.known ? a.known : b.known;
        return e;
    }
    Expression level(int n) {
        static const vector<vector<string>> levels = {{"||"}, {"^^"}, {"&&"}, {"|"}, {"^"}, {"&"}, {"==", "!="}, {"<", ">", "<=", ">="}, {"<<", ">>"}, {"+", "-"}, {"*", "/", "%"}};
        if (n == int(levels.size())) return unary();
        Expression l = level(n + 1);
        for (;;) {
            const auto& all = levels[n];
            if (tok().kind != Token::Sign || std::find(all.begin(), all.end(), tok().s) == all.end()) return l;
            const string s = t_[at_++].s;
            l = binary(s, l, level(n + 1));
        }
    }
    Expression binary(const string& s, const Expression& l, const Expression& r) {
        const Type &a = l.t, &b = r.t;
        const Type truth = number(Base::Bool);
        if (s == "==" || s == "!=") {
            if (a.base == Base::Struct || !a.dims.empty()) throw Oops{"'" + s + "' : not supported for structures and arrays"};
            const string c = "(" + l.s + " " + s + " " + r.s + ")";
            if (a.size() == 1) {
                Expression e = made(c, truth);
                if (l.known && r.known) e.known = (*l.known == *r.known) == (s == "==");
                return e;
            }
            return made((s == "==" ? "all" : "any") + c, truth);
        }
        if (s == "^^") return made("(" + l.s + " != " + r.s + ")", truth);
        if (s == "&&" || s == "||" || s == "<" || s == ">" || s == "<=" || s == ">=") {
            Expression e = made("(" + l.s + " " + s + " " + r.s + ")", truth);
            if (l.known && r.known) {
                const long long x = *l.known, y = *r.known;
                e.known = s == "&&" ? x && y : s == "||" ? x || y : s == "<" ? x < y : s == ">" ? x > y : s == "<=" ? x <= y : x >= y;
            }
            return e;
        }
        if (!a.number() || !b.number()) throw Oops{"'" + s + "' : wrong operand types"};
        const Base base = a.base == Base::Float || b.base == Base::Float ? Base::Float : a.base == Base::Uint || b.base == Base::Uint ? Base::Uint : Base::Int;
        if (s == "*" && (a.matrix() || b.matrix()) && a.size() > 1 && b.size() > 1) {
            const string p = "mul(" + r.s + ", " + l.s + ")";
            if (a.matrix() && b.matrix()) return made(p, number(Base::Float, a.rows, b.cols));
            if (a.matrix()) return made(p, number(Base::Float, a.rows));
            return made(p, number(Base::Float, b.cols));
        }
        Type t = a.size() >= b.size() ? a : b;
        t.base = base;
        Expression e = made("(" + l.s + " " + s + " " + r.s + ")", t);
        if (l.known && r.known && base != Base::Float) {
            const long long x = *l.known, y = *r.known;
            if (s == "+") e.known = x + y;
            else if (s == "-") e.known = x - y;
            else if (s == "*") e.known = x * y;
            else if (s == "/" && y) e.known = x / y;
            else if (s == "%" && y) e.known = x % y;
            else if (s == "<<") e.known = x << y;
            else if (s == ">>") e.known = x >> y;
            else if (s == "&") e.known = x & y;
            else if (s == "|") e.known = x | y;
            else if (s == "^") e.known = x ^ y;
        }
        return e;
    }
    Expression unary() {
        for (const char* s : {"++", "--"})
            if (take(s)) {
                const Expression e = unary();
                return made("(" + string(s) + e.s + ")", e.t);
            }
        for (const char* s : {"-", "+", "!", "~"})
            if (take(s)) {
                Expression e = unary();
                const auto k = e.known;
                e = made("(" + string(s) + e.s + ")", e.t);
                if (k) e.known = *s == '-' ? -*k : *s == '!' ? !*k : *s == '~' ? ~*k : *k;
                return e;
            }
        return postfix();
    }
    Expression postfix() {
        Expression e = primary();
        for (;;) {
            if (take("[")) {
                const Expression i = expression();
                want("]");
                Type t = e.t;
                if (!e.parts.empty()) e.s = hoist(e);
                if (!t.dims.empty()) t.dims.erase(t.dims.begin());
                else if (t.cols > 1) t.cols = 1;
                else if (t.rows > 1) t.rows = 1;
                else throw Oops{"'[' : this has no elements"};
                const string whole = !i.known && e.t.dims.empty() && e.at.empty() ? e.s : "";
                e = made(e.s + "[" + i.s + "]", t);
                if (!whole.empty()) e.whole = whole, e.at = i.s;
            } else if (take(".")) {
                const string m = name();
                if (m == "length" && is("(")) {
                    want("("), want(")");
                    const int n = e.t.dims.empty() ? e.t.cols > 1 ? e.t.cols : e.t.rows : e.t.dims[0];
                    e = made(to_string(n), number(Base::Int));
                    e.known = n;
                } else if (e.block) {
                    for (const Block& b : out_.blocks)
                        if (b.instance == e.s)
                            for (const Member& f : b.members)
                                if (f.name == m) { e = made(b.instance + "_" + m + "_", f.type); goto found; }
                    throw Oops{"'" + m + "' : not in the block"};
                found:;
                } else if (e.t.base == Base::Struct && e.t.dims.empty()) {
                    const Struct& s = out_.structs[e.t.of];
                    auto i = std::find_if(s.members.begin(), s.members.end(), [&](auto& f) { return f.name == m; });
                    if (i == s.members.end()) throw Oops{"'" + m + "' : no such field in structure"};
                    e = made(e.s + "." + m + "_", i->type);
                } else if (e.t.number() && e.t.cols == 1 && m.size() <= 4) {
                    string to;
                    for (char c : m) {
                        size_t k = string("xyzw").find(c);
                        if (k == string::npos) k = string("rgba").find(c);
                        if (k == string::npos) k = string("stpq").find(c);
                        if (k == string::npos || int(k) >= e.t.rows) throw Oops{"'" + m + "' : illegal vector field selection"};
                        to += "xyzw"[k];
                    }
                    e = made(e.s + "." + to, number(e.t.base, int(m.size())));
                } else throw Oops{"'" + m + "' : illegal field"};
            } else if (is("++") || is("--")) {
                e = made("(" + e.s + t_[at_++].s + ")", e.t);
            } else return e;
        }
    }
    vector<Expression> arguments() {
        vector<Expression> a;
        want("(");
        if (is("void") && is(")", 1)) ++at_;
        while (!is(")")) {
            a.push_back(assignment());
            if (!take(",")) break;
        }
        want(")");
        return a;
    }
    // An array that was made in the middle of an expression gets a name before the statement.
    string before_;
    string hoist(const Expression& e) {
        const string n = "made" + to_string(temporaries_++);
        before_ += declare(e.t, n) + " = " + e.s + ";\n";
        return n;
    }
    Expression primary() {
        const Token k = tok();
        if (take("(")) {
            Expression e = expression();
            want(")");
            e.s = "(" + e.s + ")";
            return e;
        }
        if (k.kind == Token::Int) {
            ++at_;
            Expression e = made(k.s, number(k.s.back() == 'u' ? Base::Uint : Base::Int));
            e.known = (long long)strtoull(k.s.c_str(), nullptr, 0);
            if (k.s.size() > 1 && k.s[0] == '0' && (k.s[1] | 32) != 'x') e.s = to_string(*e.known) + (k.s.back() == 'u' ? "u" : "");
            else if (e.t.base == Base::Int && *e.known > 0x7FFFFFFF) e.s = to_string(int(*e.known));
            return e;
        }
        if (k.kind == Token::Float) {
            ++at_;
            string s = k.s;
            if (s.find_first_of(".eE") == string::npos) s += ".0";
            return made(s, number(Base::Float));
        }
        if (k.kind != Token::Name) throw Oops{"'" + k.s + "' : syntax error"};
        if (k.s == "true" || k.s == "false") {
            ++at_;
            Expression e = made(k.s, number(Base::Bool));
            e.known = k.s == "true";
            return e;
        }
        if (type_ahead()) {
            const Type t = type();
            return construct(t, arguments());
        }
        ++at_;
        if (is("(") && !(look(k.s) && !functions_.count(k.s))) return call(k.s, arguments());
        const Symbol* s = look(k.s);
        if (!s) throw Oops{"'" + k.s + "' : undeclared identifier"};
        if (k.s.compare(0, 3, "gl_") == 0) out_.uses[k.s] = true;
        Expression e = made(s->name, s->type);
        e.known = s->known, e.block = s->block;
        return e;
    }

    string cast(const Expression& e, const Type& t) const { return "((" + hlsl(t) + ")(" + e.s + "))"; }

    Expression construct(Type t, vector<Expression> a) {
        if (!t.dims.empty()) {
            if (!t.dims[0]) t.dims[0] = int(a.size());
            string s = "{";
            Type one = t;
            one.dims.erase(one.dims.begin());
            Expression e;
            for (auto& x : a) {
                if (one.dims.empty() && !one.dims.size() && x.t.base != one.base && one.number()) x.s = cast(x, one);
                s += (s.size() > 1 ? ", " : "") + x.s, e.parts.push_back(x.s);
            }
            e.s = s + "}", e.t = t;
            return e;
        }
        if (t.base == Base::Struct) {
            string s;
            for (auto& x : a) s += (s.empty() ? "" : ", ") + x.s;
            return made("make_" + out_.structs[t.of].name + "(" + s + ")", t);
        }
        if (!t.number() || a.empty()) throw Oops{"a constructor that is not possible"};
        if (a.size() == 1) {
            const Expression& x = a[0];
            if (!x.t.number()) throw Oops{"a constructor that is not possible"};
            if (t.matrix()) {
                if (x.t.scalar()) {
                    string s;
                    for (int c = 0; c < t.cols; ++c)
                        for (int r = 0; r < t.rows; ++r) s += string(s.empty() ? "" : ", ") + (r == c ? "1" : "0");
                    return made("(" + hlsl(t) + "(" + s + ") * " + x.s + ")", t);
                }
                if (x.t.matrix()) return made("resize" + to_string(t.cols) + "x" + to_string(t.rows) + "(" + x.s + ")", t);
            } else {
                if (x.t == t) return x;
                if (x.t.scalar()) {
                    Expression e = made(cast(x, t), t);
                    if (t.scalar() && t.base != Base::Float && x.t.base != Base::Float) e.known = x.known;
                    return e;
                }
                if (x.t.vector() && x.t.rows >= t.rows) return made("((" + hlsl(t) + ")(" + x.s + ")." + upto("xyzw", t.rows) + ")", t);
                if (x.t.matrix() && t.scalar()) return made("((" + hlsl(t) + ")(" + x.s + ")[0][0])", t);
                if (x.t.matrix() && x.t.size() == 4 && t.rows == 4) return made("((" + x.s + ")._m00_m01_m10_m11)", t);
            }
        }
        string s;
        int have = 0;
        for (auto& x : a) {
            if (!x.t.number() || x.t.matrix()) throw Oops{"a constructor that is not possible"};
            const int left = t.size() - have;
            if (left <= 0) throw Oops{"'constructor' : too many arguments"};
            const int n = std::min(left, x.t.rows);
            Type part = number(t.base, n);
            const string v = n < x.t.rows ? "(" + x.s + ")." + upto("xyzw", n) : x.s;
            s += (s.empty() ? "" : ", ") + (x.t.base == t.base ? v : "(" + hlsl(part) + ")(" + v + ")");
            have += n;
        }
        if (have < t.size()) throw Oops{"'constructor' : not enough data provided for construction"};
        return made(hlsl(t) + "(" + s + ")", t);
    }

    // ---- functions -------------------------------------------------------------------------

    // A sampler has three parts: the picture, how it is looked at (s) and its number (w).
    static string with(const string& s, const char* part) { const size_t b = s.find('['); return b == string::npos ? s + part : s.substr(0, b) + part + s.substr(b); }
    static string parts(const string& s) { return s + ", " + with(s, "s") + ", " + with(s, "w"); }

    Expression sample(string f, vector<Expression>& a) {
        const Type s = a[0].t;
        const string k = kind_of(s), t = a[0].s;
        const bool cmp = shadow(s), fragment = out_.stage == Stage::Fragment;
        const Type result = cmp ? number(Base::Float) : number(texel(s), 4);
        const int n = coordinates(k);
        auto seen = [&](const string& s) { return made("SWIZZLE(" + with(t, "w") + ", " + s + ")", result); };  // as glTexParameter has turned it
        auto drop = [&](const string& w) { const size_t p = f.find(w); if (p == string::npos) return false; f.erase(p, w.size()); return true; };
        if (f == "textureSize") {
            const Type size = number(Base::Int, k == "1D" || k == "Buffer" ? 1 : k == "3D" || k == "2DArray" || k == "2DMSArray" || k == "CubeArray" ? 3 : 2);
            return made("size" + (k == "2DRect" ? string("2D") : k) + "(" + t + (a.size() > 1 ? ", " + a[1].s : "") + ")", size);
        }
        if (f == "texelFetch" || f == "texelFetchOffset" || f == "texelFetchBuffer") {
            if (k == "Buffer") return made(t + ".Load(" + a[1].s + ")", result);
            if (k == "2DMS" || k == "2DMSArray") return made(t + ".Load(" + a[1].s + ", " + a[2].s + ")", result);
            const string lod = k == "2DRect" ? "0" : a[2].s;
            return seen(t + ".Load(int" + to_string(n + 1) + "(" + a[1].s + ", " + lod + ")" + (f == "texelFetchOffset" ? ", " + a.back().s : "") + ")");
        }
        for (const char* old : {"shadow1D", "shadow2D", "texture1D", "texture2DRect", "texture2D", "texture3D", "textureCube"})
            if (f.compare(0, strlen(old), old) == 0) { f = "texture" + f.substr(strlen(old)); break; }
        drop("ARB"), drop("EXT");
        const bool proj = drop("Proj"), lod = drop("Lod"), grad = drop("Grad"), offset = drop("Offset");
        if (f != "texture") throw Oops{"'" + f + "' : not supported"};
        string p = "(" + a[1].s + ")", ref;
        size_t next = 2;
        if (proj) {
            const string last = p + "." + "xyzw"[a[1].t.rows - 1];
            if (cmp) ref = p + ".z / " + last;
            p = "(" + p + "." + upto("xyz", n) + " / " + last + ")";
        } else if (cmp) {
            if (a[1].t.rows > n && !(k == "1D")) ref = p + "." + "xyzw"[n], p += "." + upto("xyzw", n);
            else if (k == "1D") ref = p + ".z", p += ".x";
            else ref = a[next++].s;
        } else if (a[1].t.rows > n) p += "." + upto("xyzw", n);
        if (k == "2DRect") p = "(" + p + " / float2(size2D(" + t + ")))";
        string more;
        const char* how = nullptr;
        if (lod) more = ", " + a[next++].s, how = "SampleLevel";
        else if (grad) more = ", " + a[next].s + ", " + a[next + 1].s, next += 2, how = "SampleGrad";
        const string moved = offset ? ", " + a[next++].s : "";
        const string state = with(t, "s");
        // Whole numbers have no filter: Direct3D only loads them. Beyond the edge is the edge.
        if (texel(s) != Base::Float && k != "Cube" && k != "CubeArray") return seen("nearest(" + t + ", " + p + ", " + (lod ? more.substr(2) : "0") + (offset ? moved : ", 0") + ")");
        if (cmp) return made(t + ".SampleCmpLevelZero(" + state + ", " + p + ", " + ref + moved + ")", result);
        if (!how && next < a.size() && fragment) more = ", " + a[next].s, how = "SampleBias";
        if (!how) how = fragment ? "SAMPLE" : "SampleLevel", more = fragment ? "" : ", 0";
        if (string(how) == "SAMPLE") return seen("SAMPLE" + string(offset ? "_AT" : "") + "(" + t + ", " + state + ", " + p + moved + ")");
        return seen(t + "." + how + "(" + state + ", " + p + more + moved + ")");
    }

    Expression call(const string& f, vector<Expression> a) {
        if (auto i = functions_.find(f); i != functions_.end()) {
            const Function* best = nullptr;
            int least = 1 << 20;
            for (const Function& c : i->second) {
                if (c.args.size() != a.size()) continue;
                int off = 0;
                for (size_t k = 0; k < a.size(); ++k) {
                    const Type &x = a[k].t, &y = c.args[k];
                    if (x == y) continue;
                    off += x.number() && y.number() && x.rows == y.rows && x.cols == y.cols ? 1 : 1 << 20;
                }
                if (off < least) best = &c, least = off;
            }
            if (!best) throw Oops{"'" + f + "' : no matching overloaded function found"};
            string s = out_.stage == Stage::Geometry ? "to_stream" : "";
            for (size_t k = 0; k < a.size(); ++k) {
                string v = a[k].t.base == Base::Sampler ? parts(a[k].s) : a[k].parts.empty() ? a[k].s : hoist(a[k]);
                if ((a[k].t != best->args[k] || i->second.size() > 1) && !best->writes[k] && best->args[k].number())
                    v = a[k].t != best->args[k] ? cast(a[k], best->args[k]) : "((" + hlsl(best->args[k]) + ")" + v + ")";  // said aloud where Direct3D has to choose as well
                s += (s.empty() ? "" : ", ") + v;
            }
            return made(f + "_(" + s + ")", best->result);
        }
        if (!a.empty() && a[0].t.base == Base::Sampler) return sample(f, a);
        if (f == "ftransform") {
            out_.uses["gl_Vertex"] = out_.uses["gl_ModelViewProjectionMatrix"] = true;
            return made("mul(gl_Vertex, gl_ModelViewProjectionMatrix)", number(Base::Float, 4));
        }
        if (out_.stage == Stage::Geometry && f == "EmitVertex") return made("emit_vertex(to_stream)", Type{});
        if (out_.stage == Stage::Geometry && f == "EndPrimitive") return made("to_stream.RestartStrip()", Type{});
        if (a.empty()) throw Oops{"'" + f + "' : no matching overloaded function found"};
        // The type of what goes in: the widest, and a real number when one of them is.
        Type t = a[0].t;
        for (auto& x : a) {
            if (!x.t.number()) throw Oops{"'" + f + "' : wrong argument types"};
            if (x.t.size() > t.size()) t = Type(x.t);
        }
        for (auto& x : a)
            if (x.t.base == Base::Float) t.base = Base::Float;
        auto all = [&](bool same) {
            string s;
            for (auto& x : a) s += (s.empty() ? "" : ", ") + (same && x.t != t ? cast(x, t) : x.s);
            return "(" + s + ")";
        };
        auto real = [&] {  // functions that have real numbers only
            Type r = t;
            r.base = Base::Float;
            if (t.base != Base::Float) for (auto& x : a) { Type y = x.t; y.base = Base::Float; x.s = cast(x, y), x.t = y; }
            t = r;
        };
        static const std::map<string, string> renamed = {
            {"radians", "radians"}, {"degrees", "degrees"}, {"sin", "sin"}, {"cos", "cos"}, {"tan", "tan"}, {"asin", "asin"}, {"acos", "acos"}, {"sinh", "sinh"}, {"cosh", "cosh"},
            {"tanh", "tanh"}, {"asinh", "gl_asinh"}, {"acosh", "gl_acosh"}, {"atanh", "gl_atanh"}, {"pow", "pow"}, {"exp", "exp"}, {"log", "log"}, {"exp2", "exp2"}, {"log2", "log2"},
            {"sqrt", "sqrt"}, {"inversesqrt", "rsqrt"}, {"floor", "floor"}, {"trunc", "trunc"}, {"round", "round"}, {"roundEven", "round"}, {"ceil", "ceil"}, {"fract", "frac"},
            {"mod", "gl_mod"}, {"step", "step"}, {"smoothstep", "smoothstep"}, {"normalize", "normalize"}, {"faceforward", "faceforward"}, {"reflect", "reflect"},
            {"dFdx", "ddx"}, {"dFdy", "ddy"}, {"dFdxFine", "ddx_fine"}, {"dFdyFine", "ddy_fine"}, {"dFdxCoarse", "ddx_coarse"}, {"dFdyCoarse", "ddy_coarse"}, {"fwidth", "fwidth"}, {"fma", "mad"}};
        if (auto r = renamed.find(f); r != renamed.end()) {
            real();
            return made(r->second + all(true), t);
        }
        if (f == "atan") {
            real();
            return made((a.size() > 1 ? "atan2" : "atan") + all(true), t);
        }
        if (f == "refract" || f == "modf" || f == "ldexp") return made(f + all(false), a[0].t);
        if (f == "abs" || f == "min" || f == "max" || f == "clamp") return made(f + all(true), t);
        if (f == "sign") return made("((" + hlsl(t) + ")sign(" + a[0].s + "))", t);
        if (f == "mix") {
            if (a.size() == 3 && a[2].t.base == Base::Bool) return made("(" + a[2].s + " ? " + a[1].s + " : " + a[0].s + ")", a[0].t);
            real();
            return made("lerp" + all(true), t);
        }
        if (f == "length" || f == "distance" || f == "dot") {
            real();
            return made(f + all(true), number(Base::Float));
        }
        if (f == "cross") return made("cross" + all(false), number(Base::Float, 3));
        if (f == "transpose") return made("transpose" + all(false), number(Base::Float, t.cols, t.rows));
        if (f == "determinant") return made("determinant" + all(false), number(Base::Float));
        if (f == "inverse") return made("gl_inverse" + all(false), t);
        if (f == "matrixCompMult") return made("(" + a[0].s + " * " + a[1].s + ")", t);
        if (f == "outerProduct") {
            const int r = a[0].t.rows, c = a[1].t.rows;
            return made("mul(((float" + to_string(c) + "x1)" + a[1].s + "), ((float1x" + to_string(r) + ")" + a[0].s + "))", number(Base::Float, r, c));
        }
        static const std::map<string, string> compare = {{"lessThan", "<"}, {"lessThanEqual", "<="}, {"greaterThan", ">"}, {"greaterThanEqual", ">="}, {"equal", "=="}, {"notEqual", "!="}};
        if (auto c = compare.find(f); c != compare.end() && a.size() == 2) return made("(" + a[0].s + " " + c->second + " " + a[1].s + ")", number(Base::Bool, t.rows));
        if (f == "any" || f == "all") return made(f + all(false), number(Base::Bool));
        if (f == "not") return made("(!" + a[0].s + ")", a[0].t);
        if (f == "isnan" || f == "isinf") return made(f + all(false), number(Base::Bool, t.rows));
        if (f == "floatBitsToInt") return made("asint" + all(false), number(Base::Int, t.rows));
        if (f == "floatBitsToUint") return made("asuint" + all(false), number(Base::Uint, t.rows));
        if (f == "intBitsToFloat" || f == "uintBitsToFloat") return made("asfloat" + all(false), number(Base::Float, t.rows));
        if (f == "bitCount") return made("((int" + string(t.rows > 1 ? to_string(t.rows) : "") + ")countbits" + all(false) + ")", number(Base::Int, t.rows));
        if (f == "bitfieldReverse") return made("reversebits" + all(false), t);
        if (f == "findMSB") return made("firstbithigh" + all(false), number(Base::Int, t.rows));
        if (f == "findLSB") return made("firstbitlow" + all(false), number(Base::Int, t.rows));
        throw Oops{"'" + f + "' : no matching overloaded function found"};
    }

    // ---- statements ------------------------------------------------------------------------

    void put(const string& s) { text_ += before_ + s, before_.clear(); }

    string initial(const Type& t) {  // after "="
        if (take("{")) {
            string s = "{";
            Type one = t;
            if (!one.dims.empty()) one.dims.erase(one.dims.begin());
            while (!is("}")) {
                s += (s.size() > 1 ? ", " : "") + initial(one);
                if (!take(",")) break;
            }
            want("}");
            return s + "}";
        }
        return assignment().s;
    }
    int hiding_ = 0;
    void declaration(const Qualifiers& q, const Type& base, bool global) {
        if (take(";")) return;  // a struct alone
        do {
            Type t = base;
            // "vec3 n = normalize(n)" means the n outside on the right: one that hides another gets a name of its own.
            const string n = name(), as = n + "_" + (!global && look(n) ? to_string(++hiding_) + "_" : "");
            sizes(&t);
            string value;
            std::optional<long long> known;
            if (take("=")) {
                if (is("{")) value = initial(t);
                else {
                    const Expression e = assignment();
                    if (!t.dims.empty() && !t.dims[0]) t.dims[0] = e.t.dims.empty() ? 0 : e.t.dims[0];
                    value = e.s;
                    if (q.constant && t.scalar() && t.base != Base::Float) known = e.known;
                }
            }
            define(n, t, as, known);
            const string pre = global ? q.constant ? "static const " : "static " : q.constant ? "const " : "";
            put(pre + declare(t, as) + " = " + (value.empty() ? zero(t) : value) + ";\n");
        } while (take(","));
        want(";");
    }
    void block() {
        put("{\n");
        push();
        while (!take("}")) {
            if (tok().kind == Token::End) throw Oops{"syntax error, unexpected end of file"};
            statement();
        }
        pop();
        put("}\n");
    }
    bool declares() const { return is("const") || is("highp") || is("mediump") || is("lowp") || is("precise") || (type_ahead() && !is("(", 1) && !(is("[", 1) && array_made())); }
    bool array_made() const {  // vec2[3](...) as an expression
        size_t i = 1;
        while (is("[", i)) {
            while (!is("]", i) && tok(i).kind != Token::End) ++i;
            ++i;
        }
        return is("(", i);
    }
    void statement() {
        if (take("{")) return block();
        if (take(";")) return;
        if (declares()) {
            const Qualifiers q = qualifiers();
            return declaration(q, type(), false);
        }
        if (take("if")) {
            want("(");
            const Expression c = expression();
            want(")");
            put("if (" + c.s + ") {\n");
            push(), statement(), pop();
            put("}\n");
            if (take("else")) {
                put("else {\n");
                push(), statement(), pop();
                put("}\n");
            }
            return;
        }
        if (take("for")) {
            want("(");
            push();
            put("{\n");  // the variable is the loop's alone
            if (!take(";")) {
                if (declares()) {
                    const Qualifiers q = qualifiers();
                    declaration(q, type(), false);
                } else {
                    const Expression e = expression();
                    want(";");
                    put(e.s + ";\n");
                }
            }
            const string c = is(";") ? "" : expression().s;
            want(";");
            const string n = is(")") ? "" : expression().s;
            want(")");
            put("for (; " + c + "; " + n + ") {\n");
            push(), statement(), pop();
            put("}\n}\n");
            return pop();
        }
        if (take("while")) {
            want("(");
            const Expression c = expression();
            want(")");
            put("while (" + c.s + ") {\n");
            push(), statement(), pop();
            return put("}\n");
        }
        if (take("do")) {
            put("do {\n");
            push(), statement(), pop();
            want("while"), want("(");
            const Expression c = expression();
            want(")"), want(";");
            return put("} while (" + c.s + ");\n");
        }
        if (take("switch")) {
            want("(");
            const Expression c = expression();
            want(")"), want("{");
            put("switch (" + c.s + ") {\n");
            push();
            while (!take("}")) {
                if (take("case")) {
                    const Expression v = expression();
                    want(":");
                    put("case " + v.s + ":\n");
                } else if (take("default")) want(":"), put("default:\n");
                else statement();
            }
            pop();
            return put("}\n");
        }
        for (const char* s : {"break", "continue", "discard"})
            if (take(s)) return want(";"), put(string(s) + ";\n");
        if (take("return")) {
            if (take(";")) return put("return;\n");
            const Expression e = expression();
            want(";");
            return put("return " + (returns_.number() && e.t != returns_ ? cast(e, returns_) : e.s) + ";\n");
        }
        const Expression e = expression();
        want(";");
        put(e.s + ";\n");
    }

    void function(const Type& result, const string& n) {
        Function f;
        f.result = result;
        string s = out_.stage == Stage::Geometry ? "inout STREAM to_stream" : "", first;
        push();
        want("(");
        if (is("void") && is(")", 1)) ++at_;
        while (!is(")")) {
            const Qualifiers q = qualifiers();
            Type t = type();
            string a = "unnamed" + to_string(f.args.size());
            if (tok().kind == Token::Name) a = name();
            sizes(&t);
            const string as = a + "_";
            f.args.push_back(t), f.writes.push_back(q.out || q.inout);
            if (!s.empty()) s += ", ";
            if (t.base == Base::Sampler) s += texture_type(t) + " " + as + brackets(t) + ", " + (shadow(t) ? "SamplerComparisonState " : "SamplerState ") + as + "s" + brackets(t) + ", int " + as + "w" + brackets(t);
            else s += (q.inout ? "inout " : q.out ? "out " : "") + declare(t, as);
            define(a, t, as);
            if (q.out && !q.inout) first += as + " = " + zero(t) + ";\n";  // OpenGL lets a function leave it unset or read it
            if (!take(",")) break;
        }
        want(")");
        auto& all = functions_[n];
        if (std::none_of(all.begin(), all.end(), [&](auto& o) { return o.args == f.args; })) all.push_back(f);
        const string head = hlsl(result) + " " + n + "_(" + s + ")";
        if (take(";")) put(head + ";\n");
        else {
            returns_ = result;
            put(head + " {\n" + first);
            push();
            want("{");
            while (!take("}")) {
                if (tok().kind == Token::End) throw Oops{"syntax error, unexpected end of file"};
                statement();
            }
            pop();
            if (result.base != Base::Void) put("return " + zero(result) + ";\n");
            put("}\n");
        }
        pop();
    }

    static void numbers(const string& s, vector<double>* to) {  // the literals of a uniform's first value
        for (size_t i = 0; i < s.size();) {
            if (s.compare(i, 4, "true") == 0) { to->push_back(1), i += 4; continue; }
            if (s.compare(i, 5, "false") == 0) { to->push_back(0), i += 5; continue; }
            if (isalpha(Byte(s[i])) || s[i] == '_') { while (i < s.size() && (isalnum(Byte(s[i])) || s[i] == '_')) ++i; continue; }
            if (isdigit(Byte(s[i])) || s[i] == '.') {
                char* e;
                const double v = strtod(s.c_str() + i, &e);
                size_t b = i;
                while (b && (s[b - 1] == ' ' || s[b - 1] == '(')) --b;
                to->push_back(b && s[b - 1] == '-' ? -v : v);
                i = std::max<size_t>(e - s.c_str(), i + 1);
                continue;
            }
            ++i;
        }
    }

    void global() {
        if (take(";")) return;
        if (take("precision")) {
            while (!take(";")) ++at_;
            return;
        }
        const size_t start = at_;
        const Qualifiers q = qualifiers();
        if (at_ != start && take(";")) {  // layout(...) in;
            if (!q.primitive.empty()) (q.in ? out_.from : out_.to) = q.primitive;
            if (q.most) out_.most = q.most;
            return;
        }
        const bool corners = out_.stage == Stage::Geometry && q.in;
        auto again = [](const auto& all, const string& n) { return std::any_of(all.begin(), all.end(), [&](auto& x) { return x.name == n; }); };  // another text of this stage has it too
        if (at_ != start && tok().kind == Token::Name && look(tok().s) && (is(";", 1) || is(",", 1))) {  // invariant gl_Position;
            while (!take(";")) ++at_;
            return;
        }
        if (tok().kind == Token::Name && !is("struct") && is("{", 1) && (q.uniform || q.in || q.out)) {
            Block b;
            b.name = name(), b.binding = q.binding;
            b.members = members(q.row_major);
            if (tok().kind == Token::Name) b.instance = name();
            if (b.name == "gl_PerVertex") {  // it is known
                Type t;
                sizes(&t);
                return want(";");
            }
            if (corners) {
                Type t;
                sizes(&t);
                want(";");
                if (t.dims.size() != 1 || b.instance.empty()) throw Oops{"'" + b.name + "' : what goes into a geometry shader is an array"};
                if (again(out_.in, b.name + "." + b.members[0].name)) return define(b.instance, Type{Base::Struct, 1, 1, structs_[b.name + "_in"], "", {out_.corners}}, b.instance + "_");
                Struct s;
                s.name = b.name + "_in", s.members = b.members, s.size = lay_out(s.members);
                t.base = Base::Struct, t.of = structs_[s.name] = int(out_.structs.size()), t.dims = {out_.corners};
                out_.structs.push_back(s);
                const string as = b.instance + "_";
                for (auto& m : b.members) {
                    Variable v;
                    v.name = b.name + "." + m.name, v.type = m.type, v.flat = q.flat, v.before = as, v.after = "." + m.name + "_";
                    out_.in.push_back(v);
                }
                put("static " + declare(t, as) + " = " + zero(t) + ";\n");
                return define(b.instance, t, as);
            }
            if (is("[")) throw Oops{"'" + b.name + "' : arrays of blocks are not supported"};
            want(";");
            if (q.uniform) {
                b.size = lay_out(b.members);
                const bool known = again(out_.blocks, b.name);
                if (b.instance.empty()) for (auto& m : b.members) define(m.name, m.type, m.name + "_");
                else define(b.instance, Type{}, b.instance, {}, true);
                if (!known) out_.blocks.push_back(b);
                return;
            }
            // From stage to stage: one variable for each member.
            for (auto& m : b.members) {
                Variable v;
                v.name = b.name + "." + m.name, v.type = m.type, v.flat = q.flat;
                const string as = (b.instance.empty() ? "" : b.instance + "_") + m.name + "_";
                if (b.instance.empty()) define(m.name, m.type, as);
                if (again(q.in ? out_.in : out_.out, v.name)) continue;
                (q.in ? out_.in : out_.out).push_back(v);
                put("static " + declare(m.type, as) + " = " + zero(m.type) + ";\n");
                put("#define " + key(v.name) + " " + as + "\n");
            }
            if (!b.instance.empty()) {
                define(b.instance, Type{}, b.instance, {}, true);
                Block seen = b;
                seen.name.clear();  // only for its members' names
                out_.blocks.push_back(seen);
            }
            return;
        }
        const Type t = type();
        if (tok().kind == Token::Name && is("(", 1)) {
            const string n = name();
            return function(t, n);
        }
        if (!q.in && !q.out && !q.uniform) return declaration(q, t, true);
        do {
            Variable v;
            v.name = name(), v.type = t, v.location = q.location, v.flat = q.flat, v.centroid = q.centroid, v.noperspective = q.noperspective, v.index = q.index;
            sizes(&v.type);
            if (corners && !v.type.dims.empty()) v.type.dims[0] = out_.corners;
            const string as = v.name + "_";
            if (take("=")) numbers(is("{") ? initial(v.type) : assignment().s, &v.value);
            if (v.name.compare(0, 3, "gl_") == 0) continue;  // gl_ClipDistance with a size
            define(v.name, v.type, as);
            auto& all = q.uniform ? v.type.base == Base::Sampler ? out_.samplers : out_.uniforms : q.in ? out_.in : out_.out;
            if (again(all, v.name)) continue;
            if (q.uniform) all.push_back(v);
            else if (corners) {
                if (v.type.dims.empty()) throw Oops{"'" + v.name + "' : what goes into a geometry shader is an array"};
                put("static " + declare(v.type, as) + " = " + zero(v.type) + ";\n");
                v.type.dims.erase(v.type.dims.begin()), v.before = as;
                all.push_back(v);
            } else {
                all.push_back(v);
                put("static " + declare(v.type, as) + " = " + zero(v.type) + ";\n#define " + key(v.name) + " " + as + "\n");
            }
        } while (take(","));
        want(";");
    }

public:
    static string key(string n) {  // how the stage's end finds a variable
        for (char& c : n) if (c == '.') c = '_';
        return "AT_" + n;
    }
};

// resizeCxR(m): a matrix made of any other. What the other does not have is of the identity.
string resizes() {
    string s;
    for (int n = 0; n < 81; ++n) {
        const int c = n / 27 + 2, r = n / 9 % 3 + 2, had_c = n / 3 % 3 + 2, had_r = n % 3 + 2;
        const string to = "float" + to_string(c) + "x" + to_string(r);
        string parts;
        for (int i = 0; i < c; ++i)
            for (int k = 0; k < r; ++k)
                parts += string(parts.empty() ? "" : ", ") + (i < had_c && k < had_r ? "m._m" + to_string(i) + to_string(k) : i == k ? "1" : "0");
        s += to + " resize" + to_string(c) + "x" + to_string(r) + "(float" + to_string(had_c) + "x" + to_string(had_r) + " m) { return " + to + "(" + parts + "); }\n";
    }
    return s;
}

const char kHelpers[] = R"(#pragma pack_matrix(row_major)
#pragma warning(disable : 3078 3206 3556 3557 3571 4000 4008)
#ifdef NO_GRADIENTS
#define SAMPLE(t, s, p) t.SampleLevel(s, p, 0)
#define SAMPLE_AT(t, s, p, o) t.SampleLevel(s, p, 0, o)
#else
#define SAMPLE(t, s, p) t.Sample(s, p)
#define SAMPLE_AT(t, s, p, o) t.Sample(s, p, o)
#endif
float gl_mod(float x, float y) { return x - y * floor(x / y); }
float2 gl_mod(float2 x, float2 y) { return x - y * floor(x / y); }
float3 gl_mod(float3 x, float3 y) { return x - y * floor(x / y); }
float4 gl_mod(float4 x, float4 y) { return x - y * floor(x / y); }
#define EACH(T) T gl_asinh(T x) { return log(x + sqrt(x * x + 1)); } T gl_acosh(T x) { return log(x + sqrt(x * x - 1)); } T gl_atanh(T x) { return 0.5 * log((1 + x) / (1 - x)); }
EACH(float) EACH(float2) EACH(float3) EACH(float4)
float2x2 gl_inverse(float2x2 m) { return float2x2(m._m11, -m._m01, -m._m10, m._m00) / determinant(m); }
float3x3 gl_inverse(float3x3 m) {
    float3 a = cross(m[1], m[2]), b = cross(m[2], m[0]), c = cross(m[0], m[1]);
    return transpose(float3x3(a, b, c)) / dot(m[0], a);
}
float4x4 gl_inverse(float4x4 m) {
    float s0 = m._m00 * m._m11 - m._m10 * m._m01, s1 = m._m00 * m._m12 - m._m10 * m._m02, s2 = m._m00 * m._m13 - m._m10 * m._m03;
    float s3 = m._m01 * m._m12 - m._m11 * m._m02, s4 = m._m01 * m._m13 - m._m11 * m._m03, s5 = m._m02 * m._m13 - m._m12 * m._m03;
    float c5 = m._m22 * m._m33 - m._m32 * m._m23, c4 = m._m21 * m._m33 - m._m31 * m._m23, c3 = m._m21 * m._m32 - m._m31 * m._m22;
    float c2 = m._m20 * m._m33 - m._m30 * m._m23, c1 = m._m20 * m._m32 - m._m30 * m._m22, c0 = m._m20 * m._m31 - m._m30 * m._m21;
    float4x4 r = {m._m11 * c5 - m._m12 * c4 + m._m13 * c3, -m._m01 * c5 + m._m02 * c4 - m._m03 * c3, m._m31 * s5 - m._m32 * s4 + m._m33 * s3, -m._m21 * s5 + m._m22 * s4 - m._m23 * s3,
                  -m._m10 * c5 + m._m12 * c2 - m._m13 * c1, m._m00 * c5 - m._m02 * c2 + m._m03 * c1, -m._m30 * s5 + m._m32 * s2 - m._m33 * s1, m._m20 * s5 - m._m22 * s2 + m._m23 * s1,
                  m._m10 * c4 - m._m11 * c2 + m._m13 * c0, -m._m00 * c4 + m._m01 * c2 - m._m03 * c0, m._m30 * s4 - m._m31 * s2 + m._m33 * s0, -m._m20 * s4 + m._m21 * s2 - m._m23 * s0,
                  -m._m10 * c3 + m._m11 * c1 - m._m12 * c0, m._m00 * c3 - m._m01 * c1 + m._m02 * c0, -m._m30 * s3 + m._m31 * s1 - m._m32 * s0, m._m20 * s3 - m._m21 * s1 + m._m22 * s0};
    return r / (s0 * c5 - s1 * c4 + s2 * c3 + s3 * c2 - s4 * c1 + s5 * c0);
}
#define PUTS(T) \
T put(inout T##2 v, int i, T x) { v = int2(0, 1) == i ? x.xx : v; return x; } \
T put(inout T##3 v, int i, T x) { v = int3(0, 1, 2) == i ? x.xxx : v; return x; } \
T put(inout T##4 v, int i, T x) { v = int4(0, 1, 2, 3) == i ? x.xxxx : v; return x; }
PUTS(float) PUTS(int) PUTS(uint) PUTS(bool)
#define PUTM(R) \
float##R put(inout float2x##R m, int i, float##R x) { if (i == 0) m[0] = x; else m[1] = x; return x; } \
float##R put(inout float3x##R m, int i, float##R x) { if (i == 0) m[0] = x; else if (i == 1) m[1] = x; else m[2] = x; return x; } \
float##R put(inout float4x##R m, int i, float##R x) { if (i == 0) m[0] = x; else if (i == 1) m[1] = x; else if (i == 2) m[2] = x; else m[3] = x; return x; }
PUTM(2) PUTM(3) PUTM(4)
#define SIZES(T) \
int size1D(Texture1D<T> t, int l) { uint w, n; t.GetDimensions(l, w, n); return w; } \
int2 size2D(Texture2D<T> t, int l) { uint w, h, n; t.GetDimensions(l, w, h, n); return int2(w, h); } \
int2 size2D(Texture2D<T> t) { return size2D(t, 0); } \
int2 sizeCube(TextureCube<T> t, int l) { uint w, h, n; t.GetDimensions(l, w, h, n); return int2(w, h); } \
int3 size3D(Texture3D<T> t, int l) { uint w, h, d, n; t.GetDimensions(l, w, h, d, n); return int3(w, h, d); } \
int3 size2DArray(Texture2DArray<T> t, int l) { uint w, h, d, n; t.GetDimensions(l, w, h, d, n); return int3(w, h, d); } \
int2 size1DArray(Texture1DArray<T> t, int l) { uint w, d, n; t.GetDimensions(l, w, d, n); return int2(w, d); } \
int3 sizeCubeArray(TextureCubeArray<T> t, int l) { uint w, h, d, n; t.GetDimensions(l, w, h, d, n); return int3(w, h, d); } \
int2 size2DMS(Texture2DMS<T> t) { uint w, h, n; t.GetDimensions(w, h, n); return int2(w, h); } \
int3 size2DMSArray(Texture2DMSArray<T> t) { uint w, h, d, n; t.GetDimensions(w, h, d, n); return int3(w, h, d); } \
T nearest(Texture1D<T> t, float p, float l, int o) { int s = size1D(t, l); return t.Load(int2(clamp(int(floor(p * s)) + o, 0, s - 1), l)); } \
T nearest(Texture2D<T> t, float2 p, float l, int2 o) { int2 s = size2D(t, l); return t.Load(int3(clamp(int2(floor(p * s)) + o, 0, s - 1), l)); } \
T nearest(Texture3D<T> t, float3 p, float l, int3 o) { int3 s = size3D(t, l); return t.Load(int4(clamp(int3(floor(p * s)) + o, 0, s - 1), l)); } \
T nearest(Texture1DArray<T> t, float2 p, float l, int o) { int2 s = size1DArray(t, l); return t.Load(int3(clamp(int2(floor(p.x * s.x) + o, floor(p.y + 0.5)), 0, s - 1), l)); } \
T nearest(Texture2DArray<T> t, float3 p, float l, int2 o) { int3 s = size2DArray(t, l); return t.Load(int4(clamp(int3(floor(p.xy * s.xy) + o, floor(p.z + 0.5)), 0, s - 1), l)); } \
int sizeBuffer(Buffer<T> t) { uint w; t.GetDimensions(w); return w; }
SIZES(float4) SIZES(int4) SIZES(uint4)
cbuffer Driver : register(b13) { int first_vertex; float drawn_size; float2 window_size; float4 clip_on[2]; uint4 swizzles[16]; };
#ifdef SWIZZLED
#define PICKS(T, U) U pick_part(T v, uint s) { return s < 4 ? v[s] : (U)(s - 4); } T pick_parts(T v, uint4 s) { return T(pick_part(v, s.x), pick_part(v, s.y), pick_part(v, s.z), pick_part(v, s.w)); }
PICKS(float4, float) PICKS(int4, int) PICKS(uint4, uint)
#define SWIZZLE(n, v) pick_parts(v, swizzles[n])
#else
#define SWIZZLE(n, v) v
#endif
)";

struct Old { const char* name; int rows, cols, dim; };
const Old kOldUniforms[] = {
    {"gl_ModelViewMatrix", 4, 4, 0}, {"gl_ProjectionMatrix", 4, 4, 0}, {"gl_ModelViewProjectionMatrix", 4, 4, 0}, {"gl_ModelViewMatrixInverse", 4, 4, 0},
    {"gl_ProjectionMatrixInverse", 4, 4, 0}, {"gl_ModelViewProjectionMatrixInverse", 4, 4, 0}, {"gl_ModelViewMatrixTranspose", 4, 4, 0}, {"gl_ProjectionMatrixTranspose", 4, 4, 0},
    {"gl_ModelViewProjectionMatrixTranspose", 4, 4, 0}, {"gl_ModelViewMatrixInverseTranspose", 4, 4, 0}, {"gl_NormalMatrix", 3, 3, 0}, {"gl_TextureMatrix", 4, 4, 8}};
// Attributes before OpenGL 3 have these places, which are also theirs in NVIDIA's old scheme, so that glVertex is attribute 0.
struct OldIn { const char* name; int rows, place; };
const OldIn kOldIn[] = {{"gl_Vertex", 4, 0}, {"gl_Normal", 3, 2}, {"gl_Color", 4, 3}, {"gl_SecondaryColor", 4, 4}, {"gl_FogCoord", 1, 5},
                        {"gl_MultiTexCoord0", 4, 8}, {"gl_MultiTexCoord1", 4, 9}, {"gl_MultiTexCoord2", 4, 10}, {"gl_MultiTexCoord3", 4, 11},
                        {"gl_MultiTexCoord4", 4, 12}, {"gl_MultiTexCoord5", 4, 13}, {"gl_MultiTexCoord6", 4, 14}, {"gl_MultiTexCoord7", 4, 15}};
struct OldBetween { const char *out, *in; int rows, dim; };
const OldBetween kOldBetween[] = {{"gl_FrontColor", "gl_Color", 4, 0}, {"gl_FrontSecondaryColor", "gl_SecondaryColor", 4, 0}, {"gl_TexCoord", "gl_TexCoord", 4, 8}, {"gl_FogFragCoord", "gl_FogFragCoord", 1, 0}};

string register_place(int offset) {
    static const char* const part[] = {"", ".y", ".z", ".w"};
    return "packoffset(c" + to_string(offset / 16) + part[offset % 16 / 4] + ")";
}

}  // namespace

int std140(const vector<Struct>& structs, const Type& t, int* align) {
    if (!t.dims.empty()) {
        Type one = t;
        one.dims.clear();
        int count = 1;
        for (int d : t.dims) count *= d;
        const int size = (std140(structs, one, align) + 15) / 16 * 16;
        *align = 16;
        return size * count;
    }
    if (t.base == Base::Struct) return *align = 16, structs[t.of].size;
    if (t.cols > 1) return *align = 16, t.cols * 16;
    *align = t.rows == 1 ? 4 : t.rows == 2 ? 8 : 16;
    return t.rows * 4;
}

Shader translate(Stage stage, int version, const string& text) { return Parser(stage, version, text).run(); }

Linked link(const Shader& v, const Shader* g, const Shader& f, const Wishes& wishes, bool no_gradients) {
    Linked l;
    auto fail = [&](const string& s) { l.error = s + "\n"; return l; };
    if (!v.error.empty() || !f.error.empty() || (g && !g->error.empty())) return fail("ERROR: a shader has not been compiled");
    const vector<const Shader*> stages = g ? vector<const Shader*>{&v, g, &f} : vector<const Shader*>{&v, &f};
    auto uses = [](const Shader& s, const char* n) { return s.uses.count(n) != 0; };

    std::function<void(const Shader&, const string&, Type, int, bool, int)> leaves = [&](const Shader& s, const string& name, Type t, int offset, bool row_major, int block) {
        int align;
        Type one = t;
        one.dims.clear();
        const int size = std140(s.structs, one, &align), stride = (size + 15) / 16 * 16;
        if (t.base == Base::Struct || t.dims.size() > 1) {
            const int n = t.dims.empty() ? 1 : t.dims[0];
            Type inner = t;
            int step = stride;
            if (!t.dims.empty()) {
                inner.dims.erase(inner.dims.begin());
                for (int d : inner.dims) step *= d;
            }
            for (int i = 0; i < n; ++i) {
                const string at = name + (t.dims.empty() ? "" : "[" + to_string(i) + "]");
                if (!t.dims.empty()) leaves(s, at, inner, offset + i * step, row_major, block);
                else for (const Member& m : s.structs[t.of].members) leaves(s, at + "." + m.name, m.type, offset + m.offset, m.row_major, block);
            }
            return;
        }
        Leaf f;
        f.name = name, f.type = one, f.array = !t.dims.empty(), f.count = f.array ? t.dims[0] : 1, f.offset = offset, f.stride = stride, f.row_major = row_major, f.block = block;
        l.leaves.push_back(f);
    };

    // Uniforms: one buffer for all.
    std::map<string, int> known;
    int at = 0;
    auto uniform = [&](const Shader& s, const Variable& u) {
        if (auto i = known.find(u.name); i != known.end()) {
            const Type &a = l.uniforms[i->second].type, &b = u.type;
            return a.base == b.base && a.rows == b.rows && a.cols == b.cols && a.dims == b.dims;
        }
        int align;
        Place p;
        p.name = u.name, p.type = u.type, p.value = u.value;
        p.size = std140(s.structs, u.type, &align);
        p.offset = at = (at + align - 1) / align * align;
        at += p.size;
        known[u.name] = int(l.uniforms.size());
        l.uniforms.push_back(p);
        leaves(s, u.name, u.type, p.offset, false, -1);
        return true;
    };
    for (const Shader* s : stages) {
        for (const Variable& u : s->uniforms)
            if (!uniform(*s, u)) return fail("ERROR: '" + u.name + "' has different types in the shaders");
        for (const Old& o : kOldUniforms)
            if (uses(*s, o.name)) {
                Variable u;
                u.name = o.name, u.type = number(Base::Float, o.rows, o.cols);
                if (o.dim) u.type.dims = {o.dim};
                uniform(*s, u);
            }
    }
    l.uniform_bytes = (at + 15) / 16 * 16;

    // Pictures and blocks.
    std::map<string, int> samplers, blocks;
    int next = 0;
    for (const Shader* s : stages) {
        for (const Variable& u : s->samplers)
            if (!samplers.count(u.name)) {
                Variable x = u;
                x.location = samplers[u.name] = next;
                next += u.type.dims.empty() ? 1 : u.type.dims[0];
                l.samplers.push_back(x);
            }
        for (const Block& b : s->blocks)
            if (!b.name.empty() && !blocks.count(b.name)) {
                Block x = b;
                x.binding = int(l.blocks.size()) + 1;
                blocks[b.name] = x.binding;
                l.blocks.push_back(x);
                for (const Member& m : b.members)
                    leaves(*s, (b.instance.empty() ? "" : b.name + ".") + m.name, m.type, m.offset, m.row_major, x.binding - 1);
            }
    }
    if (next > 16) return fail("ERROR: more than 16 samplers");
    if (blocks.size() > 12) return fail("ERROR: more than 12 uniform blocks");

    auto beginning = [&](const Shader& s) {
        string t = string(no_gradients ? "#define NO_GRADIENTS\n" : "") + kHelpers;
        if (s.body.find("resize") != string::npos) t += resizes();
        std::set<string> left_out;  // too large for Direct3D: whoever declares such a one for storage buffers does not use it here
        for (const Struct& x : s.structs) {
            if (std::any_of(x.members.begin(), x.members.end(), [&](const Member& m) {
                    double n = 1;
                    for (int d : m.type.dims) n *= d;
                    return n > 65536 || (m.type.base == Base::Struct && left_out.count(s.structs[m.type.of].name));
                })) {
                left_out.insert(x.name);
                continue;
            }
            t += "struct " + x.name + "_ {\n" + fields(s.structs, x.members, x.size) + "};\n";
            string a, b;
            for (const Member& m : x.members) {
                a += (a.empty() ? "" : ", ") + plain(s.structs, m.type) + " " + m.name + "_" + brackets(m.type);
                b += "    r." + m.name + "_ = " + m.name + "_;\n";
            }
            t += x.name + "_ make_" + x.name + "(" + a + ") {\n    " + x.name + "_ r = (" + x.name + "_)0;\n" + b + "    return r;\n}\n";
        }
        string u;
        auto one = [&](const string& n, const Type& type, const string& as) {
            u += "    " + plain(s.structs, type) + " " + as + brackets(type) + " : " + register_place(l.uniforms[known[n]].offset) + ";\n";
        };
        for (const Variable& x : s.uniforms) one(x.name, x.type, x.name + "_");
        for (const Old& o : kOldUniforms)
            if (uses(s, o.name)) one(o.name, l.uniforms[known[o.name]].type, o.name);
        if (!u.empty()) t += "cbuffer Uniforms : register(b0) {\n" + u + "};\n";
        for (const Block& b : s.blocks) {
            if (b.name.empty()) continue;
            t += "cbuffer " + b.name + "_block : register(b" + to_string(blocks[b.name]) + ") {\n";
            for (const Member& m : b.members)
                t += string("    ") + (m.row_major ? "column_major " : "") + plain(s.structs, m.type) + " " + (b.instance.empty() ? "" : b.instance + "_") + m.name + "_" + brackets(m.type) + " : " +
                     register_place(m.offset) + ";\n";
            t += "};\n";
        }
        for (const Variable& x : s.samplers) {
            const string n = to_string(samplers[x.name]);
            t += texture_type(x.type) + " " + x.name + "_" + brackets(x.type) + " : register(t" + n + ");\n";
            t += (shadow(x.type) ? "SamplerComparisonState " : "SamplerState ") + x.name + "_s" + brackets(x.type) + " : register(s" + n + ");\n";
            string each = n;
            for (int k = 1; !x.type.dims.empty() && k < x.type.dims[0]; ++k) each += ", " + to_string(samplers[x.name] + k);
            t += "static const int " + x.name + "_w" + brackets(x.type) + " = " + (x.type.dims.empty() ? each : "{" + each + "}") + ";\n";
        }
        return t;
    };
    auto global = [](string& t, const char* type, const char* name, int dim = 0) {
        t += string("static ") + type + " " + name + (dim ? "[" + to_string(dim) + "]" : "") + " = (" + type + (dim ? "[" + to_string(dim) + "]" : "") + ")0;\n";
    };
    static const char* const floats[] = {"", "float", "float2", "float3", "float4"};

    // What goes from one stage to the next: in one order in both, with the position before all.
    struct Between { string declared, from, to; };  // to: @ is the number of the corner
    auto semantic = [](char kind, size_t n) { return string(1, kind) + char('A' + n / 26) + char('A' + n % 26) + "_"; };
    string wrong;
    auto connect = [&](const Shader& a, const Shader& b) {
        vector<Between> all;
        for (const Variable& i : b.in) {
            const Variable* o = nullptr;
            for (const Variable& x : a.out) if (x.name == i.name || (i.location >= 0 && x.location == i.location)) o = &x;
            if (!o) continue;  // it reads as zero
            if (o->type.base != i.type.base || o->type.rows != i.type.rows || o->type.cols != i.type.cols || o->type.dims != i.type.dims) wrong = i.name;
            const bool flat = i.flat || o->flat || i.type.base != Base::Float;
            const string n = "b" + to_string(all.size());
            all.push_back({string(flat ? "nointerpolation " : i.noperspective ? "noperspective " : i.centroid ? "centroid " : "") + plain(b.structs, i.type) + " " + n + brackets(i.type) + " : " + semantic('V', all.size()),
                           Parser::key(o->name), i.before.empty() ? Parser::key(i.name) : i.before + "[@]" + i.after});
        }
        return all;
    };
    const Shader& last = g ? *g : v;  // before the pictures
    vector<Between> between = connect(last, f), into = g ? connect(v, *g) : between;
    if (!wrong.empty()) return fail("ERROR: '" + wrong + "' has different types in the shaders");
    if (!g) {
        for (const OldBetween& o : kOldBetween)
            if (uses(v, o.out) && uses(f, o.in))
                between.push_back({string(floats[o.rows]) + " b" + to_string(between.size()) + (o.dim ? "[" + to_string(o.dim) + "]" : "") + " : " + semantic('V', between.size()), o.out, o.in});
        into = between;
    }
    const bool coordinate = uses(f, "gl_PointCoord"), numbered = uses(f, "gl_PrimitiveID"), cut = uses(last, "gl_ClipDistance");
    l.sized = uses(v, "gl_PointSize");
    // The end of the last stage before the pictures; the fragment shader only knows the first part.
    string more, write;
    if (coordinate) more += "    float2 point_at : POINTAT;\n", write += "    o.point_at = 0.5;\n";
    string shown = "    float4 position : SV_Position;\n";
    for (auto& b : between) shown += "    " + b.declared + ";\n";
    const string seen = "struct Between {\n" + shown + more + "};\n";
    for (const string& name : wishes.captured) {
        Captured c;
        c.name = name, c.semantic = semantic('X', l.captured.size());
        const size_t open = name.back() == ']' ? name.rfind('[') : string::npos;
        const string whole = name.substr(0, open);
        string from;
        if (whole == "gl_Position" || whole == "gl_PointSize") from = whole, c.type = number(Base::Float, whole == "gl_Position" ? 4 : 1);
        for (const Variable& o : last.out) if (o.name == whole) from = Parser::key(o.name), c.type = o.type;
        if (from.empty() || c.type.base == Base::Struct) return fail("ERROR: '" + name + "' cannot be captured: it is not written");
        if (open != string::npos && !c.type.dims.empty()) c.type.dims.clear(), from += name.substr(open);
        c.registers = c.type.cols, c.components = c.type.rows;
        for (int d : c.type.dims) c.registers *= d;
        const string n = "x" + to_string(l.captured.size());
        more += "    nointerpolation " + plain(last.structs, c.type) + " " + n + brackets(c.type) + " : " + c.semantic + ";\n", write += "    o." + n + " = " + from + ";\n";
        l.captured.push_back(c);
    }
    if (cut)
        for (int k = 0; k < 2; ++k) {
            const string n = to_string(k);
            more += "    float4 cut" + n + " : SV_ClipDistance" + n + ";\n", write += "    o.cut" + n + " = clip_on[" + n + "] * float4(";
            for (int i = 0; i < 4; ++i) write += (i ? ", gl_ClipDistance[" : "gl_ClipDistance[") + to_string(k * 4 + i) + "]";
            write += ");\n";
        }
    const string size = l.sized ? "    float size : SIZE;\n" : "";
    static const char* const turned = "    o.position = float4(gl_Position.x, -gl_Position.y, (gl_Position.z + gl_Position.w) * 0.5, gl_Position.w);\n";
    string pass = "struct Between {\n" + shown + more + size + "};\n";  // out of the vertex shader
    if (g) {
        pass = "struct Between {\n    float4 position : SV_Position;\n";
        for (auto& b : into) pass += "    " + b.declared + ";\n";
        pass += size + "};\n";
    }

    // The vertex shader.
    string t = beginning(v);
    global(t, "float4", "gl_Position"), global(t, "float", "gl_PointSize"), global(t, "int", "gl_VertexID"), global(t, "int", "gl_InstanceID"), global(t, "float4", "gl_ClipVertex");
    global(t, "float", "gl_ClipDistance", 8);
    for (const char* n : {"gl_FrontColor", "gl_BackColor", "gl_FrontSecondaryColor", "gl_BackSecondaryColor"}) global(t, "float4", n);
    global(t, "float4", "gl_TexCoord", 8), global(t, "float", "gl_FogFragCoord");
    for (const OldIn& o : kOldIn) global(t, floats[o.rows], o.name);
    t += v.body + "struct In {\n";
    string load;
    unsigned taken = 0;
    auto places = [](const Type& x) { int n = x.cols; for (int d : x.dims) n *= d; return n; };
    vector<Variable> inputs = v.in;
    for (auto& i : inputs) {
        if (auto b = wishes.attributes.find(i.name); i.location < 0 && b != wishes.attributes.end()) i.location = b->second;
        if (i.location >= 0) taken |= ((1u << places(i.type)) - 1) << i.location;
    }
    for (const OldIn& o : kOldIn) if (uses(v, o.name)) taken |= 1u << o.place;
    for (auto& i : inputs) {
        const int n = places(i.type);
        for (int p = 0; i.location < 0 && p + n <= 16; ++p)
            if (!(taken & ((1u << n) - 1) << p)) i.location = p, taken |= ((1u << n) - 1) << p;
        if (i.location < 0) return fail("ERROR: too many attributes");
        Type one = i.type;
        one.cols = 1, one.dims.clear();
        for (int k = 0; k < n; ++k) {
            const string a = "a" + to_string(i.location + k);
            t += "    " + plain(v.structs, one) + " " + a + " : ATTR" + to_string(i.location + k) + ";\n";
            const string to = Parser::key(i.name);
            string where;
            if (!i.type.dims.empty()) where = "[" + to_string(k / i.type.cols) + "]" + (i.type.cols > 1 ? "[" + to_string(k % i.type.cols) + "]" : "");
            else if (i.type.cols > 1) where = "[" + to_string(k) + "]";
            load += "    " + to + where + " = i." + a + ";\n";
        }
        l.attributes.push_back(i);
    }
    for (const OldIn& o : kOldIn)
        if (uses(v, o.name)) {
            t += string("    ") + floats[o.rows] + " a" + to_string(o.place) + " : ATTR" + to_string(o.place) + ";\n";
            load += string("    ") + o.name + " = i.a" + to_string(o.place) + ";\n";
            Variable x;
            x.name = o.name, x.type = number(Base::Float, o.rows), x.location = o.place;
            l.attributes.push_back(x);
        }
    t += "    uint vertex : SV_VertexID;\n    uint instance : SV_InstanceID;\n};\n" + pass;
    t += "Between main(In i) {\n    gl_VertexID = i.vertex + first_vertex;\n    gl_InstanceID = i.instance;\n" + load;
    t += string("    main_();\n    Between o;\n") + (g ? "    o.position = gl_Position;\n" : turned);
    for (size_t i = 0; i < into.size(); ++i) t += "    o.b" + to_string(i) + " = " + into[i].from + ";\n";
    if (!g) t += write;
    if (l.sized) t += "    o.size = gl_PointSize;\n";
    l.vertex = t + "    return o;\n}\n";

    if (g) {
        static const std::map<string, const char*> takes = {{"points", "point"}, {"lines", "line"}, {"lines_adjacency", "lineadj"}, {"triangles", "triangle"}, {"triangles_adjacency", "triangleadj"}};
        const auto take = takes.find(g->from);
        if (take == takes.end() || g->to.empty() || g->most < 1) return fail("ERROR: a geometry shader without its layouts");
        l.corners = g->corners;
        const string n = to_string(g->corners);
        t = beginning(*g) + pass + "struct After {\n" + shown + more + (numbered ? "    uint primitive : SV_PrimitiveID;\n" : "") + (uses(*g, "gl_Layer") ? "    uint layer : SV_RenderTargetArrayIndex;\n" : "") + "};\n";
        t += string("#define STREAM ") + (g->to == "points" ? "PointStream" : g->to == "line_strip" ? "LineStream" : "TriangleStream") + "<After>\nvoid emit_vertex(inout STREAM to_stream);\n";
        global(t, "float4", "gl_Position"), global(t, "float", "gl_PointSize"), global(t, "float", "gl_ClipDistance", 8);
        for (const char* k : {"gl_PrimitiveIDIn", "gl_PrimitiveID", "gl_Layer"}) global(t, "int", k);
        t += "static gl_PerVertex_ gl_in[" + n + "] = (gl_PerVertex_[" + n + "])0;\n" + g->body;
        t += string("void emit_vertex(inout STREAM to_stream) {\n    After o;\n") + turned;
        for (size_t i = 0; i < between.size(); ++i) t += "    o.b" + to_string(i) + " = " + between[i].from + ";\n";
        t += write;
        if (numbered) t += string("    o.primitive = ") + (uses(*g, "gl_PrimitiveID") ? "gl_PrimitiveID" : "gl_PrimitiveIDIn") + ";\n";
        if (uses(*g, "gl_Layer")) t += "    o.layer = gl_Layer;\n";
        t += "    to_stream.Append(o);\n}\n[maxvertexcount(" + to_string(g->most) + ")]\nvoid main(" + take->second + " Between i[" + n + "], uint primitive : SV_PrimitiveID, inout STREAM to_stream) {\n    gl_PrimitiveIDIn = primitive;\n";
        for (int k = 0; k < g->corners; ++k) {
            const string at = to_string(k);
            t += "    gl_in[" + at + "].gl_Position_ = i[" + at + "].position;\n";
            if (l.sized) t += "    gl_in[" + at + "].gl_PointSize_ = i[" + at + "].size;\n";
            for (size_t b = 0; b < into.size(); ++b) {
                string to = into[b].to;
                if (const size_t p = to.find('@'); p != string::npos) to.replace(p, 1, at);
                t += "    " + to + " = i[" + at + "].b" + to_string(b) + ";\n";
            }
        }
        l.geometry = t + "    main_(to_stream);\n}\n";
    } else {
        // Direct3D's points and lines are one pixel wide, so wider ones are made of two triangles.
        t = beginning(v) + pass + "struct Wide {\n" + shown + (coordinate ? "    float2 point_at : POINTAT;\n" : "") + (numbered ? "    uint primitive : SV_PrimitiveID;\n" : "") + "};\n";
        const string head = "[maxvertexcount(4)]\nvoid main(", body = string(", uint primitive : SV_PrimitiveID, inout TriangleStream<Wide> all) {\n    Wide o;\n") + (numbered ? "    o.primitive = primitive;\n" : "");
        string one, two;
        for (size_t i = 0; i < between.size(); ++i) one += "    o.b" + to_string(i) + " = i[0].b" + to_string(i) + ";\n", two += "        o.b" + to_string(i) + " = i[k >> 1].b" + to_string(i) + ";\n";
        l.points = t + head + "point Between i[1]" + body + one + "    const float2 r = " + (l.sized ? "(drawn_size > 0 ? drawn_size : i[0].size)" : "drawn_size") +
                   " / window_size * i[0].position.w;\n    [unroll] for (int k = 0; k < 4; ++k) {\n        const float2 at = float2(k & 1, k >> 1);\n        o.position = i[0].position;\n        o.position.xy += (at * 2 - 1) * r;\n" +
                   (coordinate ? "        o.point_at = at;\n" : "") + "        all.Append(o);\n    }\n}\n";
        l.lines = t + head + "line Between i[2]" + body + (coordinate ? "    o.point_at = 0.5;\n" : "") +
                  "    float4 p[2] = {i[0].position, i[1].position};\n    if (p[0].w <= 0 && p[1].w <= 0) return;\n"
                  "    if (p[0].w <= 0) p[0] = lerp(p[1], p[0], (p[1].w - 0.0001) / (p[1].w - p[0].w));\n    else if (p[1].w <= 0) p[1] = lerp(p[0], p[1], (p[0].w - 0.0001) / (p[0].w - p[1].w));\n"
                  "    const float2 d = abs((p[1].xy / p[1].w - p[0].xy / p[0].w) * window_size), r = (d.x >= d.y ? float2(0, 1) : float2(1, 0)) * drawn_size / window_size;\n"
                  "    [unroll] for (int k = 0; k < 4; ++k) {\n" + two + "        o.position = p[k >> 1];\n        o.position.xy += (k & 1 ? r : -r) * o.position.w;\n        all.Append(o);\n    }\n}\n";
    }

    // The fragment shader.
    t = beginning(f);
    global(t, "float4", "gl_FragCoord"), global(t, "bool", "gl_FrontFacing"), global(t, "float2", "gl_PointCoord"), global(t, "float", "gl_FragDepth"), global(t, "float4", "gl_FragColor");
    global(t, "float4", "gl_Color"), global(t, "float4", "gl_SecondaryColor"), global(t, "float4", "gl_FragData", 8), global(t, "float4", "gl_TexCoord", 8), global(t, "float", "gl_FogFragCoord");
    for (const char* n : {"gl_PrimitiveID", "gl_Layer"}) global(t, "int", n);
    global(t, "float", "gl_ClipDistance", 8);
    t += f.body + seen + "struct Out {\n";
    string store;
    unsigned used = 0;
    vector<Variable> outputs = f.out;
    for (auto& o : outputs) {
        if (auto w = wishes.outputs.find(o.name); o.location < 0 && w != wishes.outputs.end()) o.location = w->second & 255, o.index = w->second >> 8;
        if (o.location >= 0 && !o.index) used |= 1u << o.location;
        l.second = l.second || o.index;
    }
    for (auto& o : outputs) {
        for (int p = 0; o.location < 0 && p < 8; ++p) if (!(used & 1u << p)) o.location = p, used |= 1u << p;
        const int n = o.type.dims.empty() ? 1 : o.type.dims[0];
        Type one = o.type;
        one.dims.clear(), one.rows = 4;
        for (int k = 0; k < n; ++k) {
            const string place = to_string(o.index ? 1 : o.location + k), c = "c" + place, from = Parser::key(o.name) + (o.type.dims.empty() ? "" : "[" + to_string(k) + "]");
            t += "    " + plain(f.structs, one) + " " + c + " : SV_Target" + place + ";\n";
            store += "    o." + c + " = " + (o.type.rows == 4 ? from : plain(f.structs, one) + "(" + from + (o.type.rows == 1 ? ", 0, 0, 1)" : o.type.rows == 2 ? ", 0, 1)" : ", 1)")) + ";\n";
        }
        l.outputs.push_back(o);
    }
    if (outputs.empty()) {
        if (uses(f, "gl_FragData"))
            for (int k = 0; k < 8; ++k) t += "    float4 c" + to_string(k) + " : SV_Target" + to_string(k) + ";\n", store += "    o.c" + to_string(k) + " = gl_FragData[" + to_string(k) + "];\n";
        else t += "    float4 c0 : SV_Target0;\n", store += "    o.c0 = gl_FragColor;\n";
    }
    if (uses(f, "gl_FragDepth")) t += "    float depth : SV_Depth;\n", store += "    o.depth = gl_FragDepth;\n";
    t += string("};\nOut main(Between i, bool front : SV_IsFrontFace") + (numbered ? ", uint primitive : SV_PrimitiveID" : "") + ") {\n    gl_FragCoord = float4(i.position.xyz, 1 / i.position.w);\n    gl_FrontFacing = front;\n";
    if (numbered) t += "    gl_PrimitiveID = primitive;\n";
    if (coordinate) t += "    gl_PointCoord = i.point_at;\n";
    for (size_t i = 0; i < between.size(); ++i) t += "    " + between[i].to + " = i.b" + to_string(i) + ";\n";
    l.fragment = t + "    main_();\n    Out o;\n" + store + "    return o;\n}\n";
    return l;
}

}  // namespace glsl
