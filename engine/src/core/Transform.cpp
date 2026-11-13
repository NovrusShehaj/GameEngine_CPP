// engine/src/core/Transform.cpp (PR-11)
#include "core/Transform.h"

namespace ge
{
// Transform is header-only math; this TU anchors the module into the library
// and gives include-order regressions a home to fail in.
} // namespace ge
