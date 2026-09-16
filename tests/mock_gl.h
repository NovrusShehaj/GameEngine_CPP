// tests/mock_gl.h
// Mock GL backend for tests (PR-16). Implements the subset of GL entry points
// the engine's gl_loader resolves, with call/error recording so ownership,
// asset and render smoke tests run on CPU without a GPU context. The engine
// plugs into this through ge::gl::loadGL(GetProcFn) exactly as it would plug
// into a real driver via glfwGetProcAddress - no engine changes needed.
//
// Signatures deliberately mirror the casts in gl_loader.cpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "graphics/gl_loader.h"

namespace mockgl {

struct CallLog {
    std::vector<std::string> entries;
    void add(const std::string& entry) { entries.push_back(entry); }
    void clear() { entries.clear(); }
    // Counts entries equal to `exact` or starting with "exact" followed by a
    // space, so "glClear" does not also match "glClearColor".
    std::size_t count(const std::string& exact) const {
        std::size_t n = 0;
        for (const auto& e : entries) {
            if (e == exact || e.rfind(exact + " ", 0) == 0) {
                ++n;
            }
        }
        return n;
    }
};

inline CallLog& log() {
    static CallLog s_log;
    return s_log;
}

inline bool& failNextShaderCompile() {
    static bool s_fail = false;
    return s_fail;
}

inline bool& failNextLink() {
    static bool s_fail = false;
    return s_fail;
}

inline std::uint32_t& nextHandle() {
    static std::uint32_t s_next = 100;
    return s_next;
}

inline std::uint32_t makeHandle() { return ++nextHandle(); }

// Handle-leak tracking: every Gen is recorded, every Delete removes.
inline std::vector<std::uint32_t>& liveBuffers() {
    static std::vector<std::uint32_t> s_live;
    return s_live;
}
inline std::vector<std::uint32_t>& liveTextures() {
    static std::vector<std::uint32_t> s_live;
    return s_live;
}
inline std::vector<std::uint32_t>& liveVertexArrays() {
    static std::vector<std::uint32_t> s_live;
    return s_live;
}
inline std::vector<std::uint32_t>& livePrograms() {
    static std::vector<std::uint32_t> s_live;
    return s_live;
}
inline std::vector<std::uint32_t>& liveShaders() {
    static std::vector<std::uint32_t> s_live;
    return s_live;
}

inline void trackGen(std::vector<std::uint32_t>& v, std::uint32_t h) {
    v.push_back(h);
}
inline void trackDelete(std::vector<std::uint32_t>& v, std::uint32_t h) {
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (v[i] == h) {
            v[i] = v.back();
            v.pop_back();
            return;
        }
    }
}

// ---- mock implementations (signatures match gl_loader.cpp casts) ----
inline void glClear(std::uint32_t bits) {
    (void)bits;
    log().add("glClear");
}
inline void glClearColor(float r, float g, float b, float a) {
    (void)r;
    (void)g;
    (void)b;
    (void)a;
    log().add("glClearColor");
}
inline void glViewport(int x, int y, int w, int h) {
    log().add("glViewport " + std::to_string(x) + "," + std::to_string(y) + "," +
              std::to_string(w) + "," + std::to_string(h));
}
inline void glDrawElements(std::uint32_t mode, int count, std::uint32_t type,
                           const void* indices) {
    (void)mode;
    (void)type;
    (void)indices;
    log().add("glDrawElements count=" + std::to_string(count));
}
inline void glEnable(std::uint32_t cap) {
    log().add("glEnable " + std::to_string(cap));
}
inline void glDisable(std::uint32_t cap) {
    log().add("glDisable " + std::to_string(cap));
}
inline void glBlendFunc(std::uint32_t s, std::uint32_t d) {
    (void)s;
    (void)d;
}
inline void glDepthFunc(std::uint32_t f) { (void)f; }
inline void glLineWidth(float w) { (void)w; }
inline void glPixelStorei(std::uint32_t p, int v) {
    (void)p;
    (void)v;
}

inline std::uint32_t glCreateShader(std::uint32_t type) {
    if (failNextShaderCompile()) {
        failNextShaderCompile() = false;
        return 0; // deterministic failure path
    }
    const std::uint32_t handle = makeHandle();
    trackGen(liveShaders(), handle);
    log().add("glCreateShader type=" + std::to_string(type) + " -> " +
              std::to_string(handle));
    return handle;
}
inline void glShaderSource(std::uint32_t shader, int count,
                           const char* const* strings, const int* lengths) {
    (void)lengths;
    log().add("glShaderSource shader=" + std::to_string(shader) +
              " count=" + std::to_string(count) +
              " len=" + std::to_string(std::strlen(strings[0])));
}
inline void glCompileShader(std::uint32_t shader) {
    log().add("glCompileShader " + std::to_string(shader));
}
inline void glGetShaderiv(std::uint32_t shader, std::uint32_t pname, int* params) {
    (void)shader;
    (void)pname;
    *params = 1; // GL_TRUE: compile always succeeds unless creation returned 0
}
inline void glGetShaderInfoLog(std::uint32_t shader, int maxLength, int* length,
                               char* info) {
    (void)shader;
    if (length != nullptr) {
        *length = 0;
    }
    if (maxLength > 0 && info != nullptr) {
        info[0] = '\0';
    }
}
inline void glDeleteShader(std::uint32_t shader) {
    trackDelete(liveShaders(), shader);
    log().add("glDeleteShader " + std::to_string(shader));
}

inline std::uint32_t glCreateProgram() {
    if (failNextLink()) {
        failNextLink() = false;
        return 0;
    }
    const std::uint32_t handle = makeHandle();
    trackGen(livePrograms(), handle);
    return handle;
}
inline void glAttachShader(std::uint32_t program, std::uint32_t shader) {
    (void)program;
    (void)shader;
}
inline void glLinkProgram(std::uint32_t program) {
    log().add("glLinkProgram " + std::to_string(program));
}
inline void glGetProgramiv(std::uint32_t program, std::uint32_t pname, int* params) {
    (void)program;
    (void)pname;
    *params = 1; // link succeeds unless creation returned 0
}
inline void glGetProgramInfoLog(std::uint32_t program, int maxLength, int* length,
                                char* info) {
    (void)program;
    if (length != nullptr) {
        *length = 0;
    }
    if (maxLength > 0 && info != nullptr) {
        info[0] = '\0';
    }
}
inline void glDeleteProgram(std::uint32_t program) {
    trackDelete(livePrograms(), program);
    log().add("glDeleteProgram " + std::to_string(program));
}
inline void glUseProgram(std::uint32_t program) {
    log().add("glUseProgram " + std::to_string(program));
}
inline int glGetUniformLocation(std::uint32_t program, const char* name) {
    (void)program;
    (void)name;
    return 1; // pretend every uniform exists
}
inline void glUniformMatrix4fv(int location, int count, unsigned char transpose,
                               const float* value) {
    (void)location;
    (void)count;
    (void)transpose;
    (void)value;
    log().add("glUniformMatrix4fv");
}
inline void glUniform1i(int location, int value) {
    (void)location;
    (void)value;
}
inline void glUniform1f(int location, float value) {
    (void)location;
    (void)value;
}
inline void glUniform3f(int location, float x, float y, float z) {
    (void)location;
    (void)x;
    (void)y;
    (void)z;
}
inline void glUniform4f(int location, float x, float y, float z, float w) {
    (void)location;
    (void)x;
    (void)y;
    (void)z;
    (void)w;
}

inline void glGenTextures(int count, std::uint32_t* textures) {
    for (int i = 0; i < count; ++i) {
        textures[i] = makeHandle();
        trackGen(liveTextures(), textures[i]);
    }
}
inline void glDeleteTextures(int count, const std::uint32_t* textures) {
    for (int i = 0; i < count; ++i) {
        trackDelete(liveTextures(), textures[i]);
    }
}
inline void glBindTexture(std::uint32_t target, std::uint32_t texture) {
    (void)target;
    log().add("glBindTexture " + std::to_string(texture));
}
inline void glTexImage2D(std::uint32_t target, int level, int internalFormat,
                         int width, int height, int border, std::uint32_t format,
                         std::uint32_t type, const void* data) {
    (void)target;
    (void)level;
    (void)internalFormat;
    (void)border;
    (void)format;
    (void)type;
    (void)data;
    log().add("glTexImage2D " + std::to_string(width) + "x" + std::to_string(height));
}
inline void glTexParameteri(std::uint32_t target, std::uint32_t pname, int param) {
    (void)target;
    (void)pname;
    (void)param;
}
inline void glActiveTexture(std::uint32_t unit) {
    (void)unit;
}

inline void glGenBuffers(int count, std::uint32_t* buffers) {
    for (int i = 0; i < count; ++i) {
        buffers[i] = makeHandle();
        trackGen(liveBuffers(), buffers[i]);
    }
}
inline void glDeleteBuffers(int count, const std::uint32_t* buffers) {
    for (int i = 0; i < count; ++i) {
        trackDelete(liveBuffers(), buffers[i]);
    }
}
inline void glBindBuffer(std::uint32_t target, std::uint32_t buffer) {
    (void)target;
    log().add("glBindBuffer " + std::to_string(buffer));
}
inline void glBufferData(std::uint32_t target, std::ptrdiff_t size,
                         const void* data, std::uint32_t usage) {
    (void)target;
    (void)data;
    (void)usage;
    log().add("glBufferData " + std::to_string(size));
}

inline void glGenVertexArrays(int count, std::uint32_t* arrays) {
    for (int i = 0; i < count; ++i) {
        arrays[i] = makeHandle();
        trackGen(liveVertexArrays(), arrays[i]);
    }
}
inline void glDeleteVertexArrays(int count, const std::uint32_t* arrays) {
    for (int i = 0; i < count; ++i) {
        trackDelete(liveVertexArrays(), arrays[i]);
    }
}
inline void glBindVertexArray(std::uint32_t array) {
    log().add("glBindVertexArray " + std::to_string(array));
}
inline void glVertexAttribPointer(std::uint32_t index, int size,
                                  std::uint32_t type, unsigned char normalized,
                                  int stride, const void* pointer) {
    (void)type;
    (void)normalized;
    (void)pointer;
    log().add("glVertexAttribPointer idx=" + std::to_string(index) +
              " size=" + std::to_string(size) + " stride=" + std::to_string(stride));
}
inline void glEnableVertexAttribArray(std::uint32_t index) {
    (void)index;
}
inline void glDisableVertexAttribArray(std::uint32_t index) {
    (void)index;
}

// Proc resolver for ge::gl::loadGL.
inline void* getProc(const char* name) {
    if (std::strcmp(name, "glClear") == 0) return reinterpret_cast<void*>(&glClear);
    if (std::strcmp(name, "glClearColor") == 0) return reinterpret_cast<void*>(&glClearColor);
    if (std::strcmp(name, "glViewport") == 0) return reinterpret_cast<void*>(&glViewport);
    if (std::strcmp(name, "glDrawElements") == 0) return reinterpret_cast<void*>(&glDrawElements);
    if (std::strcmp(name, "glEnable") == 0) return reinterpret_cast<void*>(&glEnable);
    if (std::strcmp(name, "glDisable") == 0) return reinterpret_cast<void*>(&glDisable);
    if (std::strcmp(name, "glBlendFunc") == 0) return reinterpret_cast<void*>(&glBlendFunc);
    if (std::strcmp(name, "glDepthFunc") == 0) return reinterpret_cast<void*>(&glDepthFunc);
    if (std::strcmp(name, "glLineWidth") == 0) return reinterpret_cast<void*>(&glLineWidth);
    if (std::strcmp(name, "glPixelStorei") == 0) return reinterpret_cast<void*>(&glPixelStorei);
    if (std::strcmp(name, "glCreateShader") == 0) return reinterpret_cast<void*>(&glCreateShader);
    if (std::strcmp(name, "glShaderSource") == 0) return reinterpret_cast<void*>(&glShaderSource);
    if (std::strcmp(name, "glCompileShader") == 0) return reinterpret_cast<void*>(&glCompileShader);
    if (std::strcmp(name, "glGetShaderiv") == 0) return reinterpret_cast<void*>(&glGetShaderiv);
    if (std::strcmp(name, "glGetShaderInfoLog") == 0) return reinterpret_cast<void*>(&glGetShaderInfoLog);
    if (std::strcmp(name, "glDeleteShader") == 0) return reinterpret_cast<void*>(&glDeleteShader);
    if (std::strcmp(name, "glCreateProgram") == 0) return reinterpret_cast<void*>(&glCreateProgram);
    if (std::strcmp(name, "glAttachShader") == 0) return reinterpret_cast<void*>(&glAttachShader);
    if (std::strcmp(name, "glLinkProgram") == 0) return reinterpret_cast<void*>(&glLinkProgram);
    if (std::strcmp(name, "glGetProgramiv") == 0) return reinterpret_cast<void*>(&glGetProgramiv);
    if (std::strcmp(name, "glGetProgramInfoLog") == 0) return reinterpret_cast<void*>(&glGetProgramInfoLog);
    if (std::strcmp(name, "glDeleteProgram") == 0) return reinterpret_cast<void*>(&glDeleteProgram);
    if (std::strcmp(name, "glUseProgram") == 0) return reinterpret_cast<void*>(&glUseProgram);
    if (std::strcmp(name, "glGetUniformLocation") == 0) return reinterpret_cast<void*>(&glGetUniformLocation);
    if (std::strcmp(name, "glUniformMatrix4fv") == 0) return reinterpret_cast<void*>(&glUniformMatrix4fv);
    if (std::strcmp(name, "glUniform1i") == 0) return reinterpret_cast<void*>(&glUniform1i);
    if (std::strcmp(name, "glUniform1f") == 0) return reinterpret_cast<void*>(&glUniform1f);
    if (std::strcmp(name, "glUniform3f") == 0) return reinterpret_cast<void*>(&glUniform3f);
    if (std::strcmp(name, "glUniform4f") == 0) return reinterpret_cast<void*>(&glUniform4f);
    if (std::strcmp(name, "glGenTextures") == 0) return reinterpret_cast<void*>(&glGenTextures);
    if (std::strcmp(name, "glDeleteTextures") == 0) return reinterpret_cast<void*>(&glDeleteTextures);
    if (std::strcmp(name, "glBindTexture") == 0) return reinterpret_cast<void*>(&glBindTexture);
    if (std::strcmp(name, "glTexImage2D") == 0) return reinterpret_cast<void*>(&glTexImage2D);
    if (std::strcmp(name, "glTexParameteri") == 0) return reinterpret_cast<void*>(&glTexParameteri);
    if (std::strcmp(name, "glActiveTexture") == 0) return reinterpret_cast<void*>(&glActiveTexture);
    if (std::strcmp(name, "glGenBuffers") == 0) return reinterpret_cast<void*>(&glGenBuffers);
    if (std::strcmp(name, "glDeleteBuffers") == 0) return reinterpret_cast<void*>(&glDeleteBuffers);
    if (std::strcmp(name, "glBindBuffer") == 0) return reinterpret_cast<void*>(&glBindBuffer);
    if (std::strcmp(name, "glBufferData") == 0) return reinterpret_cast<void*>(&glBufferData);
    if (std::strcmp(name, "glGenVertexArrays") == 0) return reinterpret_cast<void*>(&glGenVertexArrays);
    if (std::strcmp(name, "glDeleteVertexArrays") == 0) return reinterpret_cast<void*>(&glDeleteVertexArrays);
    if (std::strcmp(name, "glBindVertexArray") == 0) return reinterpret_cast<void*>(&glBindVertexArray);
    if (std::strcmp(name, "glVertexAttribPointer") == 0) return reinterpret_cast<void*>(&glVertexAttribPointer);
    if (std::strcmp(name, "glEnableVertexAttribArray") == 0) return reinterpret_cast<void*>(&glEnableVertexAttribArray);
    if (std::strcmp(name, "glDisableVertexAttribArray") == 0) return reinterpret_cast<void*>(&glDisableVertexAttribArray);
    return nullptr;
}

// Loads the mock into the engine and resets state. Call at the start of tests
// that exercise GL-backed code.
inline void install() {
    log().clear();
    failNextShaderCompile() = false;
    failNextLink() = false;
    liveBuffers().clear();
    liveTextures().clear();
    liveVertexArrays().clear();
    livePrograms().clear();
    liveShaders().clear();
    ge::gl::loadGL(&getProc);
}

} // namespace mockgl
