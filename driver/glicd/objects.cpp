// Buffers and vertex arrays.
#include "gl.hpp"

#include <string.h>

namespace gl {

ID3D11Buffer* Buffer::on_gpu(Device& d) {
    if (data.empty()) return nullptr;
    if (!gpu) {
        const bool aligned = (data.size() & 3) == 0;
        D3D11_BUFFER_DESC b{UINT(data.size() + 3) & ~3u, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER | D3D11_BIND_SHADER_RESOURCE, 0, 0, 0};
        const D3D11_SUBRESOURCE_DATA init{data.data(), 0, 0};
        if (FAILED(d.device->CreateBuffer(&b, aligned ? &init : nullptr, gpu.put()))) return nullptr;
        dirty_from = 0, dirty_to = aligned ? 0 : data.size();
    }
    if (dirty_from < dirty_to) {
        const bool all = dirty_from == 0 && dirty_to == data.size() && (data.size() & 3) == 0;
        const D3D11_BOX box{UINT(dirty_from), 0, 0, UINT(dirty_to), 1, 1};
        d.context->UpdateSubresource(gpu.get(), 0, all ? nullptr : &box, data.data() + dirty_from, 0, 0);
        dirty_from = dirty_to = 0;
    }
    return gpu.get();
}

namespace {

std::shared_ptr<Buffer>* place(Context& c, GLenum target) { return target == GL_ELEMENT_ARRAY_BUFFER ? &c.array->elements : &c.bound[target]; }
Buffer* bound(Context& c, GLenum target) {
    Buffer* b = place(c, target)->get();
    if (!b) c.fail(GL_INVALID_OPERATION);
    return b;
}

void APIENTRY GenBuffers(GLsizei n, GLuint* to) {
    NEED(c);
    for (GLsizei i = 0; i < n; ++i) c->share->buffers[to[i] = c->share->next++] = nullptr;
}
void APIENTRY DeleteBuffers(GLsizei n, const GLuint* names) {
    NEED(c);
    for (GLsizei i = 0; i < n; ++i) {
        auto b = c->share->buffers.find(names[i]);
        if (!names[i] || b == c->share->buffers.end()) continue;
        if (b->second) {
            for (auto& [target, at] : c->bound) if (at == b->second) at.reset();
            if (c->array->elements == b->second) c->array->elements.reset();
            for (auto& a : c->array->a) if (a.buffer == b->second) a.buffer.reset(), a.on = false;
            for (auto& r : c->uniform_ranges) if (r.buffer == b->second) r = {};
            for (auto& r : c->feedback_ranges) if (r.buffer == b->second) r = {};
        }
        c->share->buffers.erase(b);
    }
}
GLboolean APIENTRY IsBuffer(GLuint n) { NEED(c) 0; auto i = c->share->buffers.find(n); return i != c->share->buffers.end() && i->second; }
std::shared_ptr<Buffer> named(Context& c, GLuint n) {
    if (!n) return nullptr;
    auto& b = c.share->buffers[n];
    if (!b) b = std::make_shared<Buffer>(), c.share->next = std::max(c.share->next, n + 1);
    return b;
}
void APIENTRY BindBuffer(GLenum target, GLuint n) { NEED(c); *place(*c, target) = named(*c, n); }
void APIENTRY BindBufferRange(GLenum target, GLuint index, GLuint n, GLintptr offset, GLsizeiptr size) {
    NEED(c);
    const auto b = named(*c, n);
    c->bound[target] = b;
    if (target == GL_TRANSFORM_FEEDBACK_BUFFER) return index < 4 && !c->feedback.on ? void(c->feedback_ranges[index] = {b, size_t(offset), size_t(size)}) : c->fail(index < 4 ? GL_INVALID_OPERATION : GL_INVALID_VALUE);
    if (target != GL_UNIFORM_BUFFER) return;
    if (index >= 36) return c->fail(GL_INVALID_VALUE);
    c->uniform_ranges[index] = {b, size_t(offset), size_t(size)};
}
void APIENTRY BindBufferBase(GLenum target, GLuint index, GLuint n) { BindBufferRange(target, index, n, 0, 0); }

void APIENTRY BufferData(GLenum target, GLsizeiptr size, const void* data, GLenum usage) {
    NEED(c);
    Buffer* b = bound(*c, target);
    if (!b) return;
    if (size < 0) return c->fail(GL_INVALID_VALUE);
    if (b->data.size() != size_t(size)) {
        Lock l(*Device::get());
        b->gpu.reset();
        b->data.resize(size);
    }
    if (data) memcpy(b->data.data(), data, size);
    b->usage = usage, b->mapped = 0;
    b->dirty_from = 0, b->dirty_to = size;
}
void APIENTRY BufferSubData(GLenum target, GLintptr at, GLsizeiptr size, const void* data) {
    NEED(c);
    Buffer* b = bound(*c, target);
    if (!b) return;
    if (at < 0 || size < 0 || size_t(at + size) > b->data.size()) return c->fail(GL_INVALID_VALUE);
    memcpy(b->data.data() + at, data, size);
    b->touch(at, at + size);
}
void APIENTRY GetBufferSubData(GLenum target, GLintptr at, GLsizeiptr size, void* to) {
    NEED(c);
    Buffer* b = bound(*c, target);
    if (!b) return;
    if (at < 0 || size < 0 || size_t(at + size) > b->data.size()) return c->fail(GL_INVALID_VALUE);
    memcpy(to, b->data.data() + at, size);
}
void APIENTRY CopyBufferSubData(GLenum from, GLenum to, GLintptr a, GLintptr b, GLsizeiptr size) {
    NEED(c);
    Buffer *x = bound(*c, from), *y = bound(*c, to);
    if (!x || !y) return;
    if (a < 0 || b < 0 || size < 0 || size_t(a + size) > x->data.size() || size_t(b + size) > y->data.size()) return c->fail(GL_INVALID_VALUE);
    memmove(y->data.data() + b, x->data.data() + a, size);
    y->touch(b, b + size);
}
void* APIENTRY MapBufferRange(GLenum target, GLintptr at, GLsizeiptr size, GLbitfield how) {
    NEED(c) nullptr;
    Buffer* b = bound(*c, target);
    if (!b) return nullptr;
    if (b->mapped) return c->fail(GL_INVALID_OPERATION), nullptr;
    if (at < 0 || size <= 0 || size_t(at + size) > b->data.size()) return c->fail(GL_INVALID_VALUE), nullptr;
    b->mapped = how, b->map_at = at, b->map_size = size;
    return b->data.data() + at;
}
void* APIENTRY MapBuffer(GLenum target, GLenum how) {
    NEED(c) nullptr;
    Buffer* b = bound(*c, target);
    return b ? MapBufferRange(target, 0, b->data.size(), how == GL_READ_ONLY ? GL_MAP_READ_BIT : GL_MAP_WRITE_BIT) : nullptr;
}
void APIENTRY FlushMappedBufferRange(GLenum target, GLintptr at, GLsizeiptr size) {
    NEED(c);
    if (Buffer* b = bound(*c, target)) b->touch(b->map_at + at, std::min<size_t>(b->map_at + at + size, b->data.size()));
}
GLboolean APIENTRY UnmapBuffer(GLenum target) {
    NEED(c) 0;
    Buffer* b = bound(*c, target);
    if (!b) return 0;
    if (!b->mapped) return c->fail(GL_INVALID_OPERATION), 0;
    if (b->mapped & GL_MAP_WRITE_BIT && !(b->mapped & GL_MAP_FLUSH_EXPLICIT_BIT)) b->touch(b->map_at, b->map_at + b->map_size);
    b->mapped = 0;
    return 1;
}
void APIENTRY GetBufferParameteriv(GLenum target, GLenum what, GLint* to) {
    NEED(c);
    Buffer* b = bound(*c, target);
    if (!b) return;
    *to = what == GL_BUFFER_SIZE ? GLint(b->data.size()) : what == GL_BUFFER_USAGE ? GLint(b->usage) : what == GL_BUFFER_MAPPED ? b->mapped != 0 : 0;
}

void APIENTRY GetBufferParameteri64v(GLenum target, GLenum what, GLint64* to) {
    NEED(c);
    Buffer* b = bound(*c, target);
    if (!b) return;
    *to = what == GL_BUFFER_SIZE ? GLint64(b->data.size()) : what == GL_BUFFER_MAP_OFFSET ? GLint64(b->map_at) : what == GL_BUFFER_MAP_LENGTH ? GLint64(b->map_size) : what == GL_BUFFER_USAGE ? b->usage : what == GL_BUFFER_MAPPED ? b->mapped != 0 : 0;
}
void APIENTRY GetBufferPointerv(GLenum target, GLenum, void** to) {
    NEED(c);
    if (Buffer* b = bound(*c, target)) *to = b->mapped ? b->data.data() + b->map_at : nullptr;
}

// ---- vertices that are kept ----------------------------------------------------------------

void APIENTRY BeginTransformFeedback(GLenum mode) {
    NEED(c);
    if (mode != GL_POINTS && mode != GL_LINES && mode != GL_TRIANGLES) return c->fail(GL_INVALID_ENUM);
    if (c->feedback.on || !c->program || c->program->l.captured.empty()) return c->fail(GL_INVALID_OPERATION);
    const size_t n = c->program->apart_now ? c->program->l.captured.size() : 1;
    for (size_t i = 0; i < n; ++i) if (!c->feedback_ranges[i].buffer) return c->fail(GL_INVALID_OPERATION);
    Lock l(*Device::get());
    c->feedback = {}, c->feedback.on = true, c->feedback.mode = mode, c->feedback.program = c->program;
}
void APIENTRY EndTransformFeedback() {
    NEED(c);
    if (!c->feedback.on) return c->fail(GL_INVALID_OPERATION);
    Device& d = *Device::get();
    Lock l(d);
    // Buffers are always in memory too, so what the GPU has written comes back at once.
    for (int i = 0; i < 4; ++i) {
        ID3D11Buffer* from = c->feedback.to[i].get();
        const Range& r = c->feedback_ranges[i];
        if (!from || !r.buffer) continue;
        D3D11_BUFFER_DESC b;
        from->GetDesc(&b);
        b.Usage = D3D11_USAGE_STAGING, b.BindFlags = 0, b.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Com<ID3D11Buffer> here;
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(d.device->CreateBuffer(&b, nullptr, here.put()))) { c->fail(GL_OUT_OF_MEMORY); continue; }
        d.context->CopyResource(here.get(), from);
        if (FAILED(d.context->Map(here.get(), 0, D3D11_MAP_READ, 0, &m))) { c->fail(GL_OUT_OF_MEMORY); continue; }
        if (r.offset < r.buffer->data.size()) {
            const size_t n = std::min<size_t>(b.ByteWidth, r.buffer->data.size() - r.offset);
            memcpy(r.buffer->data.data() + r.offset, m.pData, n);
            r.buffer->touch(r.offset, r.offset + n);
        }
        d.context->Unmap(here.get(), 0);
    }
    c->feedback = {};
}

void APIENTRY GenVertexArrays(GLsizei n, GLuint* to) { NEED(c); for (GLsizei i = 0; i < n; ++i) c->arrays[to[i] = c->next_array++] = std::make_shared<VertexArray>(); }
void APIENTRY BindVertexArray(GLuint n) {
    NEED(c);
    auto i = c->arrays.find(n);
    if (n && i == c->arrays.end()) return c->fail(GL_INVALID_OPERATION);
    c->array = n ? i->second : c->no_array, c->array_name = n;
}
void APIENTRY DeleteVertexArrays(GLsizei n, const GLuint* names) {
    NEED(c);
    for (GLsizei i = 0; i < n; ++i) {
        if (names[i] && names[i] == c->array_name) BindVertexArray(0);
        c->arrays.erase(names[i]);
    }
}
GLboolean APIENTRY IsVertexArray(GLuint n) { NEED(c) 0; return c->arrays.count(n) != 0; }

void pointer(GLuint i, GLint size, GLenum type, bool normalized, bool integer, GLsizei stride, const void* at) {
    NEED(c);
    if (i >= 16 || stride < 0) return c->fail(GL_INVALID_VALUE);
    Attribute& a = c->array->a[i];
    a.size = size, a.type = type, a.normalized = normalized, a.integer = integer, a.stride = stride;
    a.pointer = static_cast<const u_char*>(at), a.buffer = c->bound[GL_ARRAY_BUFFER];
}
void APIENTRY VertexAttribPointer(GLuint i, GLint size, GLenum type, GLboolean n, GLsizei stride, const void* at) { pointer(i, size, type, n, false, stride, at); }
void APIENTRY VertexAttribIPointer(GLuint i, GLint size, GLenum type, GLsizei stride, const void* at) { pointer(i, size, type, false, true, stride, at); }
void APIENTRY EnableVertexAttribArray(GLuint i) { NEED(c); i < 16 ? void(c->array->a[i].on = true) : c->fail(GL_INVALID_VALUE); }
void APIENTRY DisableVertexAttribArray(GLuint i) { NEED(c); i < 16 ? void(c->array->a[i].on = false) : c->fail(GL_INVALID_VALUE); }
void APIENTRY VertexAttribDivisor(GLuint i, GLuint d) { NEED(c); i < 16 ? void(c->array->a[i].divisor = d) : c->fail(GL_INVALID_VALUE); }
void APIENTRY VertexAttrib4f(GLuint i, GLfloat x, GLfloat y, GLfloat z, GLfloat w) { NEED(c); if (i >= 16) return c->fail(GL_INVALID_VALUE); c->attribute[i] = {{x, y, z, w}}; }
void APIENTRY VertexAttrib3f(GLuint i, GLfloat x, GLfloat y, GLfloat z) { VertexAttrib4f(i, x, y, z, 1); }
void APIENTRY VertexAttrib2f(GLuint i, GLfloat x, GLfloat y) { VertexAttrib4f(i, x, y, 0, 1); }
void APIENTRY VertexAttrib1f(GLuint i, GLfloat x) { VertexAttrib4f(i, x, 0, 0, 1); }
void APIENTRY VertexAttrib4fv(GLuint i, const GLfloat* v) { VertexAttrib4f(i, v[0], v[1], v[2], v[3]); }
void APIENTRY VertexAttrib3fv(GLuint i, const GLfloat* v) { VertexAttrib4f(i, v[0], v[1], v[2], 1); }
void APIENTRY VertexAttrib2fv(GLuint i, const GLfloat* v) { VertexAttrib4f(i, v[0], v[1], 0, 1); }
void APIENTRY VertexAttrib1fv(GLuint i, const GLfloat* v) { VertexAttrib4f(i, v[0], 0, 0, 1); }
#define REAL(T, s)                                                                                                          \
    void APIENTRY VertexAttrib1##s(GLuint i, T x) { VertexAttrib4f(i, float(x), 0, 0, 1); }                                 \
    void APIENTRY VertexAttrib2##s(GLuint i, T x, T y) { VertexAttrib4f(i, float(x), float(y), 0, 1); }                     \
    void APIENTRY VertexAttrib3##s(GLuint i, T x, T y, T z) { VertexAttrib4f(i, float(x), float(y), float(z), 1); }         \
    void APIENTRY VertexAttrib4##s(GLuint i, T x, T y, T z, T w) { VertexAttrib4f(i, float(x), float(y), float(z), float(w)); } \
    void APIENTRY VertexAttrib1##s##v(GLuint i, const T* v) { VertexAttrib4f(i, float(v[0]), 0, 0, 1); }                    \
    void APIENTRY VertexAttrib2##s##v(GLuint i, const T* v) { VertexAttrib4f(i, float(v[0]), float(v[1]), 0, 1); }          \
    void APIENTRY VertexAttrib3##s##v(GLuint i, const T* v) { VertexAttrib4f(i, float(v[0]), float(v[1]), float(v[2]), 1); }
REAL(GLdouble, d) REAL(GLshort, s)
#undef REAL
#define FOUR(T, s) void APIENTRY VertexAttrib4##s##v(GLuint i, const T* v) { VertexAttrib4f(i, float(v[0]), float(v[1]), float(v[2]), float(v[3])); }
FOUR(GLdouble, d) FOUR(GLshort, s) FOUR(GLbyte, b) FOUR(GLint, i) FOUR(GLubyte, ub) FOUR(GLuint, ui) FOUR(GLushort, us)
#undef FOUR
#define PART(T, s, most) void APIENTRY VertexAttrib4N##s##v(GLuint i, const T* v) { float f[4]; for (int k = 0; k < 4; ++k) f[k] = float(std::max(double(v[k]) / most, -1.)); VertexAttrib4f(i, f[0], f[1], f[2], f[3]); }
PART(GLbyte, b, 127.) PART(GLshort, s, 32767.) PART(GLint, i, 2147483647.) PART(GLubyte, ub, 255.) PART(GLushort, us, 65535.) PART(GLuint, ui, 4294967295.)
#undef PART
void APIENTRY VertexAttrib4Nub(GLuint i, GLubyte x, GLubyte y, GLubyte z, GLubyte w) { const GLubyte v[] = {x, y, z, w}; VertexAttrib4Nubv(i, v); }
void packed(GLuint i, int n, GLenum type, GLboolean normalized, GLuint v) {
    NEED(c);
    if (type != GL_INT_2_10_10_10_REV && type != GL_UNSIGNED_INT_2_10_10_10_REV) return c->fail(GL_INVALID_ENUM);
    float f[4];
    unpack(type, normalized, v, f);
    VertexAttrib4f(i, f[0], n > 1 ? f[1] : 0, n > 2 ? f[2] : 0, n > 3 ? f[3] : 1);
}
#define PACKED(n)                                                                                                                                       \
    void APIENTRY VertexAttribP##n##ui(GLuint i, GLenum type, GLboolean normalized, GLuint v) { packed(i, n, type, normalized, v); }                     \
    void APIENTRY VertexAttribP##n##uiv(GLuint i, GLenum type, GLboolean normalized, const GLuint* v) { packed(i, n, type, normalized, *v); }
PACKED(1) PACKED(2) PACKED(3) PACKED(4)
#undef PACKED

void APIENTRY VertexAttribI4i(GLuint i, GLint x, GLint y, GLint z, GLint w) {
    NEED(c);
    if (i >= 16) return c->fail(GL_INVALID_VALUE);
    const int v[] = {x, y, z, w};
    memcpy(c->attribute[i].i, v, sizeof v);
}
#define WHOLE(T, s)                                                                                                         \
    void APIENTRY VertexAttribI1##s(GLuint i, T x) { VertexAttribI4i(i, GLint(x), 0, 0, 1); }                               \
    void APIENTRY VertexAttribI2##s(GLuint i, T x, T y) { VertexAttribI4i(i, GLint(x), GLint(y), 0, 1); }                   \
    void APIENTRY VertexAttribI3##s(GLuint i, T x, T y, T z) { VertexAttribI4i(i, GLint(x), GLint(y), GLint(z), 1); }       \
    void APIENTRY VertexAttribI1##s##v(GLuint i, const T* v) { VertexAttribI4i(i, GLint(v[0]), 0, 0, 1); }                  \
    void APIENTRY VertexAttribI2##s##v(GLuint i, const T* v) { VertexAttribI4i(i, GLint(v[0]), GLint(v[1]), 0, 1); }        \
    void APIENTRY VertexAttribI3##s##v(GLuint i, const T* v) { VertexAttribI4i(i, GLint(v[0]), GLint(v[1]), GLint(v[2]), 1); }
WHOLE(GLint, i) WHOLE(GLuint, ui)
#undef WHOLE
void APIENTRY VertexAttribI4ui(GLuint i, GLuint x, GLuint y, GLuint z, GLuint w) { VertexAttribI4i(i, GLint(x), GLint(y), GLint(z), GLint(w)); }
#define FOUR(T, s) void APIENTRY VertexAttribI4##s##v(GLuint i, const T* v) { VertexAttribI4i(i, GLint(v[0]), GLint(v[1]), GLint(v[2]), GLint(v[3])); }
FOUR(GLint, i) FOUR(GLuint, ui) FOUR(GLbyte, b) FOUR(GLshort, s) FOUR(GLubyte, ub) FOUR(GLushort, us)
#undef FOUR

template <typename T>
void get_attribute(GLuint i, GLenum what, T* to, bool whole = false) {
    NEED(c);
    if (i >= 16) return c->fail(GL_INVALID_VALUE);
    const Attribute& a = c->array->a[i];
    switch (what) {
    case GL_VERTEX_ATTRIB_ARRAY_ENABLED: *to = T(a.on); return;
    case GL_VERTEX_ATTRIB_ARRAY_SIZE: *to = T(a.size); return;
    case GL_VERTEX_ATTRIB_ARRAY_STRIDE: *to = T(a.stride); return;
    case GL_VERTEX_ATTRIB_ARRAY_TYPE: *to = T(a.type); return;
    case GL_VERTEX_ATTRIB_ARRAY_NORMALIZED: *to = T(a.normalized); return;
    case GL_VERTEX_ATTRIB_ARRAY_INTEGER: *to = T(a.integer); return;
    case GL_VERTEX_ATTRIB_ARRAY_DIVISOR: *to = T(a.divisor); return;
    case GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING:
        *to = 0;
        for (auto& [n, b] : c->share->buffers) if (b && b == a.buffer) *to = T(n);
        return;
    case GL_CURRENT_VERTEX_ATTRIB: for (int k = 0; k < 4; ++k) to[k] = whole ? T(c->attribute[i].i[k]) : T(c->attribute[i].f[k]); return;
    }
    c->fail(GL_INVALID_ENUM);
}
void APIENTRY GetVertexAttribiv(GLuint i, GLenum w, GLint* to) { get_attribute(i, w, to); }
void APIENTRY GetVertexAttribfv(GLuint i, GLenum w, GLfloat* to) { get_attribute(i, w, to); }
void APIENTRY GetVertexAttribdv(GLuint i, GLenum w, GLdouble* to) { get_attribute(i, w, to); }
void APIENTRY GetVertexAttribIiv(GLuint i, GLenum w, GLint* to) { get_attribute(i, w, to, true); }
void APIENTRY GetVertexAttribIuiv(GLuint i, GLenum w, GLuint* to) { get_attribute(i, w, to, true); }
void APIENTRY GetVertexAttribPointerv(GLuint i, GLenum, void** to) { NEED(c); if (i >= 16) return c->fail(GL_INVALID_VALUE); *to = const_cast<u_char*>(c->array->a[i].pointer); }

}  // namespace

bool begin_capture(Context& c, Device& d) {
    Feedback& f = c.feedback;
    ID3D11Buffer* to[4] = {};
    UINT at[4];
    const size_t n = f.program->apart_now ? f.program->l.captured.size() : 1;
    for (size_t i = 0; i < n; ++i) {
        const Range& r = c.feedback_ranges[i];
        if (!f.begun) {
            const size_t have = r.buffer && r.offset < r.buffer->data.size() ? r.buffer->data.size() - r.offset : 0, size = (r.size ? std::min(r.size, have) : have) & ~size_t(3);
            if (!size) return false;
            const D3D11_BUFFER_DESC b{UINT(size), D3D11_USAGE_DEFAULT, D3D11_BIND_STREAM_OUTPUT, 0, 0, 0};
            const D3D11_SUBRESOURCE_DATA now{r.buffer->data.data() + r.offset, 0, 0};
            if (FAILED(d.device->CreateBuffer(&b, &now, f.to[i].put()))) return false;
        }
        to[i] = f.to[i].get(), at[i] = f.begun ? ~0u : 0;
    }
    d.context->SOSetTargets(UINT(n), to, at);
    return f.begun = true;
}

const Entry object_functions[] = {
#define F(name) {"gl" #name, reinterpret_cast<PROC>(name)}
    F(GenBuffers), F(DeleteBuffers), F(IsBuffer), F(BindBuffer), F(BindBufferRange), F(BindBufferBase), F(BufferData), F(BufferSubData), F(GetBufferSubData), F(CopyBufferSubData),
    F(MapBufferRange), F(MapBuffer), F(FlushMappedBufferRange), F(UnmapBuffer), F(GetBufferParameteriv), F(GenVertexArrays), F(BindVertexArray), F(DeleteVertexArrays), F(IsVertexArray),
    F(VertexAttribPointer), F(VertexAttribIPointer), F(EnableVertexAttribArray), F(DisableVertexAttribArray), F(VertexAttribDivisor), F(VertexAttrib4f), F(VertexAttrib3f),
    F(VertexAttrib2f), F(VertexAttrib1f), F(VertexAttrib4fv), F(VertexAttrib3fv), F(VertexAttrib2fv), F(VertexAttribI4i), F(VertexAttrib1fv), F(GetBufferParameteri64v), F(GetBufferPointerv), F(BeginTransformFeedback), F(EndTransformFeedback),
#define R(s) F(VertexAttrib1##s), F(VertexAttrib2##s), F(VertexAttrib3##s), F(VertexAttrib4##s), F(VertexAttrib1##s##v), F(VertexAttrib2##s##v), F(VertexAttrib3##s##v), F(VertexAttrib4##s##v)
#define W(s) F(VertexAttribI1##s), F(VertexAttribI2##s), F(VertexAttribI3##s), F(VertexAttribI1##s##v), F(VertexAttribI2##s##v), F(VertexAttribI3##s##v), F(VertexAttribI4##s##v)
#define P(n) F(VertexAttribP##n##ui), F(VertexAttribP##n##uiv)
    R(d), R(s), W(i), W(ui), P(1), P(2), P(3), P(4), F(VertexAttribI4ui), F(VertexAttribI4bv), F(VertexAttribI4sv), F(VertexAttribI4ubv), F(VertexAttribI4usv),
    F(VertexAttrib4bv), F(VertexAttrib4iv), F(VertexAttrib4ubv), F(VertexAttrib4uiv), F(VertexAttrib4usv), F(VertexAttrib4Nbv), F(VertexAttrib4Nsv), F(VertexAttrib4Niv), F(VertexAttrib4Nubv),
    F(VertexAttrib4Nusv), F(VertexAttrib4Nuiv), F(VertexAttrib4Nub), F(GetVertexAttribiv), F(GetVertexAttribfv), F(GetVertexAttribdv), F(GetVertexAttribIiv), F(GetVertexAttribIuiv), F(GetVertexAttribPointerv),
#undef R
#undef W
#undef P
#undef F
    {}};

}  // namespace gl
