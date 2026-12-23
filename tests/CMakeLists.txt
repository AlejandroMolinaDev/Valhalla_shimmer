include(FetchContent)

FetchContent_Declare(Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG v3.16.1
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(Catch2)

list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
include(Catch)

# ---------------------------------------------------------------------------
# DSP tests (pure C++, no JUCE)
# ---------------------------------------------------------------------------
add_executable(DspTests
    TestHelpers.h
    DspTests.cpp)

target_link_libraries(DspTests PRIVATE AuroraBloomDSP Catch2::Catch2WithMain)
ab_set_strict_warnings(DspTests)
catch_discover_tests(DspTests DISCOVERY_MODE PRE_TEST)

# ---------------------------------------------------------------------------
# Frozen copy of the engine (namespace ab::refdsp): reference for NullTests and ab_bench
# ---------------------------------------------------------------------------
add_library(AuroraBloomRefDSP STATIC
    reference/DiffuserNetwork.cpp
    reference/GrainPitchShifter.cpp
    reference/LoopFilters.cpp
    reference/ShimmerEngine.cpp)

target_compile_features(AuroraBloomRefDSP PUBLIC cxx_std_20)
if(NOT MSVC)
    target_compile_options(AuroraBloomRefDSP PUBLIC -ffp-contract=off) # like AuroraBloomDSP
endif()

# Current engine vs reference, plus the audio-thread allocation check
add_executable(NullTests
    AllocationCounter.h
    AllocationCounter.cpp
    EngineConversion.h
    NullTests.cpp)

target_link_libraries(NullTests PRIVATE AuroraBloomDSP AuroraBloomRefDSP Catch2::Catch2WithMain)
ab_set_strict_warnings(NullTests)
catch_discover_tests(NullTests DISCOVERY_MODE PRE_TEST)

# CPU benchmark (run by hand, not a test)
add_executable(ab_bench
    EngineConversion.h
    Benchmark.cpp)
target_link_libraries(ab_bench PRIVATE AuroraBloomDSP AuroraBloomRefDSP)
ab_set_strict_warnings(ab_bench)

# ---------------------------------------------------------------------------
# Plugin-level tests (link the JUCE shared code of the plugin)
# ---------------------------------------------------------------------------
add_executable(PluginTests
    PluginTestHelpers.h
    AllocationCounter.h
    AllocationCounter.cpp
    RealtimeSafetyTests.cpp
    PluginTests.cpp
    KnobAudioTests.cpp
    EditorTests.cpp)

# The plugin's shared-code static library already contains the compiled JUCE
# modules; the tests only need the module headers on the include path.
target_include_directories(PluginTests PRIVATE ${JUCE_SOURCE_DIR}/modules)

target_link_libraries(PluginTests PRIVATE
    AuroraBloom
    Catch2::Catch2WithMain
    juce::juce_recommended_config_flags)

if(MSVC)
    target_compile_options(PluginTests PRIVATE /W4)
else()
    target_compile_options(PluginTests PRIVATE -Wall -Wextra)
endif()

catch_discover_tests(PluginTests DISCOVERY_MODE PRE_TEST)

# ---------------------------------------------------------------------------
# Offline renderer (WAV) used for listening tests, spectrograms and CPU timing
# ---------------------------------------------------------------------------
add_executable(ab_render RenderTool.cpp)
target_link_libraries(ab_render PRIVATE AuroraBloomDSP)
ab_set_strict_warnings(ab_render)
