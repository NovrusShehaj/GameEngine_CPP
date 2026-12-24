// engine/include/graphics/gl_loader.h
// GL loader (PR-07/PR-13): a minimal, self-contained OpenGL 3.3 core function
// loader. Loaders like glad are generated code; to keep the M1 dependency list
// minimal and auditable this module declares exactly the entry points the
// engine uses and resolves them through a GLFW-style get-address proc.
//
// Usage: after making the context current, call
//   ge::gl::loadGL(getProcAddress);
// Call sites use the typed wrappers below; calling a wrapper before loadGL
// logs an error and no-ops instead of crashing (deterministic diagnostics).
#pragma once

#include <cstddef>
#include <cstdint>

namespace ge::gl
{

using GetProcFn = void* (*)(const char* name);

// Resolves all engine GL entry points. Returns false when the proc resolver is
// null or a required function cannot be resolved (deterministic failure).
bool loadGL(GetProcFn getProc);
// True after a successful loadGL call.
bool isLoaded();

// Typed GL wrappers (resolved through the loaded function table).
void Clear(std::uint32_t bits);
void ClearColor(float r, float g, float b, float a);
void Viewport(int x, int y, int width, int height);
void DrawElements(std::uint32_t mode, std::size_t count, std::uint32_t type, const void* indices);
void Enable(std::uint32_t capability);
void Disable(std::uint32_t capability);
void BlendFunc(std::uint32_t sfactor, std::uint32_t dfactor);
void DepthFunc(std::uint32_t func);
void LineWidth(float width);
void PixelStorei(std::uint32_t pname, int param);

std::uint32_t CreateShader(std::uint32_t type);
void ShaderSource(std::uint32_t shader, const char* source);
void CompileShader(std::uint32_t shader);
void GetShaderiv(std::uint32_t shader, std::uint32_t pname, int* params);
void GetShaderInfoLog(std::uint32_t shader, int maxLength, int* length, char* log);
void DeleteShader(std::uint32_t shader);

// Error and capability query (M1-09).
std::uint32_t GetError();
const unsigned char* GetString(std::uint32_t name);
void GetIntegerv(std::uint32_t pname, int* data);

// Offscreen readback for golden-image tests (M1-14).
void ReadPixels(int x, int y, int width, int height, std::uint32_t format, std::uint32_t type,
                void* pixels);
void PixelStoreiPackAlignment(int alignment);
void Finish();

// Framebuffer objects (M1-14 golden-image rendering into an offscreen target).
void GenFramebuffers(int count, std::uint32_t* framebuffers);
void DeleteFramebuffers(int count, const std::uint32_t* framebuffers);
void BindFramebuffer(std::uint32_t target, std::uint32_t framebuffer);
void FramebufferTexture2D(std::uint32_t target, std::uint32_t attachment,
                          std::uint32_t textureTarget, std::uint32_t texture, int level);
std::uint32_t CheckFramebufferStatus(std::uint32_t target);
void GenRenderbuffers(int count, std::uint32_t* renderbuffers);
void DeleteRenderbuffers(int count, const std::uint32_t* renderbuffers);
void BindRenderbuffer(std::uint32_t target, std::uint32_t renderbuffer);
void RenderbufferStorage(std::uint32_t target, std::uint32_t internalFormat, int width, int height);
void FramebufferRenderbuffer(std::uint32_t target, std::uint32_t attachment,
                             std::uint32_t renderbufferTarget, std::uint32_t renderbuffer);

// Releases the function table so a later context can reload cleanly.
void unloadGL();

// When enabled, every wrapper queries glGetError afterwards and logs a
// diagnostic on failure. Enabled by default in debug builds by the application
// (M1-09); tests enable it explicitly to assert that a bad call is reported.
void setErrorChecking(bool enabled);
bool errorCheckingEnabled();
// Number of GL errors observed since the last reset. Tests assert on this.
std::uint64_t errorCount();
void resetErrorCount();

std::uint32_t CreateProgram();
void AttachShader(std::uint32_t program, std::uint32_t shader);
void LinkProgram(std::uint32_t program);
void GetProgramiv(std::uint32_t program, std::uint32_t pname, int* params);
void GetProgramInfoLog(std::uint32_t program, int maxLength, int* length, char* log);
void DeleteProgram(std::uint32_t program);
void UseProgram(std::uint32_t program);
int GetUniformLocation(std::uint32_t program, const char* name);
void UniformMatrix4fv(int location, int count, bool transpose, const float* value);
void Uniform1i(int location, int value);
void Uniform1f(int location, float value);
void Uniform3f(int location, float x, float y, float z);
void Uniform4f(int location, float x, float y, float z, float w);

void GenTextures(int count, std::uint32_t* textures);
void DeleteTextures(int count, const std::uint32_t* textures);
void BindTexture(std::uint32_t target, std::uint32_t texture);
void TexImage2D(std::uint32_t target, int level, int internalFormat, int width, int height,
                int border, std::uint32_t format, std::uint32_t type, const void* data);
void TexParameteri(std::uint32_t target, std::uint32_t pname, int param);
void ActiveTexture(std::uint32_t unit);

void GenBuffers(int count, std::uint32_t* buffers);
void DeleteBuffers(int count, const std::uint32_t* buffers);
void BindBuffer(std::uint32_t target, std::uint32_t buffer);
void BufferData(std::uint32_t target, std::size_t size, const void* data, std::uint32_t usage);

void GenVertexArrays(int count, std::uint32_t* arrays);
void DeleteVertexArrays(int count, const std::uint32_t* arrays);
void BindVertexArray(std::uint32_t array);
void VertexAttribPointer(std::uint32_t index, int size, std::uint32_t type, bool normalized,
                         int stride, const void* pointer);
void EnableVertexAttribArray(std::uint32_t index);
void DisableVertexAttribArray(std::uint32_t index);

} // namespace ge::gl
