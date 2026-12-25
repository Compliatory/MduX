cmake_minimum_required(VERSION 4.0.0)

# CMake still gates import std behind an experimental UUID. Fail explicitly when this project has
# not reviewed a newer CMake series instead of silently accepting an unknown gate value.
#
# 4.4 and 4.5 were reviewed for #382 and are not qualified. 4.4 compiles a target whose flags differ
# from the `std` target's against a synthesized copy of the std BMI, while the modules it imports
# from sibling targets were built against the original; GCC then refuses every such import with
# "import 'std' has CRC mismatch" (upstream: CMake issues 27930 and 28244). 4.5 also removes
# CMAKE_CXX_COMPILER_IMPORT_STD and CXX_MODULE_STD, which the availability check below relies on,
# and SpecLab v0.4.0 refuses it outright. Raise this ceiling only with a build that has passed.
if(CMAKE_VERSION VERSION_GREATER_EQUAL "4.4")
    message(FATAL_ERROR
        "CMake ${CMAKE_VERSION} has not been qualified for MduX import std support; use a 4.0-4.3 release.")
endif()
if(CMAKE_VERSION VERSION_GREATER_EQUAL "4.3")
    set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "451f2fe2-a8a2-47c3-bc32-94786d8fc91b")
else()
    set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "d0edc3af-4c50-42ea-a356-e2862fe7a444")
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(cmake/PreventInSourceBuilds.cmake)

project(MduX VERSION 0.9.0 DESCRIPTION "Modern C++23 Modules UI Library for Medical Devices" HOMEPAGE_URL "https://github.com/Compliatory/MduX" LANGUAGES CXX)

message(STATUS "CMAKE_EXPERIMENTAL_CXX_IMPORT_STD: ${CMAKE_EXPERIMENTAL_CXX_IMPORT_STD}")
message(STATUS "Compiler: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")

# Compiler version requirements for C++23 modules support
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS "19.40")
        message(FATAL_ERROR "MSVC 17.14 (Visual Studio 2022 version 17.10) or later is required for C++23 modules support. Current version: ${CMAKE_CXX_COMPILER_VERSION}")
    endif()
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # GCC 16, not 15. GCC 15 builds the library, but cannot build a test suite written against
    # SpecLab: reading a named module that transitively re-exports parts of `std` fails with
    # "failed to load pendings for 'std::_Sp_counted_ptr_inplace'", a defect in GCC's own std BMI
    # rather than in any code here or in SpecLab. It is also the compiler whose ICE keeps
    # VulkanSCTriangleExample excluded, and whose -Warray-bounds false positive on std::string
    # concatenation has failed CI on code the other two toolchains accept.
    #
    # Raising the floor rather than excluding the BDD suites on one leg: a test that does not run
    # on a supported compiler is a coverage hole that reads as coverage.
    if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS "16.0")
        message(FATAL_ERROR "GCC 16 or later is required. Current version: ${CMAKE_CXX_COMPILER_VERSION}")
    endif()
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS "20.0")
        message(FATAL_ERROR "Clang 20 or later is required for C++23 modules support. Current version: ${CMAKE_CXX_COMPILER_VERSION}")
    endif()
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
    message(FATAL_ERROR
        "AppleClang is unsupported. Apple Silicon macOS requires upstream LLVM/Clang 23.1.6; "
        "configure with --preset ninja-macos-clang.")
else()
    message(FATAL_ERROR "Unsupported compiler: ${CMAKE_CXX_COMPILER_ID}. MduX requires MSVC 17.14+, GCC 16+, or upstream Clang 20+ for C++23 modules support.")
endif()

if(APPLE AND NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    message(FATAL_ERROR
        "Unsupported Apple target '${CMAKE_SYSTEM_NAME}'. MduX supports Apple Silicon macOS only.")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64)$")
        message(FATAL_ERROR "MduX supports macOS only on Apple Silicon (arm64).")
    endif()
    if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        message(FATAL_ERROR
            "MduX on macOS requires upstream LLVM/Clang 23.1.6; AppleClang and GCC are unsupported.")
    endif()
    if(NOT CMAKE_CXX_COMPILER_VERSION VERSION_EQUAL "23.1.6")
        message(FATAL_ERROR
            "MduX's verified macOS compiler is upstream Clang 23.1.6 exactly; found "
            "${CMAKE_CXX_COMPILER_VERSION}.")
    endif()
    if(NOT CMAKE_VERSION VERSION_EQUAL "4.3.6")
        message(FATAL_ERROR "MduX's verified macOS CMake is 4.3.6 exactly; found ${CMAKE_VERSION}.")
    endif()
    function(_mdux_verify_llvm_archive_tool tool_path expected_name)
        get_filename_component(tool_name "${tool_path}" NAME)
        if(NOT tool_name STREQUAL expected_name)
            message(FATAL_ERROR
                "The macOS build requires ${expected_name}, but CMake selected '${tool_path}'. "
                "Configure with --preset ninja-macos-clang.")
        endif()

        execute_process(
            COMMAND "${tool_path}" --version
            RESULT_VARIABLE tool_result
            OUTPUT_VARIABLE tool_stdout
            ERROR_VARIABLE tool_stderr
        )
        string(CONCAT tool_banner "${tool_stdout}" "\n" "${tool_stderr}")
        if(NOT tool_result EQUAL 0 OR
           NOT tool_banner MATCHES "LLVM version 23\\.1\\.6([^0-9.]|$)")
            message(FATAL_ERROR
                "The macOS build requires LLVM 23.1.6 ${expected_name}; '${tool_path} --version' "
                "returned '${tool_banner}'.")
        endif()
    endfunction()

    _mdux_verify_llvm_archive_tool("${CMAKE_AR}" "llvm-ar")
    _mdux_verify_llvm_archive_tool("${CMAKE_RANLIB}" "llvm-ranlib")
endif()

# Generator validation.
#
# CMake implements C++ modules for the Ninja, Ninja Multi-Config and Visual Studio 17.4+
# generators only, and this project rules Visual Studio out separately because it cannot do
# `import std` (see the CXX_MODULE_STD block further down). That leaves the Ninja family.
#
# This check exists so that a plain `cmake ..` - which picks the platform default, "Unix
# Makefiles" on Linux - fails here with an actionable message. Without it, the first thing to
# notice is the `import std` check just below, which reads "not supported" because only the Ninja
# generators fill in `CMAKE_CXX_COMPILER_IMPORT_STD` - an error that never mentions the generator -
# or, past it, `find_package(Threads)`, which fails inside a try_compile with a CMake-internal
# backtrace. So this runs first, ahead of both.
if(NOT CMAKE_GENERATOR MATCHES "Ninja")
    message(FATAL_ERROR
        "MduX requires the Ninja generator, but CMake selected \"${CMAKE_GENERATOR}\".\n"
        "C++23 modules and `import std` are not supported by that generator.\n"
        "\n"
        "Configure with:\n"
        "    cmake .. -G Ninja\n"
        "\n"
        "Or set it once for the shell and omit the flag from then on:\n"
        "    export CMAKE_GENERATOR=Ninja        # Windows: set CMAKE_GENERATOR=Ninja\n"
        "\n"
        "If Ninja is missing: `apt install ninja-build`, `dnf install ninja-build`,\n"
        "or `winget install Ninja-build.Ninja`.")
endif()

# Check after the compiler/platform diagnostics so unsupported macOS combinations get the specific
# remediation rather than a generic missing-import-metadata error.
if(23 IN_LIST CMAKE_CXX_COMPILER_IMPORT_STD)
    message(STATUS "C++23 import std metadata available")
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL "19.40")
    message(STATUS "__CMAKE::CXX23 target NOT available, but MSVC ${CMAKE_CXX_COMPILER_VERSION} should support import std with /experimental:module")
else()
    message(FATAL_ERROR
        "The selected compiler and standard library do not provide C++23 import std support. "
        "CMAKE_CXX_COMPILER_IMPORT_STD='${CMAKE_CXX_COMPILER_IMPORT_STD}'.")
endif()

# Platform validation
if(NOT WIN32 AND
   NOT (CMAKE_SYSTEM_NAME STREQUAL "Linux") AND
   NOT (CMAKE_SYSTEM_NAME STREQUAL "Darwin"))
    message(FATAL_ERROR "MduX only supports Windows, Linux, and Apple Silicon macOS.")
endif()

# Force 64-bit architecture on Windows for Vulkan compatibility
if(WIN32)
    if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
        message(FATAL_ERROR "MduX requires 64-bit build on Windows for Vulkan compatibility. Please use 64-bit compiler.")
    endif()
endif()

# C++23 Modules support
set(CMAKE_CXX_SCAN_FOR_MODULES ON)
# Initialize every subsequently-created C++ target with import std support. Checking for CMake's
# internal target here is too early on Clang: CMake creates it while applying this property.
if(23 IN_LIST CMAKE_CXX_COMPILER_IMPORT_STD)
    set(CMAKE_CXX_MODULE_STD ON)
endif()

# Compiler-specific modules configuration
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fmodules>)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    # MSVC-specific modules configuration for C++23 and import std
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/experimental:module>)
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/std:c++latest>)
    # Source and execution character sets are both UTF-8. Without this MSVC reads sources in the
    # host's ANSI code page and, worse, encodes a universal-character-name like "²" into that
    # code page rather than into UTF-8 - so `Value::string("mm²")` is two bytes on GCC and
    # Clang and one byte on MSVC, and every test asserting on UTF-8 output fails on Windows only.
    # mdux.evidence.json validates its input as UTF-8 and emits UTF-8 unconditionally (ADR-007);
    # a build whose execution charset is anything else contradicts the format the library defines.
    #
    # Set through CMAKE_CXX_FLAGS rather than add_compile_options() on purpose. /utf-8 defines
    # _UTF8, and MSVC raises C5050 ("possible incompatible environment while importing module
    # 'std'") when a translation unit's macro environment differs from the one the std module was
    # built with. add_compile_options() does not reach CMake's internal __cmake_cxx_std_23 target,
    # so the flag has to be somewhere that target inherits too, or every import std becomes a
    # warning - and warnings are errors here.
    string(APPEND CMAKE_CXX_FLAGS " /utf-8")
endif()

# Module setup
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(StandardProjectSettings)
include(Cache)
include(CPM)
include(CompilerSettings)
include(Linker)
include(CompilerWarnings)
include(Sanitizers)
include(StaticAnalyzers)
include(Doxygen)
include(DependencySummaryTable)
include(MduXTrustZones)
include(MduXDeterminism)
include(MduXBuildInfo)
include(MduXBake)
include(MduXEmbedBlob)

# Artifact provenance for host tools (ADR-007): defines MduX::BuildInfo carrying
# MDUX_TOOL_VERSION and MDUX_GIT_SHA. Runs before any target is created so bakers can link it.
mdux_define_build_info()

# Bake aggregate targets, declared here rather than next to add_subdirectory(tools) below so
# this has no dependency on tools/ existing. They exist even with no artifact registered yet, so
# `--target mdux-bake-all` succeeds trivially rather than failing with "no such target".
mdux_declare_bake_targets()

# Build options
option(MDUX_BUILD_EXAMPLES "Build MduX examples" ON)
option(MDUX_BUILD_TESTS "Build MduX tests" ON)
option(MDUX_BUILD_DOCS "Build MduX documentation" OFF)
option(MDUX_ENABLE_REGULATORY_DOCS "Generate regulatory compliance documentation" ON)

# Target architecture - C++23 modules approach
#
# Trust zones (ADR-004): MduXCore is the governed zone - std only, no Vulkan, no
# windowing - checked mechanically by mdux_verify_trust_zones() at the bottom of
# this file. MduX is the adapter zone: it PUBLIC-links MduXCore plus Vulkan, so
# existing consumers of MduX::MduX are unaffected and get MduXCore transitively.
add_library(MduXCore)
add_library(MduX::Core ALIAS MduXCore)
set_target_properties(MduXCore PROPERTIES EXPORT_NAME Core)

add_library(MduX)
add_library(MduX::MduX ALIAS MduX)
add_library(MduX_options INTERFACE)
add_library(MduX_warnings INTERFACE)

# Compiler warnings are configuration-only and carry no runtime or adapter
# dependency, so this interface target is part of the governed graph too.
mdux_declare_governed(MduXCore)
mdux_declare_governed(MduX_warnings)

# Floating-point determinism (ADR-008, issue #59). Applied to the whole governed
# target rather than to src/ml/Kernels.cpp alone: the kernels are what the rule
# exists for, but no governed module has any business being compiled with
# contraction or fast-math, and a target-wide setting cannot be defeated by
# someone adding a second ML source file and forgetting the per-source property.
mdux_enforce_fp_determinism(MduXCore)

# MduXCore's own module sources. Deliberately does not link MduX_options - that
# interface target carries Vulkan::Vulkan (see the find_package(Vulkan) block
# below), which a governed target must never reach, transitively or otherwise.
target_sources(MduXCore
    PUBLIC
        FILE_SET CXX_MODULES
        BASE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/include
        FILES
            include/mdux/core/Units.cppm
            include/mdux/core/Result.cppm
            include/mdux/evidence/Digest.cppm
            include/mdux/evidence/Json.cppm
            include/mdux/evidence/Report.cppm
            include/mdux/governance/Governance.cppm
            include/mdux/governance/Compliance.cppm
            include/mdux/shader/Schema.cppm
            include/mdux/ml/Schema.cppm
            include/mdux/ml/Kernels.cppm
            include/mdux/ml/Runtime.cppm
            include/mdux/draw/Draw.cppm
            include/mdux/image/Schema.cppm
            include/mdux/theme/Schema.cppm
            include/mdux/icon/Schema.cppm
            include/mdux/font/Schema.cppm
            include/mdux/text/Draw.cppm
            include/mdux/text/Schema.cppm
            include/mdux/medui/Schema.cppm
            include/mdux/medui/Compose.cppm
            include/mdux/medui/Field.cppm
            include/mdux/medui/Input.cppm
            include/mdux/medui/Motion.cppm
            include/mdux/medui/Notice.cppm
            include/mdux/medui/Snapshot.cppm
            include/mdux/medui/Confirm.cppm
            include/mdux/medui/Lock.cppm
            include/mdux/medui/Quantity.cppm
            include/mdux/medui/Limits.cppm
            include/mdux/medui/Cost.cppm
            include/mdux/medui/Reading.cppm
            include/mdux/medui/Screen.cppm
            include/mdux/medui/Navigation.cppm
            include/mdux/medui/Sweep.cppm
            include/mdux/medui/Trace.cppm
            include/mdux/medui/Viewport.cppm
            include/mdux/medui/Scenario.cppm
            include/mdux/verify/Verify.cppm
    PRIVATE
        src/evidence/Digest.cpp
        src/evidence/Json.cpp
        src/evidence/Report.cpp
        src/shader/Schema.cpp
        src/ml/Kernels.cpp
        src/ml/Runtime.cpp
        src/draw/Draw.cpp
        src/image/Schema.cpp
        src/theme/Schema.cpp
        src/icon/Schema.cpp
        src/font/Schema.cpp
        src/text/Draw.cpp
        src/text/Schema.cpp
        src/medui/Field.cpp
        src/medui/Reading.cpp
        src/medui/Screen.cpp
        src/medui/Navigation.cpp
        src/medui/Sweep.cpp
        src/medui/Trace.cpp
        src/medui/Viewport.cpp
        src/verify/Verify.cpp
        src/governance/Governance.cpp
        src/governance/Justification.cpp
        src/governance/Program.cpp
        src/governance/Compliance.cpp
)
target_compile_features(MduXCore PUBLIC cxx_std_23)
target_include_directories(MduXCore PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)

if(23 IN_LIST CMAKE_CXX_COMPILER_IMPORT_STD)
    set_target_properties(MduXCore PROPERTIES CXX_MODULE_STD ON)
endif()

if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    target_compile_options(MduXCore PRIVATE /experimental:module /std:c++latest)
endif()

# C++23 modules configuration
target_sources(MduX
    PUBLIC
        FILE_SET CXX_MODULES
        BASE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/include
        FILES
            include/mdux/render/VulkanRenderer.cppm
            include/mdux/render/Offscreen.cppm
            include/mdux/mdux.cppm
            include/mdux/vulkansc/MemoryPoolManager.cppm
            include/mdux/vulkansc/DeviceObjectManager.cppm
    PRIVATE
        src/render/VulkanRenderer.cpp
        src/render/Offscreen.cpp
        src/mdux.cpp
        src/vulkansc/MemoryPoolManager.cpp
        src/vulkansc/DeviceObjectManager.cpp
)

target_compile_features(MduX_options INTERFACE cxx_std_23)

# Only set CXX_MODULE_STD when compiler metadata advertises it.
if(23 IN_LIST CMAKE_CXX_COMPILER_IMPORT_STD)
    set_target_properties(MduX PROPERTIES CXX_MODULE_STD ON)
    message(STATUS "CXX_MODULE_STD enabled for MduX target")
else()
    message(STATUS "CXX_MODULE_STD disabled - compiler metadata unavailable")
endif()

target_include_directories(MduX PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)

# MSVC-specific import std configuration
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    target_compile_options(MduX PRIVATE /experimental:module)
    target_compile_options(MduX PRIVATE /std:c++latest)
    # Ensure import std is available
    target_compile_options(MduX_options INTERFACE /experimental:module)
    target_compile_options(MduX_options INTERFACE /std:c++latest)
endif()

# Configuration application
configure_compiler_settings(MduX_options)
configure_medical_compliance(MduX_options ${PROJECT_VERSION_MAJOR} ${PROJECT_VERSION_MINOR} ${PROJECT_VERSION_PATCH})
configure_vulkan_definitions(MduX_options)
configure_linker(MduX_options)
set_project_warnings(MduX_warnings)

# Note: Removed -Wnull-dereference from CompilerWarnings.cmake to fix GCC 15 + import std compatibility
# Coverage goes on MduX_options; sanitizer flags go on CMAKE_CXX_FLAGS for the whole build (#360),
# so this must stay before the first add_subdirectory(). See cmake/Sanitizers.cmake.
enable_sanitizers(MduX_options)


# FindVulkan honours the VULKAN_SDK environment variable the LunarG installer sets, on Windows
# as everywhere else, so no hardcoded SDK paths are searched here.
find_package(Vulkan REQUIRED)

find_package(Threads REQUIRED)
target_link_libraries(MduX_options INTERFACE Vulkan::Vulkan Threads::Threads)

# MduX is now a pure Vulkan complement library - no windowing dependencies needed

# Windows runtime library configuration
if(MSVC)
    set_property(TARGET MduX_options MduX_warnings PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

# Target linking
# A sanitizer build instruments MduXCore's objects, so whatever links them needs the sanitizer
# runtime (#360). CMAKE_CXX_FLAGS provides it inside this build only; an INTERFACE link option is
# exported with the target, and reaches MduX's consumers through its PUBLIC link to MduXCore. A link
# option, not a link library, so the governed graph mdux_verify_trust_zones() inspects is unchanged.
if(MDUX_SANITIZER_LINK_OPTION)
    target_link_options(MduXCore INTERFACE ${MDUX_SANITIZER_LINK_OPTION})
endif()

target_link_libraries(MduX PUBLIC MduX::Core MduX_options)
target_link_libraries(MduX PRIVATE MduX_warnings)
target_link_libraries(MduXCore PRIVATE MduX_warnings)

# Subdirectories
#
# tools/ comes before tests/ so the test targets can link MduX::ToolsCommon. It is not gated on
# an option: the bakers under tools/ are what produce every committed artifact, so a build that
# skipped them could not run `ctest -L evidence` at all (ADR-007).
add_subdirectory(tools)

# Baked artifacts (ADR-007). Declared here rather than in tools/ because a bake is a property of
# the repository, not of the tool that happens to produce it - and because mdux_bake_artifact()
# requires its TOOL target to exist already.
#
# Each call registers three things: a build-time bake into the build tree, a `-update` target that
# stages the result into generated/ (the only path in the build permitted to write into the source
# tree), and an `evidence.<kind>.<id>` test that byte-compares the two. A normal build never
# writes into generated/; CI's "Verify no source-tree writes" step depends on that.
mdux_bake_artifact(
    KIND shader
    ID mdux-ui
    TOOL mdux-shaderbake
    RECIPE recipes/shader/mdux-ui.toml
    SOURCES
        recipes/shader/mdux-ui/ui.vert.spv
        recipes/shader/mdux-ui/ui.frag.spv
    OUTPUTS
        package.json
        report.json
        shaders.spv
)

# The triangle example's shaders (issue #122), so the example stops loading SPIR-V from the
# working directory at runtime. Also the first package with an empty contract - no descriptors,
# no push constants - which mdux-ui never exercises.
# The ECG demonstrator model (epic #18, ADR-008). Its weights are synthetic and carry no clinical
# validity - the recipe says so at length, and so does generate-demonstrator-weights.py beside it.
#
# Registered here for the same reason the shader packages are: the artifact is a property of the
# repository, and mdux_bake_artifact() requires its TOOL target to exist already.
mdux_bake_artifact(
    KIND model
    ID ecg-demo
    TOOL mdux-mlbake
    RECIPE recipes/model/ecg-demo.toml
    SOURCES
        recipes/model/ecg-demo/ecg-demo.safetensors
    OUTPUTS
        package.json
        report.json
        weights.bin
)

# The second weight set, baked from the same architecture. It exists so that issue #64's
# weight-swap test has two real committed packages to compare rather than a fixture it built
# itself - the claim being proved is about committed artifacts, so the test has to use them.
mdux_bake_artifact(
    KIND model
    ID ecg-demo-alt
    TOOL mdux-mlbake
    RECIPE recipes/model/ecg-demo-alt.toml
    SOURCES
        recipes/model/ecg-demo/ecg-demo-alt.safetensors
    OUTPUTS
        package.json
        report.json
        weights.bin
)

# The first font package (#160, S4). Its source is a third-party font redistributed unmodified -
# see recipes/font/dejavu-ui.toml for the provenance and license, and
# docs/governance/soup-register.toml for its SOUP entry. Registered last of the four because it is
# the only bake that reads a binary this repository did not produce.
mdux_bake_artifact(
    KIND font
    ID dejavu-ui
    TOOL mdux-textbake
    RECIPE recipes/font/dejavu-ui.toml
    SOURCES
        recipes/font/dejavu-ui/DejaVuSans.ttf
        recipes/font/noto-sans/NotoSans-Regular.ttf
        # The strings the atlas is subset to (#453): the recipe's [subset] table lists them, and the bake reads each.
        recipes/text/chart-panel-en-us.toml
        recipes/text/chart-panel-fr-fr.toml
        recipes/text/chart-panel-ru-ru.toml
        recipes/text/chart-panel-vi-vn.toml
        recipes/text/table-panel-en-us.toml
        recipes/text/table-panel-fr-fr.toml
        recipes/text/table-panel-ru-ru.toml
        recipes/text/table-panel-vi-vn.toml
        recipes/text/choice-panel-en-us.toml
        recipes/text/choice-panel-fr-fr.toml
        recipes/text/choice-panel-ru-ru.toml
        recipes/text/choice-panel-vi-vn.toml
        recipes/text/endoscope-monitor-en-us.toml
        recipes/text/endoscope-monitor-fr-fr.toml
        recipes/text/endoscope-monitor-ru-ru.toml
        recipes/text/endoscope-monitor-vi-vn.toml
        recipes/text/locale-panel-en-us.toml
        recipes/text/locale-panel-fr-fr.toml
        recipes/text/locale-panel-ru-ru.toml
        recipes/text/locale-panel-vi-vn.toml
        recipes/text/schedule-panel-en-us.toml
        recipes/text/schedule-panel-fr-fr.toml
        recipes/text/schedule-panel-ru-ru.toml
        recipes/text/schedule-panel-vi-vn.toml
        recipes/text/range-panel-en-us.toml
        recipes/text/alarm-panel-en-us.toml
        recipes/text/alarm-panel-fr-fr.toml
        recipes/text/alarm-panel-ru-ru.toml
        recipes/text/alarm-panel-vi-vn.toml
        recipes/text/tile-panel-en-us.toml
        recipes/text/tile-panel-fr-fr.toml
        recipes/text/tile-panel-ru-ru.toml
        recipes/text/tile-panel-vi-vn.toml
        recipes/text/grouping-panel-en-us.toml
        recipes/text/grouping-panel-fr-fr.toml
        recipes/text/grouping-panel-ru-ru.toml
        recipes/text/grouping-panel-vi-vn.toml
        recipes/text/pager-panel-en-us.toml
        recipes/text/pager-panel-fr-fr.toml
        recipes/text/pager-panel-ru-ru.toml
        recipes/text/pager-panel-vi-vn.toml
        recipes/text/selection-panel-en-us.toml
        recipes/text/button-panel-en-us.toml
        recipes/text/range-panel-fr-fr.toml
        recipes/text/selection-panel-fr-fr.toml
        recipes/text/button-panel-fr-fr.toml
        recipes/text/range-panel-ru-ru.toml
        recipes/text/selection-panel-ru-ru.toml
        recipes/text/button-panel-ru-ru.toml
        recipes/text/range-panel-vi-vn.toml
        recipes/text/selection-panel-vi-vn.toml
        recipes/text/button-panel-vi-vn.toml
        recipes/text/typography-panel-en-us.toml
        recipes/text/typography-panel-fr-fr.toml
        recipes/text/typography-panel-ru-ru.toml
        recipes/text/typography-panel-vi-vn.toml
        recipes/text/scalar-panel-en-us.toml
        recipes/text/scalar-panel-fr-fr.toml
        recipes/text/scalar-panel-ru-ru.toml
        recipes/text/scalar-panel-vi-vn.toml
        recipes/text/gallery-content-en-us.toml
        recipes/text/gallery-content-fr-fr.toml
        recipes/text/gallery-content-ru-ru.toml
        recipes/text/gallery-content-vi-vn.toml
    OUTPUTS
        package.json
        report.json
        atlas.bin
)

# The first right-to-left locale, as a candidate (#554, ADR-088): DejaVu Sans for Arabic, a package of its own so that no
# left-to-right package is touched by it, and the fixture strings it is baked for. Nothing here approves `ar-SA`.
mdux_bake_artifact(
    KIND font
    ID dejavu-rtl
    TOOL mdux-textbake
    RECIPE recipes/font/dejavu-rtl.toml
    SOURCES
        recipes/font/dejavu-ui/DejaVuSans.ttf
        recipes/text/rtl-fixture-ar-sa.toml
    OUTPUTS
        package.json
        report.json
        atlas.bin
)
mdux_bake_artifact(
    KIND text
    ID rtl-fixture-ar-sa
    TOOL mdux-textbake
    RECIPE recipes/text/rtl-fixture-ar-sa.toml
    SOURCES
        generated/font/dejavu-rtl/package.json
        generated/font/dejavu-rtl/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)

# The other typography roles' fonts (#452, ADR-040): one package per (font, size, weight), each its own
# evidence entry, all in 512x256 pages so that a screen's fonts stack into one coverage image.
mdux_bake_artifact(
    KIND font
    ID dejavu-ui-12
    TOOL mdux-textbake
    RECIPE recipes/font/dejavu-ui-12.toml
    SOURCES
        recipes/font/dejavu-ui/DejaVuSans.ttf
        recipes/text/typography-panel-en-us.toml
        recipes/text/typography-panel-fr-fr.toml
        recipes/text/typography-panel-ru-ru.toml
        recipes/text/typography-panel-vi-vn.toml
        recipes/text/gallery-content-en-us.toml
        recipes/text/gallery-content-fr-fr.toml
        recipes/text/gallery-content-ru-ru.toml
        recipes/text/gallery-content-vi-vn.toml
    OUTPUTS
        package.json
        report.json
        atlas.bin
)
mdux_bake_artifact(
    KIND font
    ID dejavu-ui-bold-24
    TOOL mdux-textbake
    RECIPE recipes/font/dejavu-ui-bold-24.toml
    SOURCES
        recipes/font/dejavu-ui/DejaVuSans-Bold.ttf
        recipes/text/typography-panel-en-us.toml
        recipes/text/typography-panel-fr-fr.toml
        recipes/text/typography-panel-ru-ru.toml
        recipes/text/typography-panel-vi-vn.toml
        recipes/text/gallery-content-en-us.toml
        recipes/text/gallery-content-fr-fr.toml
        recipes/text/gallery-content-ru-ru.toml
        recipes/text/gallery-content-vi-vn.toml
    OUTPUTS
        package.json
        report.json
        atlas.bin
)
mdux_bake_artifact(
    KIND font
    ID dejavu-digits-bold-40
    TOOL mdux-textbake
    RECIPE recipes/font/dejavu-digits-bold-40.toml
    SOURCES
        recipes/font/dejavu-ui/DejaVuSans-Bold.ttf
    OUTPUTS
        package.json
        report.json
        atlas.bin
)

# The first governed raster image (#256). QOI decoding exists only in MduXImageBakeLib; the
# device-facing libraries consume this committed package and raw RGBA8 sidecar and never link the
# decoder. The small source generator beside the asset makes the demonstrator reproducible, while
# the QOI file remains the baker's reviewed input.
mdux_bake_artifact(
    KIND image
    ID brand-mark
    TOOL mdux-imagebake
    RECIPE recipes/image/brand-mark.toml
    SOURCES
        recipes/image/brand-mark/brand-mark.qoi
    OUTPUTS
        package.json
        report.json
        pixels.rgba
)

# The picture of the RegionSelector demonstration screen (#549).
mdux_bake_artifact(
    KIND image
    ID body-map
    TOOL mdux-imagebake
    RECIPE recipes/image/body-map.toml
    SOURCES
        recipes/image/body-map/body-map.qoi
    OUTPUTS
        package.json
        report.json
        pixels.rgba
)

# The baked themes (#398, A4): the colour every `Theme.Colors.<Token>` resolves to, one package per
# appearance. They come before the screens because a screen approves each theme by id and canonical
# digest, in the order its recipe lists them - that order is the run-time selector's closed set.
foreach(theme IN ITEMS light dark high-contrast)
    mdux_bake_artifact(
        KIND theme
        ID ${theme}
        TOOL mdux-themebake
        RECIPE recipes/theme/${theme}.toml
        OUTPUTS
            package.json
            report.json
    )
endforeach()

# The interface symbols (#448): original bitmaps decomposed into solid rectangles. Before the screens,
# which copy the geometry of the symbols they name and record the package by digest.
mdux_bake_artifact(
    KIND icon
    ID ui-symbols
    TOOL mdux-iconbake
    RECIPE recipes/icon/ui-symbols.toml
    SOURCES
        recipes/icon/ui-symbols/battery-full-24.txt
        recipes/icon/ui-symbols/battery-low-24.txt
        recipes/icon/ui-symbols/battery-charging-24.txt
        recipes/icon/ui-symbols/mains-on-24.txt
        recipes/icon/ui-symbols/mains-off-24.txt
        recipes/icon/ui-symbols/link-up-24.txt
        recipes/icon/ui-symbols/link-down-24.txt
        recipes/icon/ui-symbols/signal-good-24.txt
        recipes/icon/ui-symbols/signal-weak-24.txt
        recipes/icon/ui-symbols/signal-none-24.txt
        recipes/icon/ui-symbols/storage-free-24.txt
        recipes/icon/ui-symbols/storage-full-24.txt
        recipes/icon/ui-symbols/warning-24.txt
        recipes/icon/ui-symbols/warning-48.txt
        recipes/icon/ui-symbols/check-24x22.txt
        recipes/icon/ui-symbols/arrow-forward-24x24.txt
    OUTPUTS
        package.json
        report.json
)

# The unit table (#450). Before the screens, which write a unit's symbol into each range control's
# rendering.
mdux_bake_artifact(
    KIND unit
    ID ui-units
    TOOL mdux-unitbake
    RECIPE recipes/unit/ui-units.toml
    OUTPUTS
        package.json
        report.json
)

# The on-screen keyboard layouts (#488). Before the screens, which copy each approved locale's keys into
# every `Keyboard` node.
mdux_bake_artifact(
    KIND keyboard
    ID latin-en-us
    TOOL mdux-kbdbake
    RECIPE recipes/keyboard/latin-en-us.toml
    OUTPUTS
        package.json
        report.json
)

mdux_bake_artifact(
    KIND keyboard
    ID latin-fr-fr
    TOOL mdux-kbdbake
    RECIPE recipes/keyboard/latin-fr-fr.toml
    OUTPUTS
        package.json
        report.json
)

mdux_bake_artifact(
    KIND keyboard
    ID cyrillic-ru-ru
    TOOL mdux-kbdbake
    RECIPE recipes/keyboard/cyrillic-ru-ru.toml
    OUTPUTS
        package.json
        report.json
)

mdux_bake_artifact(
    KIND keyboard
    ID latin-vi-vn
    TOOL mdux-kbdbake
    RECIPE recipes/keyboard/latin-vi-vn.toml
    OUTPUTS
        package.json
        report.json
)

# The first committed text package (#235), and the artifact that lets a screen carry text at all.
#
# `SOURCES` names a file under generated/ deliberately. The input is the *committed* font package,
# not the one this build happens to produce - a text package positioned against an atlas that only
# exists in somebody's build tree would be evidence of nothing. Listing it here is what makes
# re-baking the font invalidate this artifact rather than leaving it describing an atlas that moved.
#
# It is placed between the font and the screen for a reader's benefit and for nothing else:
# registration order is **not** an execution order, and `mdux-bake-update` may stage this package
# after the screen that consumes it has already been baked against the previous one. See
# cmake/MduXBake.cmake, "Artifacts that consume other artifacts", for why that is contained and what
# the workflow is.
mdux_bake_artifact(
    KIND text
    ID endoscope-monitor-en-us
    TOOL mdux-textbake
    RECIPE recipes/text/endoscope-monitor-en-us.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)

# The second locale for the same screen (#318). A text package is one locale's positioned glyph
# runs, so a second locale is a second recipe producing a second package; the screen recipe below
# lists both, and `checkTextBudgets()` measures every box against the widest of the two. This is
# also the first package whose glyphs include composites - `ARRÊT` carries `Ê` - which the font
# baker now flattens on the host.
mdux_bake_artifact(
    KIND text
    ID endoscope-monitor-fr-fr
    TOOL mdux-textbake
    RECIPE recipes/text/endoscope-monitor-fr-fr.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)

mdux_bake_artifact(
    KIND shader
    ID triangle
    TOOL mdux-shaderbake
    RECIPE recipes/shader/triangle.toml
    SOURCES
        recipes/shader/triangle/triangle.vert.spv
        recipes/shader/triangle/triangle.frag.spv
    OUTPUTS
        package.json
        report.json
        shaders.spv
)

# A Tier 1 locale: Russian, which puts Cyrillic through the path (#401).
mdux_bake_artifact(
    KIND text
    ID endoscope-monitor-ru-ru
    TOOL mdux-textbake
    RECIPE recipes/text/endoscope-monitor-ru-ru.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)

# A Tier 1 locale: Vietnamese, whose letters carry stacked marks as precomposed glyphs (#401).
mdux_bake_artifact(
    KIND text
    ID endoscope-monitor-vi-vn
    TOOL mdux-textbake
    RECIPE recipes/text/endoscope-monitor-vi-vn.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)

# The first compiled screen (issue #198). Registered through mdux_compile_screen(), which is a thin
# front for mdux_bake_artifact() - a screen earns the same build-tree bake, the same -update target
# and the same evidence.screen.<id> byte comparison as a font or a shader, because nothing about a
# screen justifies weaker evidence than its neighbours.
#
# It draws text since #235, which is what puts the text-budget stage (#195) over a committed
# artifact rather than only over packages a test builds: `checkTextBudgets()` measures the screen's
# label against the widest translation the recipe's approved locales carry.
#
# The two packages are named as SOURCES so the screen re-bakes when either moves. A forgotten entry
# would not fail - it would make the committed screen quietly stop matching the text it was compiled
# against, which is the drift the whole artifact exists to make impossible.
include(cmake/MduXCompileScreen.cmake)
mdux_compile_screen(
    ID endoscope-monitor
    RECIPE recipes/screen/endoscope-monitor.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/text/endoscope-monitor-en-us/package.json
        # The sidecar too, and not as belt and braces: `loadLocales()` reads these bytes directly
        # and records their digest among the screen's inputs. The package also records that digest,
        # but every file a custom command reads is a dependency in its own right; otherwise an
        # independently changed or damaged sidecar would not even ask the screen bake to validate it.
        generated/text/endoscope-monitor-en-us/runs.bin
        # The fr-FR package and its sidecar, same reasoning - the screen is measured against both
        # locales' runs, so a change to either must re-bake it (#318).
        generated/text/endoscope-monitor-fr-fr/package.json
        generated/text/endoscope-monitor-fr-fr/runs.bin
        generated/text/endoscope-monitor-ru-ru/package.json
        generated/text/endoscope-monitor-ru-ru/runs.bin
        generated/text/endoscope-monitor-vi-vn/package.json
        generated/text/endoscope-monitor-vi-vn/runs.bin
        generated/image/brand-mark/package.json
        generated/image/brand-mark/pixels.rgba
        # The unit its numeric template names (#496).
        generated/unit/ui-units/package.json
        # The themes the screen approves by digest, in selector order (#398): a change to any of
        # them must re-bake the screen, or its approval manifest would name a theme that moved.
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        # The atlas, for the same reason applied to the second stage (#254): `loadLocale()` reads
        # the file the font package names and checks its digest, so the glyphs the verification
        # renders come from these bytes. Without the edge, an atlas changed on its own leaves all
        # four outputs newer than their inputs, ninja skips the bake, and evidence.screen.<id>
        # compares a bundle no producer re-derived - a pass that means nothing.
        generated/font/dejavu-ui/atlas.bin
)

# A screen of nested containers (issue #400, A6): a Column holding a Grid and an Overlay. It exists
# to carry the local-extension containers (A2-DRAFT-A6) over the whole path - solved, baked,
# byte-compared and rendered - and draws no text, so it names only the brand-mark image.
mdux_compile_screen(
    ID container-layout
    RECIPE recipes/screen/container-layout.toml
    SOURCES
        generated/image/brand-mark/package.json
        generated/image/brand-mark/pixels.rgba
)

# A message longer than one line (#402, F9): the committed text packages carry its line breaks per
# locale, and the compiler budgets its box in every one of them.
mdux_compile_screen(
    ID notice-panel
    RECIPE recipes/screen/notice-panel.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/text/endoscope-monitor-en-us/package.json
        generated/text/endoscope-monitor-en-us/runs.bin
        generated/text/endoscope-monitor-fr-fr/package.json
        generated/text/endoscope-monitor-fr-fr/runs.bin
        generated/text/endoscope-monitor-ru-ru/package.json
        generated/text/endoscope-monitor-ru-ru/runs.bin
        generated/text/endoscope-monitor-vi-vn/package.json
        generated/text/endoscope-monitor-vi-vn/runs.bin
)

# A `Paragraph` under each overflow policy and a `Divider` (#447), in every approved theme.
mdux_compile_screen(
    ID paragraph-panel
    RECIPE recipes/screen/paragraph-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/text/endoscope-monitor-en-us/package.json
        generated/text/endoscope-monitor-en-us/runs.bin
        generated/text/endoscope-monitor-fr-fr/package.json
        generated/text/endoscope-monitor-fr-fr/runs.bin
        generated/text/endoscope-monitor-ru-ru/package.json
        generated/text/endoscope-monitor-ru-ru/runs.bin
        generated/text/endoscope-monitor-vi-vn/package.json
        generated/text/endoscope-monitor-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-ui/atlas.bin
)

# `Icon` nodes over the baked symbols (#448), in every approved theme.
mdux_compile_screen(
    ID icon-panel
    RECIPE recipes/screen/icon-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/icon/ui-symbols/package.json
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

# `QrCode` and `Barcode` nodes (#493): the frame must scan to each payload in every approved theme.
mdux_compile_screen(
    ID mark-panel
    RECIPE recipes/screen/mark-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

# The five choice controls (#449), in every approved theme, with their own words.
mdux_bake_artifact(
    KIND text
    ID selection-panel-en-us
    TOOL mdux-textbake
    RECIPE recipes/text/selection-panel-en-us.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID choice-panel-en-us
    TOOL mdux-textbake
    RECIPE recipes/text/choice-panel-en-us.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID selection-panel-fr-fr
    TOOL mdux-textbake
    RECIPE recipes/text/selection-panel-fr-fr.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID choice-panel-fr-fr
    TOOL mdux-textbake
    RECIPE recipes/text/choice-panel-fr-fr.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID selection-panel-ru-ru
    TOOL mdux-textbake
    RECIPE recipes/text/selection-panel-ru-ru.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID choice-panel-ru-ru
    TOOL mdux-textbake
    RECIPE recipes/text/choice-panel-ru-ru.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID selection-panel-vi-vn
    TOOL mdux-textbake
    RECIPE recipes/text/selection-panel-vi-vn.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID choice-panel-vi-vn
    TOOL mdux-textbake
    RECIPE recipes/text/choice-panel-vi-vn.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)

mdux_compile_screen(
    ID choice-panel
    RECIPE recipes/screen/choice-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/text/choice-panel-en-us/package.json
        generated/text/choice-panel-en-us/runs.bin
        generated/text/choice-panel-fr-fr/package.json
        generated/text/choice-panel-fr-fr/runs.bin
        generated/text/choice-panel-ru-ru/package.json
        generated/text/choice-panel-ru-ru/runs.bin
        generated/text/choice-panel-vi-vn/package.json
        generated/text/choice-panel-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-ui/atlas.bin
)

# The button families (#487), with their own words.
foreach(locale en-us fr-fr ru-ru vi-vn)
    mdux_bake_artifact(
        KIND text
        ID button-panel-${locale}
        TOOL mdux-textbake
        RECIPE recipes/text/button-panel-${locale}.toml
        SOURCES
            generated/font/dejavu-ui/package.json
            generated/font/dejavu-ui/report.json
            recipes/font/dejavu-ui/DejaVuSans.ttf
        OUTPUTS
            package.json
            report.json
            runs.bin
    )
endforeach()

mdux_compile_screen(
    ID button-panel
    RECIPE recipes/screen/button-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/text/button-panel-en-us/package.json
        generated/text/button-panel-en-us/runs.bin
        generated/text/button-panel-fr-fr/package.json
        generated/text/button-panel-fr-fr/runs.bin
        generated/text/button-panel-ru-ru/package.json
        generated/text/button-panel-ru-ru/runs.bin
        generated/text/button-panel-vi-vn/package.json
        generated/text/button-panel-vi-vn/runs.bin
        generated/icon/ui-symbols/package.json
        generated/unit/ui-units/package.json
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-ui/atlas.bin
)

# The charts (#491), with their own words.
foreach(locale en-us fr-fr ru-ru vi-vn)
    mdux_bake_artifact(
        KIND text
        ID chart-panel-${locale}
        TOOL mdux-textbake
        RECIPE recipes/text/chart-panel-${locale}.toml
        SOURCES
            generated/font/dejavu-ui/package.json
            generated/font/dejavu-ui/report.json
            recipes/font/dejavu-ui/DejaVuSans.ttf
        OUTPUTS
            package.json
            report.json
            runs.bin
    )
endforeach()

mdux_compile_screen(
    ID chart-panel
    RECIPE recipes/screen/chart-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/text/chart-panel-en-us/package.json
        generated/text/chart-panel-en-us/runs.bin
        generated/text/chart-panel-fr-fr/package.json
        generated/text/chart-panel-fr-fr/runs.bin
        generated/text/chart-panel-ru-ru/package.json
        generated/text/chart-panel-ru-ru/runs.bin
        generated/text/chart-panel-vi-vn/package.json
        generated/text/chart-panel-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-ui/atlas.bin
)

# Text entry in the Tier 1 scripts (#497): its own font, whose restricted charset is what may be typed.
mdux_bake_artifact(
    KIND font
    ID dejavu-entry
    TOOL mdux-textbake
    RECIPE recipes/font/dejavu-entry.toml
    SOURCES
        recipes/font/dejavu-ui/DejaVuSans.ttf
        recipes/text/entry-panel-en-us.toml
        recipes/text/entry-panel-fr-fr.toml
        recipes/text/entry-panel-ru-ru.toml
        recipes/text/entry-panel-vi-vn.toml
        recipes/text/keyboard-panel-en-us.toml
        recipes/text/keyboard-panel-fr-fr.toml
        recipes/text/keyboard-panel-ru-ru.toml
        recipes/text/keyboard-panel-vi-vn.toml
        recipes/text/gallery-entry-en-us.toml
        recipes/text/gallery-entry-fr-fr.toml
        recipes/text/gallery-entry-ru-ru.toml
        recipes/text/gallery-entry-vi-vn.toml
    OUTPUTS
        package.json
        report.json
        atlas.bin
)

foreach(locale en-us fr-fr ru-ru vi-vn)
    mdux_bake_artifact(
        KIND text
        ID entry-panel-${locale}
        TOOL mdux-textbake
        RECIPE recipes/text/entry-panel-${locale}.toml
        SOURCES
            generated/font/dejavu-entry/package.json
            generated/font/dejavu-entry/report.json
            recipes/font/dejavu-ui/DejaVuSans.ttf
        OUTPUTS
            package.json
            report.json
            runs.bin
    )
endforeach()

mdux_compile_screen(
    ID entry-panel
    RECIPE recipes/screen/entry-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-entry/package.json
        generated/text/entry-panel-en-us/package.json
        generated/text/entry-panel-en-us/runs.bin
        generated/text/entry-panel-fr-fr/package.json
        generated/text/entry-panel-fr-fr/runs.bin
        generated/text/entry-panel-ru-ru/package.json
        generated/text/entry-panel-ru-ru/runs.bin
        generated/text/entry-panel-vi-vn/package.json
        generated/text/entry-panel-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-entry/atlas.bin
)

# On-screen keyboards over baked layouts (#488, ADR-054), with their own words.
foreach(locale en-us fr-fr ru-ru vi-vn)
    mdux_bake_artifact(
        KIND text
        ID keyboard-panel-${locale}
        TOOL mdux-textbake
        RECIPE recipes/text/keyboard-panel-${locale}.toml
        SOURCES
            generated/font/dejavu-entry/package.json
            generated/font/dejavu-entry/report.json
            recipes/font/dejavu-ui/DejaVuSans.ttf
        OUTPUTS
            package.json
            report.json
            runs.bin
    )
endforeach()

mdux_compile_screen(
    ID keyboard-panel
    RECIPE recipes/screen/keyboard-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-entry/package.json
        generated/keyboard/latin-en-us/package.json
        generated/keyboard/latin-fr-fr/package.json
        generated/keyboard/cyrillic-ru-ru/package.json
        generated/keyboard/latin-vi-vn/package.json
        generated/text/keyboard-panel-en-us/package.json
        generated/text/keyboard-panel-en-us/runs.bin
        generated/text/keyboard-panel-fr-fr/package.json
        generated/text/keyboard-panel-fr-fr/runs.bin
        generated/text/keyboard-panel-ru-ru/package.json
        generated/text/keyboard-panel-ru-ru/runs.bin
        generated/text/keyboard-panel-vi-vn/package.json
        generated/text/keyboard-panel-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-entry/atlas.bin
)

# The paged table and list (#492), with their own words.
foreach(locale en-us fr-fr ru-ru vi-vn)
    mdux_bake_artifact(
        KIND text
        ID table-panel-${locale}
        TOOL mdux-textbake
        RECIPE recipes/text/table-panel-${locale}.toml
        SOURCES
            generated/font/dejavu-ui/package.json
            generated/font/dejavu-ui/report.json
            recipes/font/dejavu-ui/DejaVuSans.ttf
        OUTPUTS
            package.json
            report.json
            runs.bin
    )
endforeach()

mdux_compile_screen(
    ID table-panel
    RECIPE recipes/screen/table-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/text/table-panel-en-us/package.json
        generated/text/table-panel-en-us/runs.bin
        generated/text/table-panel-fr-fr/package.json
        generated/text/table-panel-fr-fr/runs.bin
        generated/text/table-panel-ru-ru/package.json
        generated/text/table-panel-ru-ru/runs.bin
        generated/text/table-panel-vi-vn/package.json
        generated/text/table-panel-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-ui/atlas.bin
)

# The screen that takes no unstated data quality (#539), with the table panel's words.
mdux_compile_screen(
    ID quality-panel
    RECIPE recipes/screen/quality-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/text/table-panel-en-us/package.json
        generated/text/table-panel-en-us/runs.bin
        generated/text/table-panel-fr-fr/package.json
        generated/text/table-panel-fr-fr/runs.bin
        generated/text/table-panel-ru-ru/package.json
        generated/text/table-panel-ru-ru/runs.bin
        generated/text/table-panel-vi-vn/package.json
        generated/text/table-panel-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-ui/atlas.bin
)

# The scalar indicators (#490), with their own words.
foreach(locale en-us fr-fr ru-ru vi-vn)
    mdux_bake_artifact(
        KIND text
        ID scalar-panel-${locale}
        TOOL mdux-textbake
        RECIPE recipes/text/scalar-panel-${locale}.toml
        SOURCES
            generated/font/dejavu-ui/package.json
            generated/font/dejavu-ui/report.json
            recipes/font/dejavu-ui/DejaVuSans.ttf
        OUTPUTS
            package.json
            report.json
            runs.bin
    )
endforeach()

mdux_compile_screen(
    ID scalar-panel
    RECIPE recipes/screen/scalar-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/text/scalar-panel-en-us/package.json
        generated/text/scalar-panel-en-us/runs.bin
        generated/text/scalar-panel-fr-fr/package.json
        generated/text/scalar-panel-fr-fr/runs.bin
        generated/text/scalar-panel-ru-ru/package.json
        generated/text/scalar-panel-ru-ru/runs.bin
        generated/text/scalar-panel-vi-vn/package.json
        generated/text/scalar-panel-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-ui/atlas.bin
)

mdux_compile_screen(
    ID selection-panel
    RECIPE recipes/screen/selection-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/text/selection-panel-en-us/package.json
        generated/text/selection-panel-en-us/runs.bin
        generated/text/selection-panel-fr-fr/package.json
        generated/text/selection-panel-fr-fr/runs.bin
        generated/text/selection-panel-ru-ru/package.json
        generated/text/selection-panel-ru-ru/runs.bin
        generated/text/selection-panel-vi-vn/package.json
        generated/text/selection-panel-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-ui/atlas.bin
)

# The words of the alarm panel (#537).
mdux_bake_artifact(
    KIND text
    ID alarm-panel-en-us
    TOOL mdux-textbake
    RECIPE recipes/text/alarm-panel-en-us.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID alarm-panel-fr-fr
    TOOL mdux-textbake
    RECIPE recipes/text/alarm-panel-fr-fr.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID alarm-panel-ru-ru
    TOOL mdux-textbake
    RECIPE recipes/text/alarm-panel-ru-ru.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID alarm-panel-vi-vn
    TOOL mdux-textbake
    RECIPE recipes/text/alarm-panel-vi-vn.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)

# Alarm presentation (#537, ADR-062), with its own words.
mdux_compile_screen(
    ID alarm-panel
    RECIPE recipes/screen/alarm-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/text/alarm-panel-en-us/package.json
        generated/text/alarm-panel-en-us/runs.bin
        generated/text/alarm-panel-fr-fr/package.json
        generated/text/alarm-panel-fr-fr/runs.bin
        generated/text/alarm-panel-ru-ru/package.json
        generated/text/alarm-panel-ru-ru/runs.bin
        generated/text/alarm-panel-vi-vn/package.json
        generated/text/alarm-panel-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-ui/atlas.bin
)

# Parameter tiles (#538, ADR-064), with their own words.
mdux_bake_artifact(
    KIND text
    ID tile-panel-en-us
    TOOL mdux-textbake
    RECIPE recipes/text/tile-panel-en-us.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID tile-panel-fr-fr
    TOOL mdux-textbake
    RECIPE recipes/text/tile-panel-fr-fr.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID tile-panel-ru-ru
    TOOL mdux-textbake
    RECIPE recipes/text/tile-panel-ru-ru.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID tile-panel-vi-vn
    TOOL mdux-textbake
    RECIPE recipes/text/tile-panel-vi-vn.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)

# Cards, tabs and pagers (#532, ADR-070), with their own words.
mdux_bake_artifact(
    KIND text
    ID grouping-panel-en-us
    TOOL mdux-textbake
    RECIPE recipes/text/grouping-panel-en-us.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID grouping-panel-fr-fr
    TOOL mdux-textbake
    RECIPE recipes/text/grouping-panel-fr-fr.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID grouping-panel-ru-ru
    TOOL mdux-textbake
    RECIPE recipes/text/grouping-panel-ru-ru.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID grouping-panel-vi-vn
    TOOL mdux-textbake
    RECIPE recipes/text/grouping-panel-vi-vn.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID pager-panel-en-us
    TOOL mdux-textbake
    RECIPE recipes/text/pager-panel-en-us.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID pager-panel-fr-fr
    TOOL mdux-textbake
    RECIPE recipes/text/pager-panel-fr-fr.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID pager-panel-ru-ru
    TOOL mdux-textbake
    RECIPE recipes/text/pager-panel-ru-ru.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID pager-panel-vi-vn
    TOOL mdux-textbake
    RECIPE recipes/text/pager-panel-vi-vn.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)

mdux_compile_screen(
    ID grouping-panel
    RECIPE recipes/screen/grouping-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/text/grouping-panel-en-us/package.json
        generated/text/grouping-panel-en-us/runs.bin
        generated/text/grouping-panel-fr-fr/package.json
        generated/text/grouping-panel-fr-fr/runs.bin
        generated/text/grouping-panel-ru-ru/package.json
        generated/text/grouping-panel-ru-ru/runs.bin
        generated/text/grouping-panel-vi-vn/package.json
        generated/text/grouping-panel-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-ui/atlas.bin
)
mdux_compile_screen(
    ID pager-panel
    RECIPE recipes/screen/pager-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/text/pager-panel-en-us/package.json
        generated/text/pager-panel-en-us/runs.bin
        generated/text/pager-panel-fr-fr/package.json
        generated/text/pager-panel-fr-fr/runs.bin
        generated/text/pager-panel-ru-ru/package.json
        generated/text/pager-panel-ru-ru/runs.bin
        generated/text/pager-panel-vi-vn/package.json
        generated/text/pager-panel-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-ui/atlas.bin
)

# The parameter tile screen (#538).
mdux_compile_screen(
    ID tile-panel
    RECIPE recipes/screen/tile-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/text/tile-panel-en-us/package.json
        generated/text/tile-panel-en-us/runs.bin
        generated/text/tile-panel-fr-fr/package.json
        generated/text/tile-panel-fr-fr/runs.bin
        generated/text/tile-panel-ru-ru/package.json
        generated/text/tile-panel-ru-ru/runs.bin
        generated/text/tile-panel-vi-vn/package.json
        generated/text/tile-panel-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/unit/ui-units/package.json
        generated/font/dejavu-ui/atlas.bin
)

# Operation without a pointer (#530, ADR-060). It shares the selection panel's words.
mdux_compile_screen(
    ID focus-panel
    RECIPE recipes/screen/focus-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/text/selection-panel-en-us/package.json
        generated/text/selection-panel-en-us/runs.bin
        generated/text/selection-panel-fr-fr/package.json
        generated/text/selection-panel-fr-fr/runs.bin
        generated/text/selection-panel-ru-ru/package.json
        generated/text/selection-panel-ru-ru/runs.bin
        generated/text/selection-panel-vi-vn/package.json
        generated/text/selection-panel-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/unit/ui-units/package.json
)

# The typography panel (#452): four roles, so four fonts. Each text bake reads the Body font and the
# fonts its [fonts] table positions the heading and the caption against.
foreach(locale en-us fr-fr ru-ru vi-vn)
    mdux_bake_artifact(
        KIND text
        ID typography-panel-${locale}
        TOOL mdux-textbake
        RECIPE recipes/text/typography-panel-${locale}.toml
        SOURCES
            generated/font/dejavu-ui/package.json
            generated/font/dejavu-ui/report.json
            recipes/font/dejavu-ui/DejaVuSans.ttf
            generated/font/dejavu-ui-12/package.json
            generated/font/dejavu-ui-12/report.json
            generated/font/dejavu-ui-bold-24/package.json
            generated/font/dejavu-ui-bold-24/report.json
            recipes/font/dejavu-ui/DejaVuSans-Bold.ttf
        OUTPUTS
            package.json
            report.json
            runs.bin
    )
endforeach()

mdux_compile_screen(
    ID typography-panel
    RECIPE recipes/screen/typography-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui-12/package.json
        generated/font/dejavu-ui-bold-24/package.json
        generated/font/dejavu-digits-bold-40/package.json
        generated/text/typography-panel-en-us/package.json
        generated/text/typography-panel-en-us/runs.bin
        generated/text/typography-panel-fr-fr/package.json
        generated/text/typography-panel-fr-fr/runs.bin
        generated/text/typography-panel-ru-ru/package.json
        generated/text/typography-panel-ru-ru/runs.bin
        generated/text/typography-panel-vi-vn/package.json
        generated/text/typography-panel-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/font/dejavu-ui-12/atlas.bin
        generated/font/dejavu-ui-bold-24/atlas.bin
        generated/font/dejavu-digits-bold-40/atlas.bin
)

# The three range controls (#450), in every approved theme, over the baked unit table.
# The words and calendar conventions of the date and time controls (#489).
mdux_bake_artifact(
    KIND text
    ID schedule-panel-en-us
    TOOL mdux-textbake
    RECIPE recipes/text/schedule-panel-en-us.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        generated/font/dejavu-ui/atlas.bin
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID schedule-panel-fr-fr
    TOOL mdux-textbake
    RECIPE recipes/text/schedule-panel-fr-fr.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        generated/font/dejavu-ui/atlas.bin
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID schedule-panel-ru-ru
    TOOL mdux-textbake
    RECIPE recipes/text/schedule-panel-ru-ru.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        generated/font/dejavu-ui/atlas.bin
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID schedule-panel-vi-vn
    TOOL mdux-textbake
    RECIPE recipes/text/schedule-panel-vi-vn.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        generated/font/dejavu-ui/atlas.bin
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)

# Locale-aware numbers, clocks and messages (#496). Their unit symbols are the unit table's.
mdux_bake_artifact(
    KIND text
    ID locale-panel-en-us
    TOOL mdux-textbake
    RECIPE recipes/text/locale-panel-en-us.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
        generated/unit/ui-units/package.json
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID locale-panel-fr-fr
    TOOL mdux-textbake
    RECIPE recipes/text/locale-panel-fr-fr.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
        generated/unit/ui-units/package.json
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID locale-panel-ru-ru
    TOOL mdux-textbake
    RECIPE recipes/text/locale-panel-ru-ru.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
        generated/unit/ui-units/package.json
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID locale-panel-vi-vn
    TOOL mdux-textbake
    RECIPE recipes/text/locale-panel-vi-vn.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
        generated/unit/ui-units/package.json
    OUTPUTS
        package.json
        report.json
        runs.bin
)

mdux_bake_artifact(
    KIND text
    ID range-panel-en-us
    TOOL mdux-textbake
    RECIPE recipes/text/range-panel-en-us.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID range-panel-fr-fr
    TOOL mdux-textbake
    RECIPE recipes/text/range-panel-fr-fr.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID range-panel-ru-ru
    TOOL mdux-textbake
    RECIPE recipes/text/range-panel-ru-ru.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID range-panel-vi-vn
    TOOL mdux-textbake
    RECIPE recipes/text/range-panel-vi-vn.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)

mdux_compile_screen(
    ID range-panel
    RECIPE recipes/screen/range-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/text/range-panel-en-us/package.json
        generated/text/range-panel-en-us/runs.bin
        generated/text/range-panel-fr-fr/package.json
        generated/text/range-panel-fr-fr/runs.bin
        generated/text/range-panel-ru-ru/package.json
        generated/text/range-panel-ru-ru/runs.bin
        generated/text/range-panel-vi-vn/package.json
        generated/text/range-panel-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/unit/ui-units/package.json
)

# Date and time entry (#489, ADR-055): each locale's field order and first day of week.
mdux_compile_screen(
    ID schedule-panel
    RECIPE recipes/screen/schedule-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/text/schedule-panel-en-us/package.json
        generated/text/schedule-panel-en-us/runs.bin
        generated/text/schedule-panel-fr-fr/package.json
        generated/text/schedule-panel-fr-fr/runs.bin
        generated/text/schedule-panel-ru-ru/package.json
        generated/text/schedule-panel-ru-ru/runs.bin
        generated/text/schedule-panel-vi-vn/package.json
        generated/text/schedule-panel-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-ui/atlas.bin
)

# One screen drawn four ways by its text packages (#496, ADR-051).
mdux_compile_screen(
    ID locale-panel
    RECIPE recipes/screen/locale-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/text/locale-panel-en-us/package.json
        generated/text/locale-panel-en-us/runs.bin
        generated/text/locale-panel-fr-fr/package.json
        generated/text/locale-panel-fr-fr/runs.bin
        generated/text/locale-panel-ru-ru/package.json
        generated/text/locale-panel-ru-ru/runs.bin
        generated/text/locale-panel-vi-vn/package.json
        generated/text/locale-panel-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/unit/ui-units/package.json
)

# The component gallery (#516, examples/ComponentGalleryExample.cpp): its own Body face, one text package per
# locale (and one in the entry face), a shell screen and one screen per family of components.
mdux_bake_artifact(
    KIND font
    ID dejavu-gallery
    TOOL mdux-textbake
    RECIPE recipes/font/dejavu-gallery.toml
    SOURCES
        recipes/font/dejavu-ui/DejaVuSans.ttf
        recipes/font/noto-sans/NotoSans-Regular.ttf
        recipes/text/gallery-en-us.toml
        recipes/text/gallery-fr-fr.toml
        recipes/text/gallery-ru-ru.toml
        recipes/text/gallery-vi-vn.toml
    OUTPUTS
        package.json
        report.json
        atlas.bin
)
mdux_bake_artifact(
    KIND text
    ID gallery-en-us
    TOOL mdux-textbake
    RECIPE recipes/text/gallery-en-us.toml
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
        generated/unit/ui-units/package.json
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID gallery-entry-en-us
    TOOL mdux-textbake
    RECIPE recipes/text/gallery-entry-en-us.toml
    SOURCES
        generated/font/dejavu-entry/package.json
        generated/font/dejavu-entry/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID gallery-content-en-us
    TOOL mdux-textbake
    RECIPE recipes/text/gallery-content-en-us.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
        generated/font/dejavu-ui-12/package.json
        generated/font/dejavu-ui-12/report.json
        generated/font/dejavu-ui-bold-24/package.json
        generated/font/dejavu-ui-bold-24/report.json
        recipes/font/dejavu-ui/DejaVuSans-Bold.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID gallery-fr-fr
    TOOL mdux-textbake
    RECIPE recipes/text/gallery-fr-fr.toml
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
        generated/unit/ui-units/package.json
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID gallery-entry-fr-fr
    TOOL mdux-textbake
    RECIPE recipes/text/gallery-entry-fr-fr.toml
    SOURCES
        generated/font/dejavu-entry/package.json
        generated/font/dejavu-entry/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID gallery-content-fr-fr
    TOOL mdux-textbake
    RECIPE recipes/text/gallery-content-fr-fr.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
        generated/font/dejavu-ui-12/package.json
        generated/font/dejavu-ui-12/report.json
        generated/font/dejavu-ui-bold-24/package.json
        generated/font/dejavu-ui-bold-24/report.json
        recipes/font/dejavu-ui/DejaVuSans-Bold.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID gallery-ru-ru
    TOOL mdux-textbake
    RECIPE recipes/text/gallery-ru-ru.toml
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
        generated/unit/ui-units/package.json
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID gallery-entry-ru-ru
    TOOL mdux-textbake
    RECIPE recipes/text/gallery-entry-ru-ru.toml
    SOURCES
        generated/font/dejavu-entry/package.json
        generated/font/dejavu-entry/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID gallery-content-ru-ru
    TOOL mdux-textbake
    RECIPE recipes/text/gallery-content-ru-ru.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
        generated/font/dejavu-ui-12/package.json
        generated/font/dejavu-ui-12/report.json
        generated/font/dejavu-ui-bold-24/package.json
        generated/font/dejavu-ui-bold-24/report.json
        recipes/font/dejavu-ui/DejaVuSans-Bold.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID gallery-vi-vn
    TOOL mdux-textbake
    RECIPE recipes/text/gallery-vi-vn.toml
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
        generated/unit/ui-units/package.json
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID gallery-entry-vi-vn
    TOOL mdux-textbake
    RECIPE recipes/text/gallery-entry-vi-vn.toml
    SOURCES
        generated/font/dejavu-entry/package.json
        generated/font/dejavu-entry/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_bake_artifact(
    KIND text
    ID gallery-content-vi-vn
    TOOL mdux-textbake
    RECIPE recipes/text/gallery-content-vi-vn.toml
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/report.json
        recipes/font/dejavu-ui/DejaVuSans.ttf
        generated/font/dejavu-ui-12/package.json
        generated/font/dejavu-ui-12/report.json
        generated/font/dejavu-ui-bold-24/package.json
        generated/font/dejavu-ui-bold-24/report.json
        recipes/font/dejavu-ui/DejaVuSans-Bold.ttf
    OUTPUTS
        package.json
        report.json
        runs.bin
)
mdux_compile_screen(
    ID gallery-shell
    RECIPE recipes/screen/gallery-shell.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID gallery-layout
    RECIPE recipes/screen/gallery-layout.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID gallery-actions
    RECIPE recipes/screen/gallery-actions.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/icon/ui-symbols/package.json
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID gallery-notice
    RECIPE recipes/screen/gallery-notice.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID gallery-dialog
    RECIPE recipes/screen/gallery-dialog.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID gallery-message
    RECIPE recipes/screen/gallery-message.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID gallery-choice
    RECIPE recipes/screen/gallery-choice.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID gallery-selection
    RECIPE recipes/screen/gallery-selection.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID gallery-range
    RECIPE recipes/screen/gallery-range.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/unit/ui-units/package.json
)
mdux_compile_screen(
    ID gallery-entry
    RECIPE recipes/screen/gallery-entry.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-entry/package.json
        generated/font/dejavu-entry/atlas.bin
        generated/text/gallery-entry-en-us/package.json
        generated/text/gallery-entry-en-us/runs.bin
        generated/text/gallery-entry-fr-fr/package.json
        generated/text/gallery-entry-fr-fr/runs.bin
        generated/text/gallery-entry-ru-ru/package.json
        generated/text/gallery-entry-ru-ru/runs.bin
        generated/text/gallery-entry-vi-vn/package.json
        generated/text/gallery-entry-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/keyboard/latin-en-us/package.json
        generated/keyboard/latin-fr-fr/package.json
        generated/keyboard/cyrillic-ru-ru/package.json
        generated/keyboard/latin-vi-vn/package.json
)
mdux_compile_screen(
    ID gallery-date
    RECIPE recipes/screen/gallery-date.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID gallery-readings
    RECIPE recipes/screen/gallery-readings.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/icon/ui-symbols/package.json
        generated/unit/ui-units/package.json
)
mdux_compile_screen(
    ID gallery-indicators
    RECIPE recipes/screen/gallery-indicators.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID gallery-charts
    RECIPE recipes/screen/gallery-charts.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID gallery-tables
    RECIPE recipes/screen/gallery-tables.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID gallery-content
    RECIPE recipes/screen/gallery-content.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/gallery-content-en-us/package.json
        generated/text/gallery-content-en-us/runs.bin
        generated/text/gallery-content-fr-fr/package.json
        generated/text/gallery-content-fr-fr/runs.bin
        generated/text/gallery-content-ru-ru/package.json
        generated/text/gallery-content-ru-ru/runs.bin
        generated/text/gallery-content-vi-vn/package.json
        generated/text/gallery-content-vi-vn/runs.bin
        generated/font/dejavu-ui-12/package.json
        generated/font/dejavu-ui-12/atlas.bin
        generated/font/dejavu-ui-bold-24/package.json
        generated/font/dejavu-ui-bold-24/atlas.bin
        generated/font/dejavu-digits-bold-40/package.json
        generated/font/dejavu-digits-bold-40/atlas.bin
        generated/icon/ui-symbols/package.json
        generated/image/brand-mark/package.json
        generated/image/brand-mark/pixels.rgba
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID gallery-marks
    RECIPE recipes/screen/gallery-marks.toml
    THEMES light dark high-contrast
    SOURCES
        generated/image/brand-mark/package.json
        generated/image/brand-mark/pixels.rgba
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

mdux_compile_screen(
    ID gallery-menus
    RECIPE recipes/screen/gallery-menus.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

mdux_compile_screen(
    ID gallery-drawers
    RECIPE recipes/screen/gallery-drawers.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

mdux_compile_screen(
    ID gallery-flows
    RECIPE recipes/screen/gallery-flows.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

mdux_compile_screen(
    ID drawer-panel
    RECIPE recipes/screen/drawer-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

mdux_compile_screen(
    ID gallery-toasts
    RECIPE recipes/screen/gallery-toasts.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

mdux_compile_screen(
    ID gallery-confirms
    RECIPE recipes/screen/gallery-confirms.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

mdux_compile_screen(
    ID gallery-quantities
    RECIPE recipes/screen/gallery-quantities.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-entry/package.json
        generated/font/dejavu-entry/atlas.bin
        generated/text/gallery-entry-en-us/package.json
        generated/text/gallery-entry-en-us/runs.bin
        generated/text/gallery-entry-fr-fr/package.json
        generated/text/gallery-entry-fr-fr/runs.bin
        generated/text/gallery-entry-ru-ru/package.json
        generated/text/gallery-entry-ru-ru/runs.bin
        generated/text/gallery-entry-vi-vn/package.json
        generated/text/gallery-entry-vi-vn/runs.bin
        generated/unit/ui-units/package.json
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

mdux_compile_screen(
    ID limit-panel
    RECIPE recipes/screen/limit-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/unit/ui-units/package.json
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

mdux_compile_screen(
    ID waveform-panel
    RECIPE recipes/screen/waveform-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/unit/ui-units/package.json
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

mdux_compile_screen(
    ID trend-panel
    RECIPE recipes/screen/trend-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

# The identity of a patient-data screen (#547, ADR-082): its own font, whose charset is what a name may hold.
mdux_bake_artifact(
    KIND font
    ID dejavu-patient
    TOOL mdux-textbake
    RECIPE recipes/font/dejavu-patient.toml
    SOURCES
        recipes/font/dejavu-ui/DejaVuSans.ttf
        recipes/text/patient-panel-en-us.toml
        recipes/text/patient-panel-fr-fr.toml
        recipes/text/patient-panel-ru-ru.toml
        recipes/text/patient-panel-vi-vn.toml
    OUTPUTS
        package.json
        report.json
        atlas.bin
)

foreach(locale en-us fr-fr ru-ru vi-vn)
    mdux_bake_artifact(
        KIND text
        ID patient-panel-${locale}
        TOOL mdux-textbake
        RECIPE recipes/text/patient-panel-${locale}.toml
        SOURCES
            generated/font/dejavu-patient/package.json
            generated/font/dejavu-patient/report.json
            recipes/font/dejavu-ui/DejaVuSans.ttf
        OUTPUTS
            package.json
            report.json
            runs.bin
    )
endforeach()

mdux_compile_screen(
    ID patient-panel
    RECIPE recipes/screen/patient-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-patient/package.json
        generated/text/patient-panel-en-us/package.json
        generated/text/patient-panel-en-us/runs.bin
        generated/text/patient-panel-fr-fr/package.json
        generated/text/patient-panel-fr-fr/runs.bin
        generated/text/patient-panel-ru-ru/package.json
        generated/text/patient-panel-ru-ru/runs.bin
        generated/text/patient-panel-vi-vn/package.json
        generated/text/patient-panel-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        generated/font/dejavu-patient/atlas.bin
)

# The screen of `EcgClassifierExample` (#643). Its texts are the endoscope monitor's.
mdux_compile_screen(
    ID ecg-panel
    RECIPE recipes/screen/ecg-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/endoscope-monitor-en-us/package.json
        generated/text/endoscope-monitor-en-us/runs.bin
        generated/text/endoscope-monitor-fr-fr/package.json
        generated/text/endoscope-monitor-fr-fr/runs.bin
        generated/text/endoscope-monitor-ru-ru/package.json
        generated/text/endoscope-monitor-ru-ru/runs.bin
        generated/text/endoscope-monitor-vi-vn/package.json
        generated/text/endoscope-monitor-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

mdux_compile_screen(
    ID timer-panel
    RECIPE recipes/screen/timer-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

mdux_compile_screen(
    ID gallery-limits
    RECIPE recipes/screen/gallery-limits.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/unit/ui-units/package.json
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

mdux_compile_screen(
    ID toast-panel
    RECIPE recipes/screen/toast-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

mdux_compile_screen(
    ID confirm-panel
    RECIPE recipes/screen/confirm-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

mdux_compile_screen(
    ID lock-panel
    RECIPE recipes/screen/lock-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

# The RegionSelector over a demonstration body map (#549, ADR-084).
mdux_compile_screen(
    ID region-panel
    RECIPE recipes/screen/region-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/image/body-map/package.json
        generated/image/body-map/pixels.rgba
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

# The role-gated panel for the clinician role (#550, ADR-085): one source, one variant per role of the closed set.
mdux_compile_screen(
    ID role-panel-clinician
    RECIPE recipes/screen/role-panel-clinician.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        recipes/screen/role-panel/RolePanel.medui
)

# The role-gated panel for the service role (#550, ADR-085): one source, one variant per role of the closed set.
mdux_compile_screen(
    ID role-panel-service
    RECIPE recipes/screen/role-panel-service.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
        recipes/screen/role-panel/RolePanel.medui
)

mdux_compile_screen(
    ID lock-cleaning-panel
    RECIPE recipes/screen/lock-cleaning-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

mdux_compile_screen(
    ID quantity-panel
    RECIPE recipes/screen/quantity-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-entry/package.json
        generated/font/dejavu-entry/atlas.bin
        generated/text/gallery-entry-en-us/package.json
        generated/text/gallery-entry-en-us/runs.bin
        generated/text/gallery-entry-fr-fr/package.json
        generated/text/gallery-entry-fr-fr/runs.bin
        generated/text/gallery-entry-ru-ru/package.json
        generated/text/gallery-entry-ru-ru/runs.bin
        generated/text/gallery-entry-vi-vn/package.json
        generated/text/gallery-entry-vi-vn/runs.bin
        generated/unit/ui-units/package.json
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

mdux_compile_screen(
    ID flow-panel
    RECIPE recipes/screen/flow-panel.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID gallery-streaming
    RECIPE recipes/screen/gallery-streaming.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
        generated/unit/ui-units/package.json
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

# The gallery as a product (#529): the navigation graph over the committed gallery screens, refused where a screen
# is unreachable, has no way back or is not in the product.
mdux_bake_artifact(
    KIND product
    ID gallery
    TOOL mdux-meduic
    RECIPE recipes/product/gallery.toml
    SOURCES
        generated/screen/gallery-shell/package.json
        generated/screen/gallery-layout/package.json
        generated/screen/gallery-actions/package.json
        generated/screen/gallery-choice/package.json
        generated/screen/gallery-selection/package.json
        generated/screen/gallery-range/package.json
        generated/screen/gallery-entry/package.json
        generated/screen/gallery-date/package.json
        generated/screen/gallery-readings/package.json
        generated/screen/gallery-indicators/package.json
        generated/screen/gallery-charts/package.json
        generated/screen/gallery-tables/package.json
        generated/screen/gallery-content/package.json
        generated/screen/gallery-marks/package.json
        generated/screen/gallery-streaming/package.json
        generated/screen/gallery-menus/package.json
        generated/screen/gallery-drawers/package.json
        generated/screen/gallery-flows/package.json
        generated/screen/gallery-toasts/package.json
        generated/screen/gallery-confirms/package.json
        generated/screen/gallery-quantities/package.json
        generated/screen/gallery-limits/package.json
        generated/screen/gallery-notice/package.json
    OUTPUTS
        product.json
        report.json
)

# Its composed frames (#529): each modal layer over the screens that open it, and each screen with the frame.
add_test(NAME "verify.product.gallery"
    COMMAND mdux-verify-ui "--product=${CMAKE_SOURCE_DIR}/generated/product/gallery" "--locales=all")
add_test(NAME "verify.product.gallery.rtl"
    COMMAND mdux-verify-ui "--product=${CMAKE_SOURCE_DIR}/generated/product/gallery" "--locales=all" "--direction=rtl")
set_tests_properties("verify.product.gallery" "verify.product.gallery.rtl" PROPERTIES LABELS "verify")
foreach(theme light dark high-contrast)
    add_test(NAME "verify.product.gallery.theme.${theme}"
        COMMAND mdux-verify-ui "--product=${CMAKE_SOURCE_DIR}/generated/product/gallery" "--locales=all" "--theme=${theme}")
    set_tests_properties("verify.product.gallery.theme.${theme}" PROPERTIES LABELS "verify")
endforeach()

# The illustrative infusion controller (#562, ADR-093): the second reference product, built from `.medui` screens alone.
# Its own unit table (a volume is a quantity the shared table lacks), its own Body face, one text package per locale
# shared by its screens, a frame and one screen per page, and a layer. Illustrative: no clinical intent.
mdux_bake_artifact(
    KIND unit
    ID infusion-units
    TOOL mdux-unitbake
    RECIPE recipes/unit/infusion-units.toml
    OUTPUTS
        package.json
        report.json
)
mdux_bake_artifact(
    KIND font
    ID dejavu-infusion
    TOOL mdux-textbake
    RECIPE recipes/font/dejavu-infusion.toml
    SOURCES
        recipes/font/dejavu-ui/DejaVuSans.ttf
        recipes/font/noto-sans/NotoSans-Regular.ttf
        recipes/text/infusion-en-us.toml
        recipes/text/infusion-fr-fr.toml
        recipes/text/infusion-ru-ru.toml
        recipes/text/infusion-vi-vn.toml
    OUTPUTS
        package.json
        report.json
        atlas.bin
)
foreach(locale en-us fr-fr ru-ru vi-vn)
    mdux_bake_artifact(
        KIND text
        ID infusion-${locale}
        TOOL mdux-textbake
        RECIPE recipes/text/infusion-${locale}.toml
        SOURCES
            generated/font/dejavu-infusion/package.json
            generated/font/dejavu-infusion/report.json
            recipes/font/dejavu-ui/DejaVuSans.ttf
        OUTPUTS
            package.json
            report.json
            runs.bin
    )
endforeach()
mdux_compile_screen(
    ID infusion-frame
    RECIPE recipes/screen/infusion-frame.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-infusion/package.json
        generated/font/dejavu-infusion/atlas.bin
        generated/text/infusion-en-us/package.json
        generated/text/infusion-en-us/runs.bin
        generated/text/infusion-fr-fr/package.json
        generated/text/infusion-fr-fr/runs.bin
        generated/text/infusion-ru-ru/package.json
        generated/text/infusion-ru-ru/runs.bin
        generated/text/infusion-vi-vn/package.json
        generated/text/infusion-vi-vn/runs.bin
        generated/icon/ui-symbols/package.json
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID infusion-home
    RECIPE recipes/screen/infusion-home.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-infusion/package.json
        generated/font/dejavu-infusion/atlas.bin
        generated/text/infusion-en-us/package.json
        generated/text/infusion-en-us/runs.bin
        generated/text/infusion-fr-fr/package.json
        generated/text/infusion-fr-fr/runs.bin
        generated/text/infusion-ru-ru/package.json
        generated/text/infusion-ru-ru/runs.bin
        generated/text/infusion-vi-vn/package.json
        generated/text/infusion-vi-vn/runs.bin
        generated/unit/infusion-units/package.json
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID infusion-drug
    RECIPE recipes/screen/infusion-drug.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-infusion/package.json
        generated/font/dejavu-infusion/atlas.bin
        generated/text/infusion-en-us/package.json
        generated/text/infusion-en-us/runs.bin
        generated/text/infusion-fr-fr/package.json
        generated/text/infusion-fr-fr/runs.bin
        generated/text/infusion-ru-ru/package.json
        generated/text/infusion-ru-ru/runs.bin
        generated/text/infusion-vi-vn/package.json
        generated/text/infusion-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID infusion-drug-dialog
    RECIPE recipes/screen/infusion-drug-dialog.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-infusion/package.json
        generated/font/dejavu-infusion/atlas.bin
        generated/text/infusion-en-us/package.json
        generated/text/infusion-en-us/runs.bin
        generated/text/infusion-fr-fr/package.json
        generated/text/infusion-fr-fr/runs.bin
        generated/text/infusion-ru-ru/package.json
        generated/text/infusion-ru-ru/runs.bin
        generated/text/infusion-vi-vn/package.json
        generated/text/infusion-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID infusion-rate
    RECIPE recipes/screen/infusion-rate.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-infusion/package.json
        generated/font/dejavu-infusion/atlas.bin
        generated/text/infusion-en-us/package.json
        generated/text/infusion-en-us/runs.bin
        generated/text/infusion-fr-fr/package.json
        generated/text/infusion-fr-fr/runs.bin
        generated/text/infusion-ru-ru/package.json
        generated/text/infusion-ru-ru/runs.bin
        generated/text/infusion-vi-vn/package.json
        generated/text/infusion-vi-vn/runs.bin
        generated/unit/infusion-units/package.json
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID infusion-bolus
    RECIPE recipes/screen/infusion-bolus.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-infusion/package.json
        generated/font/dejavu-infusion/atlas.bin
        generated/text/infusion-en-us/package.json
        generated/text/infusion-en-us/runs.bin
        generated/text/infusion-fr-fr/package.json
        generated/text/infusion-fr-fr/runs.bin
        generated/text/infusion-ru-ru/package.json
        generated/text/infusion-ru-ru/runs.bin
        generated/text/infusion-vi-vn/package.json
        generated/text/infusion-vi-vn/runs.bin
        generated/unit/infusion-units/package.json
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID infusion-limits
    RECIPE recipes/screen/infusion-limits.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-infusion/package.json
        generated/font/dejavu-infusion/atlas.bin
        generated/text/infusion-en-us/package.json
        generated/text/infusion-en-us/runs.bin
        generated/text/infusion-fr-fr/package.json
        generated/text/infusion-fr-fr/runs.bin
        generated/text/infusion-ru-ru/package.json
        generated/text/infusion-ru-ru/runs.bin
        generated/text/infusion-vi-vn/package.json
        generated/text/infusion-vi-vn/runs.bin
        generated/unit/infusion-units/package.json
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID infusion-alarms
    RECIPE recipes/screen/infusion-alarms.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-infusion/package.json
        generated/font/dejavu-infusion/atlas.bin
        generated/text/infusion-en-us/package.json
        generated/text/infusion-en-us/runs.bin
        generated/text/infusion-fr-fr/package.json
        generated/text/infusion-fr-fr/runs.bin
        generated/text/infusion-ru-ru/package.json
        generated/text/infusion-ru-ru/runs.bin
        generated/text/infusion-vi-vn/package.json
        generated/text/infusion-vi-vn/runs.bin
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)
mdux_compile_screen(
    ID infusion-device
    RECIPE recipes/screen/infusion-device.toml
    THEMES light dark high-contrast
    SOURCES
        generated/font/dejavu-infusion/package.json
        generated/font/dejavu-infusion/atlas.bin
        generated/text/infusion-en-us/package.json
        generated/text/infusion-en-us/runs.bin
        generated/text/infusion-fr-fr/package.json
        generated/text/infusion-fr-fr/runs.bin
        generated/text/infusion-ru-ru/package.json
        generated/text/infusion-ru-ru/runs.bin
        generated/text/infusion-vi-vn/package.json
        generated/text/infusion-vi-vn/runs.bin
        generated/icon/ui-symbols/package.json
        generated/theme/light/package.json
        generated/theme/dark/package.json
        generated/theme/high-contrast/package.json
)

# The infusion controller as a product (#562): the navigation graph over its committed screens, refused where a screen is
# unreachable, has no way back or is not in the product.
mdux_bake_artifact(
    KIND product
    ID infusion-controller
    TOOL mdux-meduic
    RECIPE recipes/product/infusion-controller.toml
    SOURCES
        generated/screen/infusion-frame/package.json
        generated/screen/infusion-home/package.json
        generated/screen/infusion-drug/package.json
        generated/screen/infusion-rate/package.json
        generated/screen/infusion-bolus/package.json
        generated/screen/infusion-limits/package.json
        generated/screen/infusion-alarms/package.json
        generated/screen/infusion-device/package.json
        generated/screen/infusion-drug-dialog/package.json
    OUTPUTS
        product.json
        report.json
)

# Its composed frames, per locale, direction and theme, as the gallery's are.
add_test(NAME "verify.product.infusion-controller"
    COMMAND mdux-verify-ui "--product=${CMAKE_SOURCE_DIR}/generated/product/infusion-controller" "--locales=all")
add_test(NAME "verify.product.infusion-controller.rtl"
    COMMAND mdux-verify-ui "--product=${CMAKE_SOURCE_DIR}/generated/product/infusion-controller" "--locales=all" "--direction=rtl")
set_tests_properties("verify.product.infusion-controller" "verify.product.infusion-controller.rtl" PROPERTIES LABELS "verify")
foreach(theme light dark high-contrast)
    add_test(NAME "verify.product.infusion-controller.theme.${theme}"
        COMMAND mdux-verify-ui "--product=${CMAKE_SOURCE_DIR}/generated/product/infusion-controller" "--locales=all" "--theme=${theme}")
    set_tests_properties("verify.product.infusion-controller.theme.${theme}" PROPERTIES LABELS "verify")
endforeach()

# The infusion controller's scenarios (#562): each replayed over a generic host of its screen's controls, and the product's
# graph replayed over its compiled edges. Illustrative only.
mdux_bake_artifact(
    KIND scenario
    ID infusion-rate-entry
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/infusion-rate-entry.toml
    SOURCES
        recipes/scenario/infusion-rate-entry/entry.scenario
        generated/screen/infusion-rate/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-infusion/package.json
        generated/font/dejavu-infusion/atlas.bin
        generated/text/infusion-en-us/package.json
        generated/text/infusion-en-us/runs.bin
        generated/text/infusion-fr-fr/package.json
        generated/text/infusion-fr-fr/runs.bin
        generated/text/infusion-ru-ru/package.json
        generated/text/infusion-ru-ru/runs.bin
        generated/text/infusion-vi-vn/package.json
        generated/text/infusion-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)
mdux_bake_artifact(
    KIND scenario
    ID infusion-home-start
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/infusion-home-start.toml
    SOURCES
        recipes/scenario/infusion-home-start/start.scenario
        generated/screen/infusion-home/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-infusion/package.json
        generated/font/dejavu-infusion/atlas.bin
        generated/text/infusion-en-us/package.json
        generated/text/infusion-en-us/runs.bin
        generated/text/infusion-fr-fr/package.json
        generated/text/infusion-fr-fr/runs.bin
        generated/text/infusion-ru-ru/package.json
        generated/text/infusion-ru-ru/runs.bin
        generated/text/infusion-vi-vn/package.json
        generated/text/infusion-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)
mdux_bake_artifact(
    KIND scenario
    ID infusion-home-keys
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/infusion-home-keys.toml
    SOURCES
        recipes/scenario/infusion-home-keys/keys.scenario
        generated/screen/infusion-home/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-infusion/package.json
        generated/font/dejavu-infusion/atlas.bin
        generated/text/infusion-en-us/package.json
        generated/text/infusion-en-us/runs.bin
        generated/text/infusion-fr-fr/package.json
        generated/text/infusion-fr-fr/runs.bin
        generated/text/infusion-ru-ru/package.json
        generated/text/infusion-ru-ru/runs.bin
        generated/text/infusion-vi-vn/package.json
        generated/text/infusion-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)
mdux_bake_artifact(
    KIND scenario
    ID infusion-bolus-confirm
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/infusion-bolus-confirm.toml
    SOURCES
        recipes/scenario/infusion-bolus-confirm/bolus.scenario
        generated/screen/infusion-bolus/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-infusion/package.json
        generated/font/dejavu-infusion/atlas.bin
        generated/text/infusion-en-us/package.json
        generated/text/infusion-en-us/runs.bin
        generated/text/infusion-fr-fr/package.json
        generated/text/infusion-fr-fr/runs.bin
        generated/text/infusion-ru-ru/package.json
        generated/text/infusion-ru-ru/runs.bin
        generated/text/infusion-vi-vn/package.json
        generated/text/infusion-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)
mdux_bake_artifact(
    KIND scenario
    ID infusion-alarms-requests
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/infusion-alarms-requests.toml
    SOURCES
        recipes/scenario/infusion-alarms-requests/requests.scenario
        generated/screen/infusion-alarms/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-infusion/package.json
        generated/font/dejavu-infusion/atlas.bin
        generated/text/infusion-en-us/package.json
        generated/text/infusion-en-us/runs.bin
        generated/text/infusion-fr-fr/package.json
        generated/text/infusion-fr-fr/runs.bin
        generated/text/infusion-ru-ru/package.json
        generated/text/infusion-ru-ru/runs.bin
        generated/text/infusion-vi-vn/package.json
        generated/text/infusion-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)
mdux_bake_artifact(
    KIND scenario
    ID infusion-limits-edit
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/infusion-limits-edit.toml
    SOURCES
        recipes/scenario/infusion-limits-edit/edit.scenario
        generated/screen/infusion-limits/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-infusion/package.json
        generated/font/dejavu-infusion/atlas.bin
        generated/text/infusion-en-us/package.json
        generated/text/infusion-en-us/runs.bin
        generated/text/infusion-fr-fr/package.json
        generated/text/infusion-fr-fr/runs.bin
        generated/text/infusion-ru-ru/package.json
        generated/text/infusion-ru-ru/runs.bin
        generated/text/infusion-vi-vn/package.json
        generated/text/infusion-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)
mdux_bake_artifact(
    KIND scenario
    ID infusion-drug-selection
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/infusion-drug-selection.toml
    SOURCES
        recipes/scenario/infusion-drug-selection/selection.scenario
        generated/screen/infusion-drug/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-infusion/package.json
        generated/font/dejavu-infusion/atlas.bin
        generated/text/infusion-en-us/package.json
        generated/text/infusion-en-us/runs.bin
        generated/text/infusion-fr-fr/package.json
        generated/text/infusion-fr-fr/runs.bin
        generated/text/infusion-ru-ru/package.json
        generated/text/infusion-ru-ru/runs.bin
        generated/text/infusion-vi-vn/package.json
        generated/text/infusion-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)
mdux_bake_artifact(
    KIND scenario
    ID infusion-frame-lock
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/infusion-frame-lock.toml
    SOURCES
        recipes/scenario/infusion-frame-lock/lock.scenario
        generated/screen/infusion-frame/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-infusion/package.json
        generated/font/dejavu-infusion/atlas.bin
        generated/text/infusion-en-us/package.json
        generated/text/infusion-en-us/runs.bin
        generated/text/infusion-fr-fr/package.json
        generated/text/infusion-fr-fr/runs.bin
        generated/text/infusion-ru-ru/package.json
        generated/text/infusion-ru-ru/runs.bin
        generated/text/infusion-vi-vn/package.json
        generated/text/infusion-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)
mdux_bake_artifact(
    KIND scenario
    ID infusion-navigation
    TOOL mdux-scenariobake
    RECIPE recipes/scenario/infusion-navigation.toml
    SOURCES
        recipes/scenario/infusion-navigation/navigation.scenario
        generated/product/infusion-controller/product.json
        generated/screen/infusion-frame/package.json
        generated/screen/infusion-home/package.json
        generated/screen/infusion-drug/package.json
        generated/screen/infusion-rate/package.json
        generated/screen/infusion-bolus/package.json
        generated/screen/infusion-limits/package.json
        generated/screen/infusion-alarms/package.json
        generated/screen/infusion-device/package.json
        generated/screen/infusion-drug-dialog/package.json
    OUTPUTS
        scenario.json
        report.json
)

# ...and the generated C++ for it (issue #201). Build-tree only, never committed. This is the last
# link in the chain the epic set out to build: a `.medui` file becomes a committed artifact, the
# artifact becomes `constexpr` C++, and a pixel test links that C++ and renders it - so the first
# pixel drawn from an authored screen is compared against an expectation rather than described.
include(cmake/MduXScreenEmit.cmake)
mdux_emit_screen_package(
    ID endoscope-monitor
    OUT_MODULE MDUX_ENDOSCOPE_SCREEN_MODULE
    OUT_DIR MDUX_GENERATED_SCREEN_DIR
)
mdux_emit_screen_package(
    ID ecg-panel
    OUT_MODULE MDUX_ECG_PANEL_SCREEN_MODULE
    OUT_DIR MDUX_ECG_PANEL_SCREEN_DIR
)
# The component gallery's screens as generated C++ (#516), for ComponentGalleryExample.
set(MDUX_GALLERY_SCREEN_MODULES "")
mdux_emit_screen_package(ID gallery-shell OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
if(EXISTS "${CMAKE_SOURCE_DIR}/generated/product/gallery/product.json")
    mdux_emit_product_package(ID gallery OUT_MODULE MDUX_GALLERY_MODULE)
    list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
endif()
mdux_emit_screen_package(ID gallery-layout OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-actions OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-choice OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-selection OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-range OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-entry OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-date OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-readings OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-indicators OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-charts OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-tables OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-content OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-marks OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-streaming OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-menus OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-drawers OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-flows OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-toasts OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-confirms OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-quantities OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-limits OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-notice OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-dialog OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
mdux_emit_screen_package(ID gallery-message OUT_MODULE MDUX_GALLERY_MODULE)
list(APPEND MDUX_GALLERY_SCREEN_MODULES ${MDUX_GALLERY_MODULE})
# The illustrative infusion controller's screens and product graph as generated C++ (#562), for InfusionControllerExample
# and the no-allocation case.
set(MDUX_INFUSION_MODULES "")
mdux_emit_screen_package(ID infusion-frame OUT_MODULE MDUX_INFUSION_MODULE)
list(APPEND MDUX_INFUSION_MODULES ${MDUX_INFUSION_MODULE})
mdux_emit_screen_package(ID infusion-home OUT_MODULE MDUX_INFUSION_MODULE)
list(APPEND MDUX_INFUSION_MODULES ${MDUX_INFUSION_MODULE})
mdux_emit_screen_package(ID infusion-drug OUT_MODULE MDUX_INFUSION_MODULE)
list(APPEND MDUX_INFUSION_MODULES ${MDUX_INFUSION_MODULE})
mdux_emit_screen_package(ID infusion-drug-dialog OUT_MODULE MDUX_INFUSION_MODULE)
list(APPEND MDUX_INFUSION_MODULES ${MDUX_INFUSION_MODULE})
mdux_emit_screen_package(ID infusion-rate OUT_MODULE MDUX_INFUSION_MODULE)
list(APPEND MDUX_INFUSION_MODULES ${MDUX_INFUSION_MODULE})
mdux_emit_screen_package(ID infusion-bolus OUT_MODULE MDUX_INFUSION_MODULE)
list(APPEND MDUX_INFUSION_MODULES ${MDUX_INFUSION_MODULE})
mdux_emit_screen_package(ID infusion-limits OUT_MODULE MDUX_INFUSION_MODULE)
list(APPEND MDUX_INFUSION_MODULES ${MDUX_INFUSION_MODULE})
mdux_emit_screen_package(ID infusion-alarms OUT_MODULE MDUX_INFUSION_MODULE)
list(APPEND MDUX_INFUSION_MODULES ${MDUX_INFUSION_MODULE})
mdux_emit_screen_package(ID infusion-device OUT_MODULE MDUX_INFUSION_MODULE)
list(APPEND MDUX_INFUSION_MODULES ${MDUX_INFUSION_MODULE})
mdux_emit_product_package(ID infusion-controller OUT_MODULE MDUX_INFUSION_MODULE)
list(APPEND MDUX_INFUSION_MODULES ${MDUX_INFUSION_MODULE})
set(MDUX_INFUSION_EMIT_TARGETS emit-product-infusion-controller emit-screen-infusion-frame emit-screen-infusion-home emit-screen-infusion-drug emit-screen-infusion-drug-dialog emit-screen-infusion-rate emit-screen-infusion-bolus emit-screen-infusion-limits emit-screen-infusion-alarms emit-screen-infusion-device)
mdux_emit_screen_package(
    ID paragraph-panel
    OUT_MODULE MDUX_PARAGRAPH_SCREEN_MODULE
)
mdux_emit_screen_package(
    ID icon-panel
    OUT_MODULE MDUX_ICON_SCREEN_MODULE
)
mdux_emit_screen_package(
    ID mark-panel
    OUT_MODULE MDUX_MARK_SCREEN_MODULE
)
mdux_emit_screen_package(
    ID choice-panel
    OUT_MODULE MDUX_CHOICE_SCREEN_MODULE
)
mdux_emit_screen_package(
    ID range-panel
    OUT_MODULE MDUX_RANGE_SCREEN_MODULE
)
mdux_emit_screen_package(
    ID quality-panel
    OUT_MODULE MDUX_QUALITY_SCREEN_MODULE
)
mdux_emit_screen_package(
    ID table-panel
    OUT_MODULE MDUX_TABLE_SCREEN_MODULE
)

# Generated C++ for the mdux-ui shader package (issue #121). Build-tree only, never committed - see
# cmake/MduXShaderEmit.cmake. The renderer (#124) and the triangle example (#122) consume the
# module form; the header form exists for a translation unit that cannot import a named module.
include(cmake/MduXShaderEmit.cmake)
mdux_emit_shader_package(
    ID mdux-ui
    OUT_MODULE MDUX_UI_SHADER_MODULE
    OUT_HEADER MDUX_UI_SHADER_HEADER
    OUT_DIR MDUX_GENERATED_SHADER_DIR
)
mdux_emit_shader_package(
    ID triangle
    OUT_MODULE MDUX_TRIANGLE_SHADER_MODULE
    OUT_DIR MDUX_GENERATED_SHADER_DIR
)

# The first committed interaction scenario (#319, ADR-020) as generated `constexpr` C++ #320's
# replay and #321's capture verifier consume. Build-tree only, never committed.
include(cmake/MduXScenarioEmit.cmake)
mdux_emit_scenario_package(
    ID endoscope-monitor-basics
    OUT_MODULE MDUX_ENDOSCOPE_SCENARIO_MODULE
    OUT_DIR MDUX_GENERATED_SCENARIO_DIR
)

# The gallery product's navigation replay (#529). It captures no frame, so it has no dynamic-capture stage.
mdux_bake_artifact(
    KIND scenario
    ID gallery-navigation
    TOOL mdux-scenariobake
    RECIPE recipes/scenario/gallery-navigation.toml
    SOURCES
        recipes/scenario/gallery-navigation/navigation.scenario
        generated/product/gallery/product.json
        generated/screen/gallery-shell/package.json
        generated/screen/gallery-layout/package.json
        generated/screen/gallery-actions/package.json
        generated/screen/gallery-choice/package.json
        generated/screen/gallery-selection/package.json
        generated/screen/gallery-range/package.json
        generated/screen/gallery-entry/package.json
        generated/screen/gallery-date/package.json
        generated/screen/gallery-readings/package.json
        generated/screen/gallery-indicators/package.json
        generated/screen/gallery-charts/package.json
        generated/screen/gallery-tables/package.json
        generated/screen/gallery-content/package.json
        generated/screen/gallery-marks/package.json
        generated/screen/gallery-streaming/package.json
        generated/screen/gallery-menus/package.json
        generated/screen/gallery-drawers/package.json
        generated/screen/gallery-flows/package.json
        generated/screen/gallery-toasts/package.json
        generated/screen/gallery-confirms/package.json
        generated/screen/gallery-quantities/package.json
        generated/screen/gallery-limits/package.json
        generated/screen/gallery-notice/package.json
    OUTPUTS
        scenario.json
        report.json
)
mdux_emit_scenario_package(
    ID gallery-navigation
    OUT_MODULE MDUX_GALLERY_SCENARIO_MODULE
    OUT_DIR MDUX_GENERATED_SCENARIO_DIR
)

# mdux-verify-scenario / mdux-verify-scenario-bake (issue #321, ADR-021) are defined in
# tools/CMakeLists.txt. The verifier reads every committed artifact (scenario.json, the screen
# package, goldens, and the shader / font / text / image packages) from generated/ at run time -
# like mdux-verify-ui - so it embeds nothing and links no generated module; a scenario edit never
# needs the tool rebuilt.

# The scenario bundles, with the dynamic rendered-evidence stage (#321). One mdux_bake_artifact()
# registration and one evidence.scenario.<id> byte comparison each; the second stage renders every
# capture and adds scenario-verification.json. The screen package is a SOURCE (the compiler resolves
# `pointer <node>` against it); the shader, font, text and image packages are SOURCES too because the
# capture verifier renders against them - a change to any must re-verify.
#
# `basics` drives input; `states` drives the interaction states and data qualities (#455).
mdux_bake_artifact(
    KIND scenario
    ID endoscope-monitor-basics
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/endoscope-monitor-basics.toml
    SOURCES
        recipes/scenario/endoscope-monitor-basics/basics.scenario
        generated/screen/endoscope-monitor/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/endoscope-monitor-en-us/package.json
        generated/text/endoscope-monitor-en-us/runs.bin
        generated/text/endoscope-monitor-fr-fr/package.json
        generated/text/endoscope-monitor-fr-fr/runs.bin
        generated/text/endoscope-monitor-ru-ru/package.json
        generated/text/endoscope-monitor-ru-ru/runs.bin
        generated/text/endoscope-monitor-vi-vn/package.json
        generated/text/endoscope-monitor-vi-vn/runs.bin
        generated/image/brand-mark/package.json
        generated/image/brand-mark/pixels.rgba
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

# The CI gate #321 asks for, beside the retained verify.screen.<id> (ADR-021 decision 5). Its
# subject is the committed bundle, and it runs on the GPU legs - `mdux-verify-scenario` has no
# skip status, so an absent device is a Failed run, not a Skipped one
# (cmake/MduXCompileScreen.cmake's reasoning). The frame directory is under the build tree; CI
# uploads it on failure.
add_test(NAME "verify.scenario.endoscope-monitor-basics"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/endoscope-monitor-basics"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.endoscope-monitor-basics" PROPERTIES LABELS "verify")

# The monitor replay selects a locale too, and ends what the previous one began (#557).
mdux_bake_artifact(
    KIND scenario
    ID endoscope-monitor-locale
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/endoscope-monitor-locale.toml
    SOURCES
        recipes/scenario/endoscope-monitor-locale/switch.scenario
        generated/screen/endoscope-monitor/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/endoscope-monitor-en-us/package.json
        generated/text/endoscope-monitor-en-us/runs.bin
        generated/text/endoscope-monitor-fr-fr/package.json
        generated/text/endoscope-monitor-fr-fr/runs.bin
        generated/text/endoscope-monitor-ru-ru/package.json
        generated/text/endoscope-monitor-ru-ru/runs.bin
        generated/text/endoscope-monitor-vi-vn/package.json
        generated/text/endoscope-monitor-vi-vn/runs.bin
        generated/image/brand-mark/package.json
        generated/image/brand-mark/pixels.rgba
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

# The CI gate #321 asks for, beside the retained verify.screen.<id> (ADR-021 decision 5). Its
# subject is the committed bundle, and it runs on the GPU legs - `mdux-verify-scenario` has no
# skip status, so an absent device is a Failed run, not a Skipped one
# (cmake/MduXCompileScreen.cmake's reasoning). The frame directory is under the build tree; CI
# uploads it on failure.
add_test(NAME "verify.scenario.endoscope-monitor-locale"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/endoscope-monitor-locale"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.endoscope-monitor-locale" PROPERTIES LABELS "verify")

# The state scenario (#455): the same screen, driven through the interaction states and qualities.
mdux_bake_artifact(
    KIND scenario
    ID endoscope-monitor-states
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/endoscope-monitor-states.toml
    SOURCES
        recipes/scenario/endoscope-monitor-states/states.scenario
        generated/screen/endoscope-monitor/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/endoscope-monitor-en-us/package.json
        generated/text/endoscope-monitor-en-us/runs.bin
        generated/text/endoscope-monitor-fr-fr/package.json
        generated/text/endoscope-monitor-fr-fr/runs.bin
        generated/text/endoscope-monitor-ru-ru/package.json
        generated/text/endoscope-monitor-ru-ru/runs.bin
        generated/text/endoscope-monitor-vi-vn/package.json
        generated/text/endoscope-monitor-vi-vn/runs.bin
        generated/image/brand-mark/package.json
        generated/image/brand-mark/pixels.rgba
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.endoscope-monitor-states"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/endoscope-monitor-states"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.endoscope-monitor-states" PROPERTIES LABELS "verify")

# The selection panel's interaction scenario (#486): the same two stages, replayed over a generic host
# of the screen's controls rather than over the monitor's application loop.
mdux_bake_artifact(
    KIND scenario
    ID selection-panel-interaction
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/selection-panel-interaction.toml
    SOURCES
        recipes/scenario/selection-panel-interaction/interaction.scenario
        generated/screen/selection-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/selection-panel-en-us/package.json
        generated/text/selection-panel-en-us/runs.bin
        generated/text/selection-panel-fr-fr/package.json
        generated/text/selection-panel-fr-fr/runs.bin
        generated/text/selection-panel-ru-ru/package.json
        generated/text/selection-panel-ru-ru/runs.bin
        generated/text/selection-panel-vi-vn/package.json
        generated/text/selection-panel-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.selection-panel-interaction"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/selection-panel-interaction"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.selection-panel-interaction" PROPERTIES LABELS "verify")

# The choice panel's interaction scenario (#561): the same two stages, replayed over a generic host of the screen's controls.
mdux_bake_artifact(
    KIND scenario
    ID choice-panel-interaction
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/choice-panel-interaction.toml
    SOURCES
        recipes/scenario/choice-panel-interaction/interaction.scenario
        generated/screen/choice-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/choice-panel-en-us/package.json
        generated/text/choice-panel-en-us/runs.bin
        generated/text/choice-panel-fr-fr/package.json
        generated/text/choice-panel-fr-fr/runs.bin
        generated/text/choice-panel-ru-ru/package.json
        generated/text/choice-panel-ru-ru/runs.bin
        generated/text/choice-panel-vi-vn/package.json
        generated/text/choice-panel-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.choice-panel-interaction"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/choice-panel-interaction"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.choice-panel-interaction" PROPERTIES LABELS "verify")

# The range panel's interaction scenario (#561): the same two stages, replayed over a generic host of the screen's controls.
mdux_bake_artifact(
    KIND scenario
    ID range-panel-interaction
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/range-panel-interaction.toml
    SOURCES
        recipes/scenario/range-panel-interaction/interaction.scenario
        generated/screen/range-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/range-panel-en-us/package.json
        generated/text/range-panel-en-us/runs.bin
        generated/text/range-panel-fr-fr/package.json
        generated/text/range-panel-fr-fr/runs.bin
        generated/text/range-panel-ru-ru/package.json
        generated/text/range-panel-ru-ru/runs.bin
        generated/text/range-panel-vi-vn/package.json
        generated/text/range-panel-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.range-panel-interaction"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/range-panel-interaction"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.range-panel-interaction" PROPERTIES LABELS "verify")

# The alarm panel's two requests (#537).
mdux_bake_artifact(
    KIND scenario
    ID alarm-panel-requests
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/alarm-panel-requests.toml
    SOURCES
        recipes/scenario/alarm-panel-requests/requests.scenario
        generated/screen/alarm-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/alarm-panel-en-us/package.json
        generated/text/alarm-panel-en-us/runs.bin
        generated/text/alarm-panel-fr-fr/package.json
        generated/text/alarm-panel-fr-fr/runs.bin
        generated/text/alarm-panel-ru-ru/package.json
        generated/text/alarm-panel-ru-ru/runs.bin
        generated/text/alarm-panel-vi-vn/package.json
        generated/text/alarm-panel-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.alarm-panel-requests"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/alarm-panel-requests"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.alarm-panel-requests" PROPERTIES LABELS "verify")

# The focus panel, by encoder alone and by keypad alone (#530).
mdux_bake_artifact(
    KIND scenario
    ID focus-panel-rotary
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/focus-panel-rotary.toml
    SOURCES
        recipes/scenario/focus-panel-rotary/rotary.scenario
        generated/screen/focus-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/selection-panel-en-us/package.json
        generated/text/selection-panel-en-us/runs.bin
        generated/text/selection-panel-fr-fr/package.json
        generated/text/selection-panel-fr-fr/runs.bin
        generated/text/selection-panel-ru-ru/package.json
        generated/text/selection-panel-ru-ru/runs.bin
        generated/text/selection-panel-vi-vn/package.json
        generated/text/selection-panel-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.focus-panel-rotary"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/focus-panel-rotary"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.focus-panel-rotary" PROPERTIES LABELS "verify")

mdux_bake_artifact(
    KIND scenario
    ID focus-panel-keypad
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/focus-panel-keypad.toml
    SOURCES
        recipes/scenario/focus-panel-keypad/keypad.scenario
        generated/screen/focus-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/selection-panel-en-us/package.json
        generated/text/selection-panel-en-us/runs.bin
        generated/text/selection-panel-fr-fr/package.json
        generated/text/selection-panel-fr-fr/runs.bin
        generated/text/selection-panel-ru-ru/package.json
        generated/text/selection-panel-ru-ru/runs.bin
        generated/text/selection-panel-vi-vn/package.json
        generated/text/selection-panel-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.focus-panel-keypad"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/focus-panel-keypad"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.focus-panel-keypad" PROPERTIES LABELS "verify")


# The table panel's paging and refusal scenario (#492).
mdux_bake_artifact(
    KIND scenario
    ID table-panel-paging
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/table-panel-paging.toml
    SOURCES
        recipes/scenario/table-panel-paging/paging.scenario
        generated/screen/table-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/table-panel-en-us/package.json
        generated/text/table-panel-en-us/runs.bin
        generated/text/table-panel-fr-fr/package.json
        generated/text/table-panel-fr-fr/runs.bin
        generated/text/table-panel-ru-ru/package.json
        generated/text/table-panel-ru-ru/runs.bin
        generated/text/table-panel-vi-vn/package.json
        generated/text/table-panel-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.table-panel-paging"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/table-panel-paging"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.table-panel-paging" PROPERTIES LABELS "verify")

# A host that states the quality of every value it shows (#539, ADR-063).
mdux_bake_artifact(
    KIND scenario
    ID quality-panel-stated
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/quality-panel-stated.toml
    SOURCES
        recipes/scenario/quality-panel-stated/stated.scenario
        generated/screen/quality-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/table-panel-en-us/package.json
        generated/text/table-panel-en-us/runs.bin
        generated/text/table-panel-fr-fr/package.json
        generated/text/table-panel-fr-fr/runs.bin
        generated/text/table-panel-ru-ru/package.json
        generated/text/table-panel-ru-ru/runs.bin
        generated/text/table-panel-vi-vn/package.json
        generated/text/table-panel-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.quality-panel-stated"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/quality-panel-stated"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.quality-panel-stated" PROPERTIES LABELS "verify")

# The data quality of each parameter tile (#538).
mdux_bake_artifact(
    KIND scenario
    ID tile-panel-quality
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/tile-panel-quality.toml
    SOURCES
        recipes/scenario/tile-panel-quality/quality.scenario
        generated/screen/tile-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/tile-panel-en-us/package.json
        generated/text/tile-panel-en-us/runs.bin
        generated/text/tile-panel-fr-fr/package.json
        generated/text/tile-panel-fr-fr/runs.bin
        generated/text/tile-panel-ru-ru/package.json
        generated/text/tile-panel-ru-ru/runs.bin
        generated/text/tile-panel-vi-vn/package.json
        generated/text/tile-panel-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.tile-panel-quality"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/tile-panel-quality"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.tile-panel-quality" PROPERTIES LABELS "verify")

# Date and time stepping and its refusals (#489).
mdux_bake_artifact(
    KIND scenario
    ID schedule-panel-entry
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/schedule-panel-entry.toml
    SOURCES
        recipes/scenario/schedule-panel-entry/entry.scenario
        generated/screen/schedule-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/schedule-panel-en-us/package.json
        generated/text/schedule-panel-en-us/runs.bin
        generated/text/schedule-panel-fr-fr/package.json
        generated/text/schedule-panel-fr-fr/runs.bin
        generated/text/schedule-panel-ru-ru/package.json
        generated/text/schedule-panel-ru-ru/runs.bin
        generated/text/schedule-panel-vi-vn/package.json
        generated/text/schedule-panel-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.schedule-panel-entry"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/schedule-panel-entry"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.schedule-panel-entry" PROPERTIES LABELS "verify")

# Text entry in Vietnamese and Russian, composed and decomposed (#497).
mdux_bake_artifact(
    KIND scenario
    ID entry-panel-typing
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/entry-panel-typing.toml
    SOURCES
        recipes/scenario/entry-panel-typing/typing.scenario
        generated/screen/entry-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-entry/package.json
        generated/font/dejavu-entry/atlas.bin
        generated/text/entry-panel-en-us/package.json
        generated/text/entry-panel-en-us/runs.bin
        generated/text/entry-panel-fr-fr/package.json
        generated/text/entry-panel-fr-fr/runs.bin
        generated/text/entry-panel-ru-ru/package.json
        generated/text/entry-panel-ru-ru/runs.bin
        generated/text/entry-panel-vi-vn/package.json
        generated/text/entry-panel-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.entry-panel-typing"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/entry-panel-typing"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.entry-panel-typing" PROPERTIES LABELS "verify")

# On-screen keys: one press, one scalar, into the keyboard's own field only (#488).
mdux_bake_artifact(
    KIND scenario
    ID entry-panel-locale
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/entry-panel-locale.toml
    SOURCES
        recipes/scenario/entry-panel-locale/switch.scenario
        generated/screen/entry-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-entry/package.json
        generated/font/dejavu-entry/atlas.bin
        generated/text/entry-panel-en-us/package.json
        generated/text/entry-panel-en-us/runs.bin
        generated/text/entry-panel-fr-fr/package.json
        generated/text/entry-panel-fr-fr/runs.bin
        generated/text/entry-panel-ru-ru/package.json
        generated/text/entry-panel-ru-ru/runs.bin
        generated/text/entry-panel-vi-vn/package.json
        generated/text/entry-panel-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.entry-panel-locale"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/entry-panel-locale"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.entry-panel-locale" PROPERTIES LABELS "verify")

# A key or date part pressed in the batch that switches the locale is located in the new locale (#557).
mdux_bake_artifact(
    KIND scenario
    ID schedule-panel-locale
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/schedule-panel-locale.toml
    SOURCES
        recipes/scenario/schedule-panel-locale/switch.scenario
        generated/screen/schedule-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/schedule-panel-en-us/package.json
        generated/text/schedule-panel-en-us/runs.bin
        generated/text/schedule-panel-fr-fr/package.json
        generated/text/schedule-panel-fr-fr/runs.bin
        generated/text/schedule-panel-ru-ru/package.json
        generated/text/schedule-panel-ru-ru/runs.bin
        generated/text/schedule-panel-vi-vn/package.json
        generated/text/schedule-panel-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.schedule-panel-locale"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/schedule-panel-locale"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.schedule-panel-locale" PROPERTIES LABELS "verify")

# A key or date part pressed in the batch that switches the locale is located in the new locale (#557).
mdux_bake_artifact(
    KIND scenario
    ID keyboard-panel-locale
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/keyboard-panel-locale.toml
    SOURCES
        recipes/scenario/keyboard-panel-locale/switch.scenario
        generated/screen/keyboard-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-entry/package.json
        generated/font/dejavu-entry/atlas.bin
        generated/text/keyboard-panel-en-us/package.json
        generated/text/keyboard-panel-en-us/runs.bin
        generated/text/keyboard-panel-fr-fr/package.json
        generated/text/keyboard-panel-fr-fr/runs.bin
        generated/text/keyboard-panel-ru-ru/package.json
        generated/text/keyboard-panel-ru-ru/runs.bin
        generated/text/keyboard-panel-vi-vn/package.json
        generated/text/keyboard-panel-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.keyboard-panel-locale"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/keyboard-panel-locale"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.keyboard-panel-locale" PROPERTIES LABELS "verify")

# On-screen keys: one press, one scalar, into the keyboard's own field only (#488).
mdux_bake_artifact(
    KIND scenario
    ID keyboard-panel-typing
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/keyboard-panel-typing.toml
    SOURCES
        recipes/scenario/keyboard-panel-typing/typing.scenario
        generated/screen/keyboard-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-entry/package.json
        generated/font/dejavu-entry/atlas.bin
        generated/text/keyboard-panel-en-us/package.json
        generated/text/keyboard-panel-en-us/runs.bin
        generated/text/keyboard-panel-fr-fr/package.json
        generated/text/keyboard-panel-fr-fr/runs.bin
        generated/text/keyboard-panel-ru-ru/package.json
        generated/text/keyboard-panel-ru-ru/runs.bin
        generated/text/keyboard-panel-vi-vn/package.json
        generated/text/keyboard-panel-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.keyboard-panel-typing"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/keyboard-panel-typing"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.keyboard-panel-typing" PROPERTIES LABELS "verify")

# The button panel's hold-to-repeat scenario (#487), over injected time.
mdux_bake_artifact(
    KIND scenario
    ID button-panel-repeat
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/button-panel-repeat.toml
    SOURCES
        recipes/scenario/button-panel-repeat/repeat.scenario
        generated/screen/button-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/button-panel-en-us/package.json
        generated/text/button-panel-en-us/runs.bin
        generated/text/button-panel-fr-fr/package.json
        generated/text/button-panel-fr-fr/runs.bin
        generated/text/button-panel-ru-ru/package.json
        generated/text/button-panel-ru-ru/runs.bin
        generated/text/button-panel-vi-vn/package.json
        generated/text/button-panel-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.button-panel-repeat"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/button-panel-repeat"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.button-panel-repeat" PROPERTIES LABELS "verify")

mdux_bake_artifact(
    KIND scenario
    ID grouping-panel-tabs
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/grouping-panel-tabs.toml
    SOURCES
        recipes/scenario/grouping-panel-tabs/tabs.scenario
        generated/screen/grouping-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/grouping-panel-en-us/package.json
        generated/text/grouping-panel-en-us/runs.bin
        generated/text/grouping-panel-fr-fr/package.json
        generated/text/grouping-panel-fr-fr/runs.bin
        generated/text/grouping-panel-ru-ru/package.json
        generated/text/grouping-panel-ru-ru/runs.bin
        generated/text/grouping-panel-vi-vn/package.json
        generated/text/grouping-panel-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

mdux_bake_artifact(
    KIND scenario
    ID drawer-panel-close
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/drawer-panel-close.toml
    SOURCES
        recipes/scenario/drawer-panel-close/close.scenario
        generated/screen/drawer-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

mdux_bake_artifact(
    KIND scenario
    ID toast-panel-queue
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/toast-panel-queue.toml
    SOURCES
        recipes/scenario/toast-panel-queue/queue.scenario
        generated/screen/toast-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

mdux_bake_artifact(
    KIND scenario
    ID timer-panel-boundaries
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/timer-panel-boundaries.toml
    SOURCES
        recipes/scenario/timer-panel-boundaries/boundaries.scenario
        generated/screen/timer-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

mdux_bake_artifact(
    KIND scenario
    ID confirm-panel-gestures
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/confirm-panel-gestures.toml
    SOURCES
        recipes/scenario/confirm-panel-gestures/gestures.scenario
        generated/screen/confirm-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

mdux_bake_artifact(
    KIND scenario
    ID lock-panel-gestures
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/lock-panel-gestures.toml
    SOURCES
        recipes/scenario/lock-panel-gestures/gestures.scenario
        generated/screen/lock-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

mdux_bake_artifact(
    KIND scenario
    ID locale-panel-switch
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/locale-panel-switch.toml
    SOURCES
        recipes/scenario/locale-panel-switch/switch.scenario
        generated/screen/locale-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-ui/package.json
        generated/font/dejavu-ui/atlas.bin
        generated/text/locale-panel-en-us/package.json
        generated/text/locale-panel-en-us/runs.bin
        generated/text/locale-panel-fr-fr/package.json
        generated/text/locale-panel-fr-fr/runs.bin
        generated/text/locale-panel-ru-ru/package.json
        generated/text/locale-panel-ru-ru/runs.bin
        generated/text/locale-panel-vi-vn/package.json
        generated/text/locale-panel-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.locale-panel-switch"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/locale-panel-switch"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.locale-panel-switch" PROPERTIES LABELS "verify")

mdux_bake_artifact(
    KIND scenario
    ID lock-cleaning-panel-gestures
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/lock-cleaning-panel-gestures.toml
    SOURCES
        recipes/scenario/lock-cleaning-panel-gestures/gestures.scenario
        generated/screen/lock-cleaning-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

mdux_bake_artifact(
    KIND scenario
    ID region-panel-gestures
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/region-panel-gestures.toml
    SOURCES
        recipes/scenario/region-panel-gestures/gestures.scenario
        generated/screen/region-panel/package.json
        generated/image/body-map/package.json
        generated/image/body-map/pixels.rgba
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.region-panel-gestures"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/region-panel-gestures"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.region-panel-gestures" PROPERTIES LABELS "verify")

mdux_bake_artifact(
    KIND scenario
    ID limit-panel-pointer
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/limit-panel-pointer.toml
    SOURCES
        recipes/scenario/limit-panel-pointer/pointer.scenario
        generated/screen/limit-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

mdux_bake_artifact(
    KIND scenario
    ID limit-panel-keys
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/limit-panel-keys.toml
    SOURCES
        recipes/scenario/limit-panel-keys/keys.scenario
        generated/screen/limit-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

mdux_bake_artifact(
    KIND scenario
    ID quantity-panel-entry
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/quantity-panel-entry.toml
    SOURCES
        recipes/scenario/quantity-panel-entry/entry.scenario
        generated/screen/quantity-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-entry/package.json
        generated/font/dejavu-entry/atlas.bin
        generated/text/gallery-entry-en-us/package.json
        generated/text/gallery-entry-en-us/runs.bin
        generated/text/gallery-entry-fr-fr/package.json
        generated/text/gallery-entry-fr-fr/runs.bin
        generated/text/gallery-entry-ru-ru/package.json
        generated/text/gallery-entry-ru-ru/runs.bin
        generated/text/gallery-entry-vi-vn/package.json
        generated/text/gallery-entry-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

mdux_bake_artifact(
    KIND scenario
    ID quantity-panel-limits
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/quantity-panel-limits.toml
    SOURCES
        recipes/scenario/quantity-panel-limits/limits.scenario
        generated/screen/quantity-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-entry/package.json
        generated/font/dejavu-entry/atlas.bin
        generated/text/gallery-entry-en-us/package.json
        generated/text/gallery-entry-en-us/runs.bin
        generated/text/gallery-entry-fr-fr/package.json
        generated/text/gallery-entry-fr-fr/runs.bin
        generated/text/gallery-entry-ru-ru/package.json
        generated/text/gallery-entry-ru-ru/runs.bin
        generated/text/gallery-entry-vi-vn/package.json
        generated/text/gallery-entry-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

mdux_bake_artifact(
    KIND scenario
    ID flow-panel-procedure
    TOOL mdux-scenariobake
    THEN_TOOLS mdux-verify-scenario-bake
    RECIPE recipes/scenario/flow-panel-procedure.toml
    SOURCES
        recipes/scenario/flow-panel-procedure/procedure.scenario
        generated/screen/flow-panel/package.json
        generated/shader/mdux-ui/package.json
        generated/shader/mdux-ui/shaders.spv
        generated/font/dejavu-gallery/package.json
        generated/font/dejavu-gallery/atlas.bin
        generated/text/gallery-en-us/package.json
        generated/text/gallery-en-us/runs.bin
        generated/text/gallery-fr-fr/package.json
        generated/text/gallery-fr-fr/runs.bin
        generated/text/gallery-ru-ru/package.json
        generated/text/gallery-ru-ru/runs.bin
        generated/text/gallery-vi-vn/package.json
        generated/text/gallery-vi-vn/runs.bin
    OUTPUTS
        scenario.json
        report.json
        scenario-verification.json
)

add_test(NAME "verify.scenario.flow-panel-procedure"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/flow-panel-procedure"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.flow-panel-procedure" PROPERTIES LABELS "verify")

add_test(NAME "verify.scenario.grouping-panel-tabs"
    COMMAND mdux-verify-scenario
        "--scenario=${CMAKE_SOURCE_DIR}/generated/scenario/grouping-panel-tabs"
        "--locales=all"
        "--frame-image-dir=${CMAKE_BINARY_DIR}/verify-scenario-frames"
)
set_tests_properties("verify.scenario.grouping-panel-tabs" PROPERTIES LABELS "verify")

# The ECG model package as compile-time-validated source (issue #153). Only metadata, layer
# descriptors and golden vectors are emitted; weights remain the separately embedded blob.
include(cmake/MduXModelEmit.cmake)
set(MDUX_ECG_MODEL_ID ecg-demo)
mdux_emit_model_package(
    ID ${MDUX_ECG_MODEL_ID}
    OUT_MODULE MDUX_ECG_MODEL_MODULE
    OUT_HEADER MDUX_ECG_MODEL_HEADER
    OUT_DIR MDUX_GENERATED_MODEL_DIR
)

if(MDUX_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()
if(MDUX_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)

    # Proves the install tree actually works end-to-end (issue #47): installs to
    # a scratch prefix, then configures/builds/runs a tiny external consumer
    # project against it via find_package(MduX). Old-style positional add_test()
    # deliberately, not add_test(NAME ... COMMAND ...) - see
    # cmake/MduXTestDiscoveryImpl.cmake's comment for why the keyword form
    # mis-parses on this project's CTest version.
    # The consumer gets this build's flags minus the sanitizer ones (#360). It is meant to be an
    # ordinary application: one that does not know MduX was built instrumented, and so links it only
    # if the installed package itself carries the sanitizer link option. Passing the full
    # CMAKE_CXX_FLAGS would supply that option from outside and hide its absence.
    set(MDUX_CONSUMER_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    if(MDUX_SANITIZER_FLAGS)
        string(REPLACE "${MDUX_SANITIZER_FLAGS}" "" MDUX_CONSUMER_CXX_FLAGS "${MDUX_CONSUMER_CXX_FLAGS}")
        string(STRIP "${MDUX_CONSUMER_CXX_FLAGS}" MDUX_CONSUMER_CXX_FLAGS)
    endif()
    add_test(InstallTreeConsumer
        "${CMAKE_COMMAND}"
        -D "BUILD_DIR=${CMAKE_BINARY_DIR}"
        -D "CXX_COMPILER=${CMAKE_CXX_COMPILER}"
        -D "AR=${CMAKE_AR}"
        -D "RANLIB=${CMAKE_RANLIB}"
        -D "STDLIB_MODULES_JSON=${CMAKE_CXX_STDLIB_MODULES_JSON}"
        -D "OSX_SYSROOT=${CMAKE_OSX_SYSROOT}"
        # The consumer must select the same standard library as this build, not the compiler's
        # default. Omitting this is invisible on macOS, where libc++ *is* Clang's default, and fatal
        # on Linux, where it is not: the nested configure then scans libc++'s std.cppm with
        # libstdc++'s include path and fails on a missing '__config'. Found by #246's Linux leg.
        -D "CXX_FLAGS=${MDUX_CONSUMER_CXX_FLAGS}"
        -D "GENERATOR=${CMAKE_GENERATOR}"
        -D "EXPECTED_VERSION=${PROJECT_VERSION}"
        -P "${CMAKE_SOURCE_DIR}/cmake/TestInstallConsumer.cmake"
    )
endif()
if(MDUX_BUILD_DOCS)
    # Chosen here, at configure time: enable_doxygen() compares the name, so a generator expression
    # would never match and no theme would be applied.
    if(MDUX_ENABLE_REGULATORY_DOCS)
        enable_doxygen("awesome-sidebar")
    else()
        enable_doxygen("awesome")
    endif()
endif()

# Trust zone check (ADR-004) - run last, after every add_subdirectory() above, so
# the full link graph (including test/example targets that might accidentally
# link a governed target to something Vulkan-adjacent) is established.
mdux_verify_trust_zones()

# Floating-point determinism check (ADR-008) - run last for the same reason, so a
# fast-math option arriving through any target's interface compile options, or
# through CMAKE_CXX_FLAGS, is seen rather than assumed absent.
mdux_verify_fp_determinism()

# Installation
#
# No separate install(DIRECTORY include/ ...) - the FILE_SET CXX_MODULES install
# below already copies exactly the module interface files, preserving their
# mdux/... relative path via each target's BASE_DIRS. A parallel DIRECTORY install
# duplicated every .cppm at a second, incorrectly-nested path (verified by
# inspecting an actual installed tree while testing issue #47 - do not re-add it
# without checking the result).
include(GNUInstallDirs)
install(TARGETS MduXCore MduX MduX_options MduX_warnings EXPORT MduXTargets
        INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
        FILE_SET CXX_MODULES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT MduXTargets FILE MduXTargets.cmake NAMESPACE MduX:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/MduX)

include(CMakePackageConfigHelpers)
configure_package_config_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/MduXConfig.cmake.in" "${CMAKE_CURRENT_BINARY_DIR}/MduXConfig.cmake" INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/MduX)
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/MduXConfigVersion.cmake" VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/MduXConfig.cmake" "${CMAKE_CURRENT_BINARY_DIR}/MduXConfigVersion.cmake" DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/MduX)

# Status display
message(STATUS "")
message(STATUS "╔══════════════════════════════════════════════════╗")
message(STATUS "║                    MduX v${PROJECT_VERSION}                   ║")
message(STATUS "║      Medical Device UI Library (C++23 Modules)   ║")
message(STATUS "╠══════════════════════════════════════════════════╣")
message(STATUS "║  Build Type: ${CMAKE_BUILD_TYPE}")
message(STATUS "║  Compiler: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "║  Platform: ${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_VERSION}")
message(STATUS "║  Examples: ${MDUX_BUILD_EXAMPLES}")
message(STATUS "║  Tests: ${MDUX_BUILD_TESTS}")
message(STATUS "║  Documentation: ${MDUX_BUILD_DOCS}")
message(STATUS "║  Graphics Support: Vulkan 1.3")
message(STATUS "║  Regulatory Docs: ${MDUX_ENABLE_REGULATORY_DOCS}")
message(STATUS "╚══════════════════════════════════════════════════╝")
message(STATUS "")

display_dependency_summary("Dependencies" Threads Vulkan)
