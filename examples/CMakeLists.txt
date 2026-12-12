# Examples for MduX Medical Device UI Library

# Building a frame with no device and no window (issue #127).
#
# Deliberately does not link GLFW. It used to, back when it constructed a MedicalUiConfig and a
# UiFileWatcher without ever opening a window; now that it demonstrates mdux.draw, the absence of
# a windowing dependency is part of what it demonstrates.
add_executable(MedicalUiExample
    SimpleMedicalUiExample.cpp
)

target_link_libraries(MedicalUiExample PRIVATE MduX::MduX)

# No shader compilation here any more. SPIR-V is committed under recipes/shader/triangle/ and
# baked into generated/shader/triangle/ (issue #122), which removes both the build-time dependency
# on glslangValidator and the runtime dependency on the working directory.

# Vulkan SC Triangle Demo - visual rendering with static memory.
#
# No longer guarded. The exclusion here was issue #48 item 2: a GCC 15 internal compiler error
# ("internal compiler error: Segmentation fault" inside <array>) compiling this translation unit
# under C++23 modules. With the project's GCC floor raised to 16 the guard became unreachable -
# every GCC that can configure this project is one the ICE was never observed on - and an
# unreachable guard that still names a version is worse than none, because it reads as a live
# constraint. #48 item 2 is closed by the floor rather than by a workaround.
# GLFW is the triangle demo's, and only the triangle demo's - the examples-only windowing
# boundary. MduX itself never links it, which mdux_verify_trust_zones() enforces from the
# other side for the governed target.
#
# Unconditional again now the compiler guard is gone: this example is always built, so GLFW is
# always needed. It was moved inside the guard while the example could be excluded, to avoid a
# find_package and possibly a source download for a target that would not be built.
#
# 3.4 is the floor because examples/support/GlfwInitHints.hpp names GLFW_WAYLAND_LIBDECOR, which
# 3.4 introduced (#368). An older system GLFW is not an error: it falls through to the pinned 3.5.1.
find_package(glfw3 3.4 QUIET)
if(NOT glfw3_FOUND)
    # GLFW 3.5.1, pinned by commit rather than by tag, like SpecLab and cpp-httplib.
    CPMAddPackage(NAME glfw GITHUB_REPOSITORY glfw/glfw GIT_TAG d9d6f0f1f967807ffade6598ea9a631ebaf37a56
                  OPTIONS "GLFW_BUILD_DOCS OFF" "GLFW_BUILD_TESTS OFF" "GLFW_BUILD_EXAMPLES OFF" "GLFW_INSTALL OFF")
    message(STATUS "Using CPM GLFW for VulkanSCTriangleExample")
else()
    message(STATUS "Using system GLFW for VulkanSCTriangleExample")
endif()

add_executable(VulkanSCTriangleExample
    VulkanSCTriangleExample.cpp
)

# The generated module lives in the build tree, so it needs a file set naming that directory.
target_sources(VulkanSCTriangleExample
    PRIVATE
        FILE_SET generated_modules
            TYPE CXX_MODULES
            BASE_DIRS ${MDUX_GENERATED_SHADER_DIR}
            FILES ${MDUX_TRIANGLE_SHADER_MODULE}
)
add_dependencies(VulkanSCTriangleExample emit-shader-triangle)

target_link_libraries(VulkanSCTriangleExample PRIVATE MduX::MduX)

# GLFW for windowing. The conditional this replaces linked `glfw` in both branches, so it
# never chose anything - which is why the target name is resolved above instead.
target_link_libraries(VulkanSCTriangleExample PRIVATE glfw)

# Set C++23 standard
set_target_properties(VulkanSCTriangleExample PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

if(TARGET __CMAKE::CXX23)
    set_target_properties(VulkanSCTriangleExample PROPERTIES CXX_MODULE_STD ON)
endif()

if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    target_compile_options(VulkanSCTriangleExample PRIVATE /experimental:module /std:c++latest)
endif()

if(UNIX)
    target_link_libraries(VulkanSCTriangleExample PRIVATE Threads::Threads)
endif()

if(UNIX)
    find_package(Threads REQUIRED)
    target_link_libraries(MedicalUiExample PRIVATE Threads::Threads)
endif()

# Set C++23 standard for examples and enable import std; support
set_target_properties(MedicalUiExample PROPERTIES 
    CXX_STANDARD 23 
    CXX_STANDARD_REQUIRED ON 
    CXX_EXTENSIONS OFF
)

# Only set CXX_MODULE_STD if __CMAKE::CXX23 target is available
if(TARGET __CMAKE::CXX23)
    set_target_properties(MedicalUiExample PROPERTIES CXX_MODULE_STD ON)
endif()

# MSVC-specific configuration for import std support
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    target_compile_options(MedicalUiExample PRIVATE /experimental:module)
    target_compile_options(MedicalUiExample PRIVATE /std:c++latest)
endif()

# The ECG classifier demonstrator (issue #64, ADR-008).
#
# Links MduX::Core only: the package is generated `constexpr` source, so the device target needs no
# host-tools parser, Vulkan, or windowing dependency.
#
# The one mdux_embed_blob() call is the "weights are data" half. The same package ID selects both
# the generated metadata and its weights, so those two inputs cannot silently diverge here.
# tests/ml/WeightSwapTests.cpp independently exercises both committed packages.
add_executable(EcgClassifierExample
    EcgClassifierExample.cpp
)

target_sources(EcgClassifierExample
    PRIVATE
        FILE_SET generated_model_modules
            TYPE CXX_MODULES
            BASE_DIRS ${MDUX_GENERATED_MODEL_DIR}
            FILES ${MDUX_ECG_MODEL_MODULE}
        # The committed endoscope screen as generated `constexpr` C++ (issue #257). Its own file
        # set, because the two emitted modules live under different generated directories and a
        # file set has one set of base dirs. Build-tree only, like the model module beside it.
        #
        # This is what makes the demonstrator a *consumer* of the screen rather than a program that
        # prints numbers: `EndoscopeMonitor` carries a `SignalTrace` named `ECG_LEAD_II`, and the
        # ring this example already had is bound to it. Still no Vulkan and no window - a draw list
        # is geometry, and building one needs neither.
        FILE_SET generated_screen_modules
            TYPE CXX_MODULES
            BASE_DIRS ${MDUX_GENERATED_SCREEN_DIR}
            FILES ${MDUX_ENDOSCOPE_SCREEN_MODULE}
)
add_dependencies(EcgClassifierExample emit-model-${MDUX_ECG_MODEL_ID} emit-screen-endoscope-monitor)
target_link_libraries(EcgClassifierExample PRIVATE MduX::Core)

mdux_embed_blob(EcgClassifierExample
    FILE   ${CMAKE_SOURCE_DIR}/generated/model/${MDUX_ECG_MODEL_ID}/weights.bin
    SYMBOL ecgModelWeights
)

set_target_properties(EcgClassifierExample
    PROPERTIES
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
)

if(TARGET __CMAKE::CXX23)
    set_target_properties(EcgClassifierExample PROPERTIES CXX_MODULE_STD ON)
endif()

if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    target_compile_options(EcgClassifierExample PRIVATE /experimental:module /std:c++latest)
endif()

# The medical-screen presentation and input adapter demonstrator (issue #317, ADR-019).
#
# Presents the committed `endoscope-monitor` screen in a window and routes real pointer/keyboard
# input through `mdux.medui.input`. Links `MduX::MduX` (for `mdux.render.vulkan`) and `glfw` - the
# examples-only windowing boundary, exactly as VulkanSCTriangleExample does. The reusable window +
# swapchain + event-translation shell is `examples/support/GlfwPresentationAdapter.hpp`; #318 reuses
# it.
add_executable(MedicalScreenMonitorExample
    MedicalScreenMonitorExample.cpp
)

# Two generated modules from two build-tree directories, so two file sets - EcgClassifierExample's
# reason. The screen is the endoscope monitor; the shader is `mdux-ui` (the renderer's pipeline).
target_sources(MedicalScreenMonitorExample
    PRIVATE
        FILE_SET generated_screen_modules
            TYPE CXX_MODULES
            BASE_DIRS ${MDUX_GENERATED_SCREEN_DIR}
            FILES ${MDUX_ENDOSCOPE_SCREEN_MODULE}
        FILE_SET generated_ui_shader_modules
            TYPE CXX_MODULES
            BASE_DIRS ${MDUX_GENERATED_SHADER_DIR}
            FILES ${MDUX_UI_SHADER_MODULE}
        FILE_SET generated_scenario_modules
            TYPE CXX_MODULES
            BASE_DIRS ${MDUX_GENERATED_SCENARIO_DIR}
            FILES ${MDUX_ENDOSCOPE_SCENARIO_MODULE}
)
add_dependencies(MedicalScreenMonitorExample emit-screen-endoscope-monitor emit-shader-mdux-ui emit-scenario-endoscope-monitor-basics)

target_link_libraries(MedicalScreenMonitorExample PRIVATE MduX::MduX glfw)
target_include_directories(MedicalScreenMonitorExample PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# The committed artifacts the screen joins a locale and an image to, embedded as byte arrays so the
# example opens no files - the same "data, not a path" move EcgClassifierExample makes for weights.
mdux_embed_blob(MedicalScreenMonitorExample
    FILE ${CMAKE_SOURCE_DIR}/generated/font/dejavu-ui/package.json
    SYMBOL dejavuUiPackageJson)
mdux_embed_blob(MedicalScreenMonitorExample
    FILE ${CMAKE_SOURCE_DIR}/generated/font/dejavu-ui/atlas.bin
    SYMBOL dejavuUiAtlas)
mdux_embed_blob(MedicalScreenMonitorExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/endoscope-monitor-en-us/package.json
    SYMBOL endoscopeTextEnUsPackageJson)
mdux_embed_blob(MedicalScreenMonitorExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/endoscope-monitor-en-us/runs.bin
    SYMBOL endoscopeTextEnUsRuns)
# The second approved locale (#318): both packages are embedded and the --locale flag picks which
# TextBinding the monitor builds.
mdux_embed_blob(MedicalScreenMonitorExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/endoscope-monitor-fr-fr/package.json
    SYMBOL endoscopeTextFrFrPackageJson)
mdux_embed_blob(MedicalScreenMonitorExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/endoscope-monitor-fr-fr/runs.bin
    SYMBOL endoscopeTextFrFrRuns)
# The screen approves four locales and a binding proves the whole set (#557, ADR-091), so all four are embedded.
mdux_embed_blob(MedicalScreenMonitorExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/endoscope-monitor-ru-ru/package.json
    SYMBOL endoscopeTextRuRuPackageJson)
mdux_embed_blob(MedicalScreenMonitorExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/endoscope-monitor-ru-ru/runs.bin
    SYMBOL endoscopeTextRuRuRuns)
mdux_embed_blob(MedicalScreenMonitorExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/endoscope-monitor-vi-vn/package.json
    SYMBOL endoscopeTextViVnPackageJson)
mdux_embed_blob(MedicalScreenMonitorExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/endoscope-monitor-vi-vn/runs.bin
    SYMBOL endoscopeTextViVnRuns)
mdux_embed_blob(MedicalScreenMonitorExample
    FILE ${CMAKE_SOURCE_DIR}/generated/image/brand-mark/package.json
    SYMBOL brandMarkPackageJson)
mdux_embed_blob(MedicalScreenMonitorExample
    FILE ${CMAKE_SOURCE_DIR}/generated/image/brand-mark/pixels.rgba
    SYMBOL brandMarkPixels)

set_target_properties(MedicalScreenMonitorExample
    PROPERTIES
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
)

if(TARGET __CMAKE::CXX23)
    set_target_properties(MedicalScreenMonitorExample PROPERTIES CXX_MODULE_STD ON)
endif()

if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    target_compile_options(MedicalScreenMonitorExample PRIVATE /experimental:module /std:c++latest)
endif()

if(UNIX)
    target_link_libraries(MedicalScreenMonitorExample PRIVATE Threads::Threads)
endif()

# The component gallery (#516): every component of the dictionary on the committed `gallery-*` screens, in a
# window or rendered headless to images. Windowing stays here, as for the monitor (ADR-019). Its packages are
# embedded so that it opens no input file.
add_executable(ComponentGalleryExample
    ComponentGalleryExample.cpp
)

target_sources(ComponentGalleryExample
    PRIVATE
        FILE_SET generated_screen_modules
            TYPE CXX_MODULES
            BASE_DIRS ${MDUX_GENERATED_SCREEN_DIR}
            FILES ${MDUX_GALLERY_SCREEN_MODULES}
        FILE_SET generated_ui_shader_modules
            TYPE CXX_MODULES
            BASE_DIRS ${MDUX_GENERATED_SHADER_DIR}
            FILES ${MDUX_UI_SHADER_MODULE}
)
add_dependencies(ComponentGalleryExample
    emit-shader-mdux-ui
    emit-screen-gallery-shell
    emit-screen-gallery-layout
    emit-screen-gallery-actions
    emit-screen-gallery-choice
    emit-screen-gallery-selection
    emit-screen-gallery-range
    emit-screen-gallery-entry
    emit-screen-gallery-date
    emit-screen-gallery-readings
    emit-screen-gallery-indicators
    emit-screen-gallery-charts
    emit-screen-gallery-tables
    emit-screen-gallery-content
    emit-screen-gallery-marks
    emit-screen-gallery-streaming
    emit-screen-gallery-menus
    emit-screen-gallery-drawers
    emit-screen-gallery-toasts
    emit-screen-gallery-confirms
    emit-screen-gallery-quantities
    emit-screen-gallery-limits
    emit-screen-gallery-flows
)

target_link_libraries(ComponentGalleryExample PRIVATE MduX::MduX glfw)
target_include_directories(ComponentGalleryExample PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/font/dejavu-gallery/package.json
    SYMBOL gallery_font_gallery_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/font/dejavu-gallery/atlas.bin
    SYMBOL gallery_font_gallery_atlas)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/font/dejavu-entry/package.json
    SYMBOL gallery_font_entry_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/font/dejavu-entry/atlas.bin
    SYMBOL gallery_font_entry_atlas)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/font/dejavu-ui/package.json
    SYMBOL gallery_font_ui_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/font/dejavu-ui/atlas.bin
    SYMBOL gallery_font_ui_atlas)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/font/dejavu-ui-12/package.json
    SYMBOL gallery_font_ui12_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/font/dejavu-ui-12/atlas.bin
    SYMBOL gallery_font_ui12_atlas)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/font/dejavu-ui-bold-24/package.json
    SYMBOL gallery_font_bold24_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/font/dejavu-ui-bold-24/atlas.bin
    SYMBOL gallery_font_bold24_atlas)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/font/dejavu-digits-bold-40/package.json
    SYMBOL gallery_font_digits40_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/font/dejavu-digits-bold-40/atlas.bin
    SYMBOL gallery_font_digits40_atlas)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-en-us/package.json
    SYMBOL gallery_text_en_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-en-us/runs.bin
    SYMBOL gallery_text_en_runs)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-fr-fr/package.json
    SYMBOL gallery_text_fr_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-fr-fr/runs.bin
    SYMBOL gallery_text_fr_runs)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-ru-ru/package.json
    SYMBOL gallery_text_ru_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-ru-ru/runs.bin
    SYMBOL gallery_text_ru_runs)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-vi-vn/package.json
    SYMBOL gallery_text_vi_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-vi-vn/runs.bin
    SYMBOL gallery_text_vi_runs)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-entry-en-us/package.json
    SYMBOL gallery_entry_en_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-entry-en-us/runs.bin
    SYMBOL gallery_entry_en_runs)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-entry-fr-fr/package.json
    SYMBOL gallery_entry_fr_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-entry-fr-fr/runs.bin
    SYMBOL gallery_entry_fr_runs)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-entry-ru-ru/package.json
    SYMBOL gallery_entry_ru_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-entry-ru-ru/runs.bin
    SYMBOL gallery_entry_ru_runs)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-entry-vi-vn/package.json
    SYMBOL gallery_entry_vi_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-entry-vi-vn/runs.bin
    SYMBOL gallery_entry_vi_runs)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-content-en-us/package.json
    SYMBOL gallery_content_en_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-content-en-us/runs.bin
    SYMBOL gallery_content_en_runs)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-content-fr-fr/package.json
    SYMBOL gallery_content_fr_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-content-fr-fr/runs.bin
    SYMBOL gallery_content_fr_runs)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-content-ru-ru/package.json
    SYMBOL gallery_content_ru_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-content-ru-ru/runs.bin
    SYMBOL gallery_content_ru_runs)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-content-vi-vn/package.json
    SYMBOL gallery_content_vi_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/text/gallery-content-vi-vn/runs.bin
    SYMBOL gallery_content_vi_runs)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/theme/light/package.json
    SYMBOL gallery_theme_light_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/theme/dark/package.json
    SYMBOL gallery_theme_dark_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/theme/high-contrast/package.json
    SYMBOL gallery_theme_contrast_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/image/brand-mark/package.json
    SYMBOL gallery_image_json)
mdux_embed_blob(ComponentGalleryExample
    FILE ${CMAKE_SOURCE_DIR}/generated/image/brand-mark/pixels.rgba
    SYMBOL gallery_image_pixels)

set_target_properties(ComponentGalleryExample
    PROPERTIES
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
)

if(TARGET __CMAKE::CXX23)
    set_target_properties(ComponentGalleryExample PROPERTIES CXX_MODULE_STD ON)
endif()

if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    target_compile_options(ComponentGalleryExample PRIVATE /experimental:module /std:c++latest)
endif()

if(UNIX)
    target_link_libraries(ComponentGalleryExample PRIVATE Threads::Threads)
endif()

# The illustrative infusion controller (#562, ADR-093): a second reference product, run as a host that draws nothing.
# No windowing: `--check` needs no device and `--render` a headless one. Its packages are embedded.
add_executable(InfusionControllerExample
    InfusionControllerExample.cpp
)

target_sources(InfusionControllerExample
    PRIVATE
        FILE_SET generated_screen_modules
            TYPE CXX_MODULES
            BASE_DIRS ${MDUX_GENERATED_SCREEN_DIR}
            FILES ${MDUX_INFUSION_MODULES}
        FILE_SET generated_ui_shader_modules
            TYPE CXX_MODULES
            BASE_DIRS ${MDUX_GENERATED_SHADER_DIR}
            FILES ${MDUX_UI_SHADER_MODULE}
)
add_dependencies(InfusionControllerExample emit-shader-mdux-ui ${MDUX_INFUSION_EMIT_TARGETS})

target_link_libraries(InfusionControllerExample PRIVATE MduX::MduX glfw)
target_include_directories(InfusionControllerExample PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

mdux_embed_blob(InfusionControllerExample FILE ${CMAKE_SOURCE_DIR}/generated/font/dejavu-infusion/package.json SYMBOL infusion_font_json)
mdux_embed_blob(InfusionControllerExample FILE ${CMAKE_SOURCE_DIR}/generated/font/dejavu-infusion/atlas.bin SYMBOL infusion_font_atlas)
mdux_embed_blob(InfusionControllerExample FILE ${CMAKE_SOURCE_DIR}/generated/text/infusion-en-us/package.json SYMBOL infusion_text_en_json)
mdux_embed_blob(InfusionControllerExample FILE ${CMAKE_SOURCE_DIR}/generated/text/infusion-en-us/runs.bin SYMBOL infusion_text_en_runs)
mdux_embed_blob(InfusionControllerExample FILE ${CMAKE_SOURCE_DIR}/generated/text/infusion-fr-fr/package.json SYMBOL infusion_text_fr_json)
mdux_embed_blob(InfusionControllerExample FILE ${CMAKE_SOURCE_DIR}/generated/text/infusion-fr-fr/runs.bin SYMBOL infusion_text_fr_runs)
mdux_embed_blob(InfusionControllerExample FILE ${CMAKE_SOURCE_DIR}/generated/text/infusion-ru-ru/package.json SYMBOL infusion_text_ru_json)
mdux_embed_blob(InfusionControllerExample FILE ${CMAKE_SOURCE_DIR}/generated/text/infusion-ru-ru/runs.bin SYMBOL infusion_text_ru_runs)
mdux_embed_blob(InfusionControllerExample FILE ${CMAKE_SOURCE_DIR}/generated/text/infusion-vi-vn/package.json SYMBOL infusion_text_vi_json)
mdux_embed_blob(InfusionControllerExample FILE ${CMAKE_SOURCE_DIR}/generated/text/infusion-vi-vn/runs.bin SYMBOL infusion_text_vi_runs)
mdux_embed_blob(InfusionControllerExample FILE ${CMAKE_SOURCE_DIR}/generated/theme/light/package.json SYMBOL infusion_theme_light_json)
mdux_embed_blob(InfusionControllerExample FILE ${CMAKE_SOURCE_DIR}/generated/theme/dark/package.json SYMBOL infusion_theme_dark_json)
mdux_embed_blob(InfusionControllerExample FILE ${CMAKE_SOURCE_DIR}/generated/theme/high-contrast/package.json SYMBOL infusion_theme_contrast_json)

set_target_properties(InfusionControllerExample
    PROPERTIES
        CXX_STANDARD 23
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
)

if(TARGET __CMAKE::CXX23)
    set_target_properties(InfusionControllerExample PROPERTIES CXX_MODULE_STD ON)
endif()

if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    target_compile_options(InfusionControllerExample PRIVATE /experimental:module /std:c++latest)
endif()

if(UNIX)
    target_link_libraries(InfusionControllerExample PRIVATE Threads::Threads)
endif()

# The CI presentation smoke test and the offscreen frame check are registered in
# tests/CMakeLists.txt as `example.monitor.smoke` / `example.monitor.headless` (ADR-019 clause 5) -
# `enable_testing()` has not run yet at this point in the configure, so `add_test()` here would be
# silently dropped.
