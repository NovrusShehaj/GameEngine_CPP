// engine/src/core/events.cpp (PR-10)
#include "core/events.h"

namespace ge {

// Out-of-line base destructor anchors Event's vtable/typeinfo in the engine
// library so consumer TUs get it via the normal vague-linkage mechanism.
Event::~Event() = default;

} // namespace ge
