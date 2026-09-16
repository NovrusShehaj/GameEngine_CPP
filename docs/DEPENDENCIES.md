# Dependencies

The engine uses:

- CMake 3.16+
- A C++17 compiler
- GLFW 3.3+ (window/input; found via find_package or pkg-config)
- GLM (math; found via find_package or as headers)

The GL function loader is shipped inside this repository (`engine/src/graphics/gl_loader.cpp`, `engine/include/graphics/gl_loader.h`) and is not an external dependency.

## Installing prerequisites

- Debian/Ubuntu: `sudo apt install cmake libglfw3-dev libglm-dev`
- Fedora: `sudo dnf install cmake glfw-devel glm-devel`
- macOS: `brew install cmake glfw glm`
- Windows: install GLFW and glm via vcpkg, or set `GLFW3_DIR`/`glm_DIR` so CMake finds them.

## Vendored third-party code

None. All dependencies are consumed through CMake package discovery or documented system packages.
