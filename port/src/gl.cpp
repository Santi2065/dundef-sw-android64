#include <EGL/egl.h>
#include <sys/system_properties.h>
#include <GLES2/gl2.h>

#include <mutex>
#include <unordered_map>
#include <vector>

#include "core.h"

namespace {
// EGL handles are host pointers; the guest gets small integers instead.
std::mutex egl_lock;
std::vector<void*> egl_objs{nullptr};
std::unordered_map<void*, u32> egl_ids;

u32 to_g(void* p) {
    if (!p) return 0;
    std::lock_guard lk(egl_lock);
    auto [it, fresh] = egl_ids.try_emplace(p, egl_objs.size());
    if (fresh) egl_objs.push_back(p);
    return it->second;
}
void* to_h(u32 id) {
    std::lock_guard lk(egl_lock);
    return id < egl_objs.size() ? egl_objs[id] : nullptr;
}

// host strings handed to the guest are copied once and kept forever
u32 guest_str(const void* key, const char* s) {
    static std::mutex m;
    static std::unordered_map<std::string, u32> cache;
    if (!s) return 0;
    std::lock_guard lk(m);
    auto& slot = cache[std::to_string(reinterpret_cast<uintptr_t>(key)) + s];
    if (!slot) slot = mem::strdup(s);
    return slot;
}

// ---------------------------------------------------------------- redundant state
// The game sets every vertex attribute and rebinds its buffers and textures for each draw; about
// a fifth of those calls change nothing. This copy of the context's state skips them. The game has
// one context, recreated when it comes back from the background: it asks Java for that through
// JNI, which calls gl_state_reset().
constexpr GLuint kUnknown = ~0u;
struct Attrib {
    GLint size;
    GLenum type;
    GLboolean norm;
    GLsizei stride;
    const void* ptr;
    GLuint buffer;  // the GL_ARRAY_BUFFER the pointer refers to
    bool operator==(const Attrib&) const = default;
};
struct {
    GLuint buffer[2];       // GL_ARRAY_BUFFER, GL_ELEMENT_ARRAY_BUFFER
    Attrib attrib[16];
    GLenum unit;            // active texture unit
    GLuint texture[32][2];  // per unit: GL_TEXTURE_2D, GL_TEXTURE_CUBE_MAP
    u8 cap[9];              // 0 off, 1 on, anything else unknown
} st;

void skipped() {
    if (g_profile) g_gl_skipped.fetch_add(1, std::memory_order_relaxed);
}

void bind_buffer(GLenum target, GLuint b) {
    int k = target == GL_ARRAY_BUFFER ? 0 : target == GL_ELEMENT_ARRAY_BUFFER ? 1 : -1;
    if (k >= 0 && st.buffer[k] == b) return skipped();
    glBindBuffer(target, b);
    if (k >= 0) st.buffer[k] = b;
}
void delete_buffers(GLsizei n, const GLuint* ids) {
    glDeleteBuffers(n, ids);  // unbinds them, from the attributes too
    memset(st.buffer, 0xff, sizeof st.buffer);
    memset(st.attrib, 0xff, sizeof st.attrib);
}
void attrib_pointer(GLuint i, GLint size, GLenum type, GLboolean norm, GLsizei stride, const void* ptr) {
    Attrib a{size, type, norm, stride, ptr, st.buffer[0]};
    if (i < 16 && a.buffer != kUnknown && st.attrib[i] == a) return skipped();
    glVertexAttribPointer(i, size, type, norm, stride, ptr);
    if (i < 16) st.attrib[i] = a;
}
void active_texture(GLenum unit) {
    if (st.unit == unit) return skipped();
    glActiveTexture(unit);
    st.unit = unit;
}
void bind_texture(GLenum target, GLuint t) {
    u32 u = st.unit - GL_TEXTURE0;
    int k = target == GL_TEXTURE_2D ? 0 : target == GL_TEXTURE_CUBE_MAP ? 1 : -1;
    GLuint* slot = u < 32 && k >= 0 ? &st.texture[u][k] : nullptr;
    if (slot && *slot == t) return skipped();
    glBindTexture(target, t);
    if (slot) *slot = t;
}
void delete_textures(GLsizei n, const GLuint* ids) {
    glDeleteTextures(n, ids);  // unbinds them in every unit
    memset(st.texture, 0xff, sizeof st.texture);
}
int cap_index(GLenum cap) {
    switch (cap) {
        case GL_BLEND: return 0;
        case GL_CULL_FACE: return 1;
        case GL_DEPTH_TEST: return 2;
        case GL_DITHER: return 3;
        case GL_POLYGON_OFFSET_FILL: return 4;
        case GL_SAMPLE_ALPHA_TO_COVERAGE: return 5;
        case GL_SAMPLE_COVERAGE: return 6;
        case GL_SCISSOR_TEST: return 7;
        case GL_STENCIL_TEST: return 8;
        default: return -1;
    }
}
template <bool On>
void set_cap(GLenum cap) {
    int k = cap_index(cap);
    if (k >= 0 && st.cap[k] == On) return skipped();
    On ? glEnable(cap) : glDisable(cap);
    if (k >= 0) st.cap[k] = On;
}
}  // namespace

std::atomic<u64> g_gl_skipped{0};
void gl_state_reset() { memset(&st, 0xff, sizeof st); }

void init_gl() {
    gl_state_reset();
    // GL reports errors through glGetError: the direct entries leave errno alone
#undef IMPORT
#define IMPORT(name) import_fn<static_cast<decltype(&::name)>(&::name), false>(#name)
    import_fn<bind_buffer, false>("glBindBuffer");
    import_fn<delete_buffers, false>("glDeleteBuffers");
    import_fn<attrib_pointer, false>("glVertexAttribPointer");
    import_fn<active_texture, false>("glActiveTexture");
    import_fn<bind_texture, false>("glBindTexture");
    import_fn<delete_textures, false>("glDeleteTextures");
    import_fn<set_cap<true>, false>("glEnable");
    import_fn<set_cap<false>, false>("glDisable");
    IMPORT(glAttachShader); IMPORT(glBindAttribLocation);
    IMPORT(glBindFramebuffer); IMPORT(glBindRenderbuffer); IMPORT(glBlendEquationSeparate);
    IMPORT(glBlendFuncSeparate); IMPORT(glBufferData); IMPORT(glCheckFramebufferStatus);
    IMPORT(glClearColor); IMPORT(glClearDepthf); IMPORT(glClearStencil); IMPORT(glColorMask); IMPORT(glCompileShader);
    IMPORT(glCompressedTexImage2D); IMPORT(glCreateProgram); IMPORT(glCreateShader);
    IMPORT(glDeleteFramebuffers); IMPORT(glDeleteProgram); IMPORT(glDeleteRenderbuffers); IMPORT(glDeleteShader);
    IMPORT(glDepthFunc); IMPORT(glDepthMask); IMPORT(glDepthRangef);
    IMPORT(glDisableVertexAttribArray); IMPORT(glDrawArrays); IMPORT(glDrawElements);
    IMPORT(glEnableVertexAttribArray); IMPORT(glFinish); IMPORT(glFramebufferRenderbuffer);
    IMPORT(glFramebufferTexture2D); IMPORT(glFrontFace); IMPORT(glGenBuffers); IMPORT(glGenFramebuffers);
    IMPORT(glGenRenderbuffers); IMPORT(glGenTextures); IMPORT(glGetActiveUniform); IMPORT(glGetAttribLocation);
    IMPORT(glGetBooleanv); IMPORT(glGetError); IMPORT(glGetIntegerv); IMPORT(glGetProgramInfoLog);
    IMPORT(glGetProgramiv); IMPORT(glGetShaderInfoLog); IMPORT(glGetShaderiv); IMPORT(glGetUniformLocation);
    IMPORT(glIsShader); IMPORT(glLinkProgram); IMPORT(glPixelStorei); IMPORT(glReadPixels);
    IMPORT(glRenderbufferStorage); IMPORT(glScissor); IMPORT(glStencilFunc); IMPORT(glStencilMask);
    IMPORT(glStencilOp); IMPORT(glTexImage2D); IMPORT(glTexParameterf); IMPORT(glTexParameteri);
    IMPORT(glUniform1fv); IMPORT(glUniform1i); IMPORT(glUniform2f); IMPORT(glUniform3fv); IMPORT(glUniform4fv);
    IMPORT(glUniformMatrix4fv); IMPORT(glUseProgram); IMPORT(glValidateProgram);
    IMPORT(glViewport);

    // testing aid: `adb shell setprop debug.ddport.novsync 1` lets frames run past the display's vsync
    register_import("glClear", [](Ctx& c) {
        static thread_local bool checked;
        if (!checked) {
            checked = true;
            char v[PROP_VALUE_MAX] = "";
            __system_property_get("debug.ddport.novsync", v);
            if (v[0] == '1') eglSwapInterval(eglGetCurrentDisplay(), 0);
        }
        glClear(c.arg(0));
    });
    register_import("glGetString", [](Ctx& c) {
        c.ret(guest_str(nullptr, reinterpret_cast<const char*>(glGetString(c.arg(0)))));
    });
    register_import("glShaderSource", [](Ctx& c) {
        u32 n = c.arg(1);
        std::vector<const char*> src(n);
        for (u32 i = 0; i < n; i++) src[i] = mem::h<char>(mem::rd32(c.arg(2) + 4 * i));
        glShaderSource(c.arg(0), n, src.data(), mem::h<GLint>(c.arg(3)));
    });

    // --- EGL (the game normally drives EGL from Java; kept for completeness)
    register_import("eglGetDisplay", [](Ctx& c) { c.ret(to_g(eglGetDisplay(EGL_DEFAULT_DISPLAY))); });
    register_import("eglInitialize", [](Ctx& c) {
        c.ret(eglInitialize(to_h(c.arg(0)), mem::h<EGLint>(c.arg(1)), mem::h<EGLint>(c.arg(2))));
    });
    register_import("eglTerminate", [](Ctx& c) { c.ret(eglTerminate(to_h(c.arg(0)))); });
    register_import("eglGetError", [](Ctx& c) { c.ret(eglGetError()); });
    register_import("eglBindAPI", [](Ctx& c) { c.ret(eglBindAPI(c.arg(0))); });
    register_import("eglReleaseThread", [](Ctx& c) { c.ret(eglReleaseThread()); });
    register_import("eglQueryString", [](Ctx& c) {
        c.ret(guest_str(reinterpret_cast<void*>(1), eglQueryString(to_h(c.arg(0)), c.arg(1))));
    });
    register_import("eglChooseConfig", [](Ctx& c) {
        EGLint size = c.arg(3);
        std::vector<EGLConfig> cfgs(size > 0 ? size : 0);
        EGLint num = 0;
        EGLBoolean r = eglChooseConfig(to_h(c.arg(0)), mem::h<EGLint>(c.arg(1)), c.arg(2) ? cfgs.data() : nullptr,
                                       size, &num);
        for (EGLint i = 0; c.arg(2) && i < num; i++) mem::wr32(c.arg(2) + 4 * i, to_g(cfgs[i]));
        if (c.arg(4)) mem::wr32(c.arg(4), num);
        c.ret(r);
    });
    register_import("eglGetConfigAttrib", [](Ctx& c) {
        c.ret(eglGetConfigAttrib(to_h(c.arg(0)), to_h(c.arg(1)), c.arg(2), mem::h<EGLint>(c.arg(3))));
    });
    register_import("eglCreateContext", [](Ctx& c) {
        c.ret(to_g(eglCreateContext(to_h(c.arg(0)), to_h(c.arg(1)), to_h(c.arg(2)), mem::h<EGLint>(c.arg(3)))));
    });
    register_import("eglCreateWindowSurface", [](Ctx& c) {
        c.ret(to_g(eglCreateWindowSurface(to_h(c.arg(0)), to_h(c.arg(1)),
                                          reinterpret_cast<EGLNativeWindowType>(mem::h(c.arg(2))),
                                          mem::h<EGLint>(c.arg(3)))));
    });
    register_import("eglDestroyContext", [](Ctx& c) { c.ret(eglDestroyContext(to_h(c.arg(0)), to_h(c.arg(1)))); });
    register_import("eglDestroySurface", [](Ctx& c) { c.ret(eglDestroySurface(to_h(c.arg(0)), to_h(c.arg(1)))); });
    register_import("eglMakeCurrent", [](Ctx& c) {
        c.ret(eglMakeCurrent(to_h(c.arg(0)), to_h(c.arg(1)), to_h(c.arg(2)), to_h(c.arg(3))));
    });
    register_import("eglSwapBuffers", [](Ctx& c) { c.ret(eglSwapBuffers(to_h(c.arg(0)), to_h(c.arg(1)))); });
    register_import("eglQuerySurface", [](Ctx& c) {
        c.ret(eglQuerySurface(to_h(c.arg(0)), to_h(c.arg(1)), c.arg(2), mem::h<EGLint>(c.arg(3))));
    });
}
