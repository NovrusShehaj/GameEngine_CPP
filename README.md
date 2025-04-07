# 3D Game Engine

A modern C++ 3D game engine built from scratch.

## Features

- Cross-platform rendering (OpenGL)
- Entity Component System (ECS) architecture
- Basic physics simulation
- Asset management system
- Scene management

## Dependencies

- CMake 3.15+
- C++17 compiler
- OpenGL 4.3+
- GLFW
- GLM
- (Optional) Assimp for model loading

## Building

```bash
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . --config Release
```

## Running the Demo
```bash
./games/demo/demo
```

## Directory Structure
- engine/: Core engine code
- games/: Example games using the engine
- assets/: Shared assets
- third_party/: External dependencies

## Contributing
Pull requests welcome! Please follow the existing code style.

## Core Implementation Steps

### 1. Window and Rendering Context

Start by creating a window with GLFW and setting up an OpenGL context:

```cpp
// engine/include/core/window.h
#pragma once
#include <GLFW/glfw3.h>

class Window {
public:
    Window(int width, int height, const char* title);
    ~Window();

    bool shouldClose() const;
    void swapBuffers();
    void pollEvents();

private:
    GLFWwindow* m_window;
};
```
