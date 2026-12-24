cmake_minimum_required(VERSION 3.25)
project(ShippingOptions LANGUAGES C CXX)
include(../../cmake/Shipping.cmake)
# Warnings are errors here, as in the engine build, so a profile warning that
# should not stop a release build would show up as a failure.
if(NOT MSVC)
    add_compile_options(-Werror)
endif()
add_executable(profile_probe main.cpp)
gameengine_shipping_target(profile_probe)
# The test edits the probe after training this way, to check stale profiles.
option(GE_PROBE_STALE "Change profile_probe's control flow after training" OFF)
if(GE_PROBE_STALE)
    target_compile_definitions(profile_probe PRIVATE GE_PROBE_STALE=1)
endif()
add_executable(profile_untrained untrained.cpp)
gameengine_shipping_target(profile_untrained)
