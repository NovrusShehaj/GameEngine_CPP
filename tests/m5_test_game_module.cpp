// tests/m5_test_game_module.cpp
// A game module built twice, as module-a and module-b, for the hot-reload
// tests in m5_review_tests.cpp. Its saved state is its own tag followed by
// whatever state it was restored from, so a test can see what was carried.
#include "gameplay/game_module.h"

#include <cstdint>
#include <vector>

#if defined(_WIN32)
#define GE_TEST_MODULE_EXPORT extern "C" __declspec(dllexport)
#else
#define GE_TEST_MODULE_EXPORT extern "C" __attribute__((visibility("default")))
#endif

GE_TEST_MODULE_EXPORT ge::gameplay::GameModule* geCreateGameModule();
GE_TEST_MODULE_EXPORT void geDestroyGameModule(ge::gameplay::GameModule* module);
GE_TEST_MODULE_EXPORT std::uint32_t geGameModuleAbiVersion();

namespace ge_test_module
{

// An inline function with a static local and external linkage. GCC emits the
// static as STB_GNU_UNIQUE, which keeps the library mapped after dlclose: the
// case where reloading the same path used to bring back the old code.
inline int& instanceCount()
{
    static int count = 0;
    return count;
}

class TestModule final : public ge::gameplay::GameModule
{
public:
    TestModule()
    {
        ++instanceCount();
    }

    const char* name() const override
    {
        return GE_TEST_MODULE_NAME;
    }

    std::vector<std::uint8_t> saveState() const override
    {
        std::vector<std::uint8_t> state{static_cast<std::uint8_t>(GE_TEST_MODULE_TAG)};
        state.insert(state.end(), m_restored.begin(), m_restored.end());
        return state;
    }

    void restoreState(const std::vector<std::uint8_t>& state) override
    {
        m_restored = state;
    }

private:
    std::vector<std::uint8_t> m_restored;
};

} // namespace ge_test_module

GE_TEST_MODULE_EXPORT ge::gameplay::GameModule* geCreateGameModule()
{
    // The module's C ABI: the engine hands it back to geDestroyGameModule.
    return new ge_test_module::TestModule(); // NOLINT(cppcoreguidelines-owning-memory)
}

GE_TEST_MODULE_EXPORT void geDestroyGameModule(ge::gameplay::GameModule* module)
{
    delete module; // NOLINT(cppcoreguidelines-owning-memory)
}

GE_TEST_MODULE_EXPORT std::uint32_t geGameModuleAbiVersion()
{
    return ge::gameplay::kGameModuleAbiVersion;
}
