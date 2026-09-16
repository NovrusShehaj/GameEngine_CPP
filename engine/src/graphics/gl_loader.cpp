// engine/src/graphics/gl_loader.cpp (PR-07)
#include "graphics/gl_loader.h"
#include "core/log.h"

#include <string>

namespace ge::gl {

namespace {

// Raw function pointer storage. The struct keeps the loader transparent and
// auditable; typed wrappers below cast and dispatch.
struct Table {
    void* Clear = nullptr;
    void* ClearColor = nullptr;
    void* Viewport = nullptr;
    void* DrawElements = nullptr;
    void* Enable = nullptr;
    void* Disable = nullptr;
    void* CreateShader = nullptr;
    void* ShaderSource = nullptr;
    void* CompileShader = nullptr;
    void* GetShaderiv = nullptr;
    void* GetShaderInfoLog = nullptr;
    void* CreateProgram = nullptr;
    void* AttachShader = nullptr;
    void* LinkProgram = nullptr;
    void* GetProgramiv = nullptr;
    void* GetProgramInfoLog = nullptr;
    void* DeleteShader = nullptr;
    void* DeleteProgram = nullptr;
    void* UseProgram = nullptr;
    void* GetUniformLocation = nullptr;
    void* UniformMatrix4fv = nullptr;
    void* Uniform1i = nullptr;
    void* Uniform1f = nullptr;
    void* Uniform3f = nullptr;
    void* Uniform4f = nullptr;
    void* GenTextures = nullptr;
    void* DeleteTextures = nullptr;
    void* BindTexture = nullptr;
    void* TexImage2D = nullptr;
    void* TexParameteri = nullptr;
    void* ActiveTexture = nullptr;
    void* GenBuffers = nullptr;
    void* DeleteBuffers = nullptr;
    void* BindBuffer = nullptr;
    void* BufferData = nullptr;
    void* GenVertexArrays = nullptr;
    void* DeleteVertexArrays = nullptr;
    void* BindVertexArray = nullptr;
    void* VertexAttribPointer = nullptr;
    void* EnableVertexAttribArray = nullptr;
    void* DisableVertexAttribArray = nullptr;
    void* BlendFunc = nullptr;
    void* DepthFunc = nullptr;
    void* LineWidth = nullptr;
    void* PixelStorei = nullptr;
};

Table g_table;
bool g_loaded = false;

void* resolve(GetProcFn getProc, const char* name, bool required, bool& ok) {
    void* fn = getProc(name);
    if (fn == nullptr) {
        if (required) {
            GE_LOG_ERROR("GL loader: required function not found: " << name);
            ok = false;
        }
        return nullptr;
    }
    return fn;
}

} // namespace

bool loadGL(GetProcFn getProc) {
    if (getProc == nullptr) {
        GE_LOG_ERROR("GL loader: null proc resolver");
        return false;
    }
    bool ok = true;
    auto req = [&](const char* n) { return resolve(getProc, n, true, ok); };

    g_table.Clear = req("glClear");
    g_table.ClearColor = req("glClearColor");
    g_table.Viewport = req("glViewport");
    g_table.DrawElements = req("glDrawElements");
    g_table.Enable = req("glEnable");
    g_table.Disable = req("glDisable");
    g_table.CreateShader = req("glCreateShader");
    g_table.ShaderSource = req("glShaderSource");
    g_table.CompileShader = req("glCompileShader");
    g_table.GetShaderiv = req("glGetShaderiv");
    g_table.GetShaderInfoLog = req("glGetShaderInfoLog");
    g_table.CreateProgram = req("glCreateProgram");
    g_table.AttachShader = req("glAttachShader");
    g_table.LinkProgram = req("glLinkProgram");
    g_table.GetProgramiv = req("glGetProgramiv");
    g_table.GetProgramInfoLog = req("glGetProgramInfoLog");
    g_table.DeleteShader = req("glDeleteShader");
    g_table.DeleteProgram = req("glDeleteProgram");
    g_table.UseProgram = req("glUseProgram");
    g_table.GetUniformLocation = req("glGetUniformLocation");
    g_table.UniformMatrix4fv = req("glUniformMatrix4fv");
    g_table.Uniform1i = req("glUniform1i");
    g_table.Uniform1f = req("glUniform1f");
    g_table.Uniform3f = req("glUniform3f");
    g_table.Uniform4f = req("glUniform4f");
    g_table.GenTextures = req("glGenTextures");
    g_table.DeleteTextures = req("glDeleteTextures");
    g_table.BindTexture = req("glBindTexture");
    g_table.TexImage2D = req("glTexImage2D");
    g_table.TexParameteri = req("glTexParameteri");
    g_table.ActiveTexture = req("glActiveTexture");
    g_table.GenBuffers = req("glGenBuffers");
    g_table.DeleteBuffers = req("glDeleteBuffers");
    g_table.BindBuffer = req("glBindBuffer");
    g_table.BufferData = req("glBufferData");
    g_table.GenVertexArrays = req("glGenVertexArrays");
    g_table.DeleteVertexArrays = req("glDeleteVertexArrays");
    g_table.BindVertexArray = req("glBindVertexArray");
    g_table.VertexAttribPointer = req("glVertexAttribPointer");
    g_table.EnableVertexAttribArray = req("glEnableVertexAttribArray");
    g_table.DisableVertexAttribArray = getProc("glDisableVertexAttribArray");
    g_table.BlendFunc = req("glBlendFunc");
    g_table.DepthFunc = req("glDepthFunc");
    g_table.LineWidth = req("glLineWidth");
    g_table.PixelStorei = req("glPixelStorei");

    g_loaded = ok;
    if (ok) {
        GE_LOG_INFO("GL loader: all required entry points resolved");
    }
    return ok;
}

bool isLoaded() { return g_loaded; }

// ---------------------------------------------------------------------------
// Typed wrappers. Each wrapper no-ops with one diagnostic when the loader has
// not loaded (deterministic behavior instead of a null-call crash).
// ---------------------------------------------------------------------------
namespace {

bool checkLoaded(const char* fnName) {
    if (!g_loaded) {
        GE_LOG_ERROR("GL call before loadGL: " << fnName);
        return false;
    }
    return true;
}

} // namespace

void Clear(std::uint32_t bits) {
    if (!checkLoaded("glClear")) return;
    using Fn = void (*)(std::uint32_t);
    reinterpret_cast<Fn>(g_table.Clear)(bits);
}

void ClearColor(float r, float g, float b, float a) {
    if (!checkLoaded("glClearColor")) return;
    using Fn = void (*)(float, float, float, float);
    reinterpret_cast<Fn>(g_table.ClearColor)(r, g, b, a);
}

void Viewport(int x, int y, int width, int height) {
    if (!checkLoaded("glViewport")) return;
    using Fn = void (*)(int, int, int, int);
    reinterpret_cast<Fn>(g_table.Viewport)(x, y, width, height);
}

void DrawElements(std::uint32_t mode, std::size_t count, std::uint32_t type,
                  const void* indices) {
    if (!checkLoaded("glDrawElements")) return;
    using Fn = void (*)(std::uint32_t, int, std::uint32_t, const void*);
    reinterpret_cast<Fn>(g_table.DrawElements)(
        mode, static_cast<int>(count), type, indices);
}

void Enable(std::uint32_t capability) {
    if (!checkLoaded("glEnable")) return;
    using Fn = void (*)(std::uint32_t);
    reinterpret_cast<Fn>(g_table.Enable)(capability);
}

void Disable(std::uint32_t capability) {
    if (!checkLoaded("glDisable")) return;
    using Fn = void (*)(std::uint32_t);
    reinterpret_cast<Fn>(g_table.Disable)(capability);
}

void BlendFunc(std::uint32_t sfactor, std::uint32_t dfactor) {
    if (!checkLoaded("glBlendFunc")) return;
    using Fn = void (*)(std::uint32_t, std::uint32_t);
    reinterpret_cast<Fn>(g_table.BlendFunc)(sfactor, dfactor);
}

void DepthFunc(std::uint32_t func) {
    if (!checkLoaded("glDepthFunc")) return;
    using Fn = void (*)(std::uint32_t);
    reinterpret_cast<Fn>(g_table.DepthFunc)(func);
}

void LineWidth(float width) {
    if (!checkLoaded("glLineWidth")) return;
    using Fn = void (*)(float);
    reinterpret_cast<Fn>(g_table.LineWidth)(width);
}

void PixelStorei(std::uint32_t pname, int param) {
    if (!checkLoaded("glPixelStorei")) return;
    using Fn = void (*)(std::uint32_t, int);
    reinterpret_cast<Fn>(g_table.PixelStorei)(pname, param);
}

std::uint32_t CreateShader(std::uint32_t type) {
    if (!checkLoaded("glCreateShader")) return 0;
    using Fn = std::uint32_t (*)(std::uint32_t);
    return reinterpret_cast<Fn>(g_table.CreateShader)(type);
}

void ShaderSource(std::uint32_t shader, const char* source) {
    if (!checkLoaded("glShaderSource")) return;
    using Fn = void (*)(std::uint32_t, int, const char* const*, const int*);
    const char* src = source;
    const int count = 1;
    reinterpret_cast<Fn>(g_table.ShaderSource)(shader, count, &src, nullptr);
}

void CompileShader(std::uint32_t shader) {
    if (!checkLoaded("glCompileShader")) return;
    using Fn = void (*)(std::uint32_t);
    reinterpret_cast<Fn>(g_table.CompileShader)(shader);
}

void GetShaderiv(std::uint32_t shader, std::uint32_t pname, int* params) {
    if (!checkLoaded("glGetShaderiv")) return;
    using Fn = void (*)(std::uint32_t, std::uint32_t, int*);
    reinterpret_cast<Fn>(g_table.GetShaderiv)(shader, pname, params);
}

void GetShaderInfoLog(std::uint32_t shader, int maxLength, int* length, char* log) {
    if (!checkLoaded("glGetShaderInfoLog")) return;
    using Fn = void (*)(std::uint32_t, int, int*, char*);
    reinterpret_cast<Fn>(g_table.GetShaderInfoLog)(shader, maxLength, length, log);
}

void DeleteShader(std::uint32_t shader) {
    if (!checkLoaded("glDeleteShader")) return;
    using Fn = void (*)(std::uint32_t);
    reinterpret_cast<Fn>(g_table.DeleteShader)(shader);
}

std::uint32_t CreateProgram() {
    if (!checkLoaded("glCreateProgram")) return 0;
    using Fn = std::uint32_t (*)();
    return reinterpret_cast<Fn>(g_table.CreateProgram)();
}

void AttachShader(std::uint32_t program, std::uint32_t shader) {
    if (!checkLoaded("glAttachShader")) return;
    using Fn = void (*)(std::uint32_t, std::uint32_t);
    reinterpret_cast<Fn>(g_table.AttachShader)(program, shader);
}

void LinkProgram(std::uint32_t program) {
    if (!checkLoaded("glLinkProgram")) return;
    using Fn = void (*)(std::uint32_t);
    reinterpret_cast<Fn>(g_table.LinkProgram)(program);
}

void GetProgramiv(std::uint32_t program, std::uint32_t pname, int* params) {
    if (!checkLoaded("glGetProgramiv")) return;
    using Fn = void (*)(std::uint32_t, std::uint32_t, int*);
    reinterpret_cast<Fn>(g_table.GetProgramiv)(program, pname, params);
}

void GetProgramInfoLog(std::uint32_t program, int maxLength, int* length, char* log) {
    if (!checkLoaded("glGetProgramInfoLog")) return;
    using Fn = void (*)(std::uint32_t, int, int*, char*);
    reinterpret_cast<Fn>(g_table.GetProgramInfoLog)(program, maxLength, length, log);
}

void DeleteProgram(std::uint32_t program) {
    if (!checkLoaded("glDeleteProgram")) return;
    using Fn = void (*)(std::uint32_t);
    reinterpret_cast<Fn>(g_table.DeleteProgram)(program);
}

void UseProgram(std::uint32_t program) {
    if (!checkLoaded("glUseProgram")) return;
    using Fn = void (*)(std::uint32_t);
    reinterpret_cast<Fn>(g_table.UseProgram)(program);
}

int GetUniformLocation(std::uint32_t program, const char* name) {
    if (!checkLoaded("glGetUniformLocation")) return -1;
    using Fn = int (*)(std::uint32_t, const char*);
    return reinterpret_cast<Fn>(g_table.GetUniformLocation)(program, name);
}

void UniformMatrix4fv(int location, int count, bool transpose, const float* value) {
    if (!checkLoaded("glUniformMatrix4fv")) return;
    using Fn = void (*)(int, int, unsigned char, const float*);
    reinterpret_cast<Fn>(g_table.UniformMatrix4fv)(
        location, count, transpose ? 1u : 0u, value);
}

void Uniform1i(int location, int value) {
    if (!checkLoaded("glUniform1i")) return;
    using Fn = void (*)(int, int);
    reinterpret_cast<Fn>(g_table.Uniform1i)(location, value);
}

void Uniform1f(int location, float value) {
    if (!checkLoaded("glUniform1f")) return;
    using Fn = void (*)(int, float);
    reinterpret_cast<Fn>(g_table.Uniform1f)(location, value);
}

void Uniform3f(int location, float x, float y, float z) {
    if (!checkLoaded("glUniform3f")) return;
    using Fn = void (*)(int, float, float, float);
    reinterpret_cast<Fn>(g_table.Uniform3f)(location, x, y, z);
}

void Uniform4f(int location, float x, float y, float z, float w) {
    if (!checkLoaded("glUniform4f")) return;
    using Fn = void (*)(int, float, float, float, float);
    reinterpret_cast<Fn>(g_table.Uniform4f)(location, x, y, z, w);
}

void GenTextures(int count, std::uint32_t* textures) {
    if (!checkLoaded("glGenTextures")) return;
    using Fn = void (*)(int, std::uint32_t*);
    reinterpret_cast<Fn>(g_table.GenTextures)(count, textures);
}

void DeleteTextures(int count, const std::uint32_t* textures) {
    if (!checkLoaded("glDeleteTextures")) return;
    using Fn = void (*)(int, const std::uint32_t*);
    reinterpret_cast<Fn>(g_table.DeleteTextures)(count, textures);
}

void BindTexture(std::uint32_t target, std::uint32_t texture) {
    if (!checkLoaded("glBindTexture")) return;
    using Fn = void (*)(std::uint32_t, std::uint32_t);
    reinterpret_cast<Fn>(g_table.BindTexture)(target, texture);
}

void TexImage2D(std::uint32_t target, int level, int internalFormat, int width,
                int height, int border, std::uint32_t format, std::uint32_t type,
                const void* data) {
    if (!checkLoaded("glTexImage2D")) return;
    using Fn = void (*)(std::uint32_t, int, int, int, int, int, std::uint32_t,
                        std::uint32_t, const void*);
    reinterpret_cast<Fn>(g_table.TexImage2D)(target, level, internalFormat, width,
                                             height, border, format, type, data);
}

void TexParameteri(std::uint32_t target, std::uint32_t pname, int param) {
    if (!checkLoaded("glTexParameteri")) return;
    using Fn = void (*)(std::uint32_t, std::uint32_t, int);
    reinterpret_cast<Fn>(g_table.TexParameteri)(target, pname, param);
}

void ActiveTexture(std::uint32_t unit) {
    if (!checkLoaded("glActiveTexture")) return;
    using Fn = void (*)(std::uint32_t);
    reinterpret_cast<Fn>(g_table.ActiveTexture)(unit);
}

void GenBuffers(int count, std::uint32_t* buffers) {
    if (!checkLoaded("glGenBuffers")) return;
    using Fn = void (*)(int, std::uint32_t*);
    reinterpret_cast<Fn>(g_table.GenBuffers)(count, buffers);
}

void DeleteBuffers(int count, const std::uint32_t* buffers) {
    if (!checkLoaded("glDeleteBuffers")) return;
    using Fn = void (*)(int, const std::uint32_t*);
    reinterpret_cast<Fn>(g_table.DeleteBuffers)(count, buffers);
}

void BindBuffer(std::uint32_t target, std::uint32_t buffer) {
    if (!checkLoaded("glBindBuffer")) return;
    using Fn = void (*)(std::uint32_t, std::uint32_t);
    reinterpret_cast<Fn>(g_table.BindBuffer)(target, buffer);
}

void BufferData(std::uint32_t target, std::size_t size, const void* data,
                std::uint32_t usage) {
    if (!checkLoaded("glBufferData")) return;
    using Fn = void (*)(std::uint32_t, std::ptrdiff_t, const void*, std::uint32_t);
    reinterpret_cast<Fn>(g_table.BufferData)(target, static_cast<std::ptrdiff_t>(size),
                                             data, usage);
}

void GenVertexArrays(int count, std::uint32_t* arrays) {
    if (!checkLoaded("glGenVertexArrays")) return;
    using Fn = void (*)(int, std::uint32_t*);
    reinterpret_cast<Fn>(g_table.GenVertexArrays)(count, arrays);
}

void DeleteVertexArrays(int count, const std::uint32_t* arrays) {
    if (!checkLoaded("glDeleteVertexArrays")) return;
    using Fn = void (*)(int, const std::uint32_t*);
    reinterpret_cast<Fn>(g_table.DeleteVertexArrays)(count, arrays);
}

void BindVertexArray(std::uint32_t array) {
    if (!checkLoaded("glBindVertexArray")) return;
    using Fn = void (*)(std::uint32_t);
    reinterpret_cast<Fn>(g_table.BindVertexArray)(array);
}

void VertexAttribPointer(std::uint32_t index, int size, std::uint32_t type,
                         bool normalized, int stride, const void* pointer) {
    if (!checkLoaded("glVertexAttribPointer")) return;
    using Fn = void (*)(std::uint32_t, int, std::uint32_t, unsigned char, int,
                        const void*);
    reinterpret_cast<Fn>(g_table.VertexAttribPointer)(
        index, size, type, normalized ? 1u : 0u, stride, pointer);
}

void EnableVertexAttribArray(std::uint32_t index) {
    if (!checkLoaded("glEnableVertexAttribArray")) return;
    using Fn = void (*)(std::uint32_t);
    reinterpret_cast<Fn>(g_table.EnableVertexAttribArray)(index);
}

void DisableVertexAttribArray(std::uint32_t index) {
    if (!checkLoaded("glDisableVertexAttribArray")) return;
    using Fn = void (*)(std::uint32_t);
    reinterpret_cast<Fn>(g_table.DisableVertexAttribArray)(index);
}

} // namespace ge::gl
