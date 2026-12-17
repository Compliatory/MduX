# Getting started

Building MduX, running its tests, and consuming it from your own project.

Every command here is one CI runs or one this repository's own tests exercise. Where something is
unsupported or unfinished, it says so rather than being omitted — see [Limitations](#limitations),
which is worth reading before you invest much time.

**MduX is an experimental proof-of-concept.** Nothing here establishes certification, validation,
production readiness, or regulatory compliance. See
[`regulatory-compliance.md`](regulatory-compliance.md).

## Prerequisites

C++23 named modules and `import std` are the binding constraints, and they are why the floors are
this high.

| | Minimum | Enforced by |
|---|---|---|
| **MSVC** | 17.14 (VS 2022 17.10+) | fatal check in `CMakeLists.txt` |
| **GCC** | 16 | fatal check in `CMakeLists.txt` |
| **Clang** | 20 | fatal check in `CMakeLists.txt` |
| **CMake** | 4.0+ | `cmake_minimum_required` |
| **Ninja** | any recent | fatal check in `CMakeLists.txt` |
| **Vulkan SDK** | 1.3+ | `find_package(Vulkan REQUIRED)` |

On macOS the supported tuple is exact rather than a minimum: Apple Silicon, upstream LLVM/Clang
23.1.6, libc++, CMake 4.3.6, Ninja, and LunarG Vulkan SDK 1.4.363.1 with MoltenVK. AppleClang,
Homebrew GCC, Intel Macs, and other macOS toolchain versions are intentionally unsupported.

A version below the floor fails at configure with a message naming the version it found.

**Ninja is not optional.** CMake implements C++ modules for the Ninja, Ninja Multi-Config and
Visual Studio 17.4+ generators only, and Visual Studio cannot do `import std` — so the Ninja
family is the whole supported set. Configuring with anything else, including the platform default
(`Unix Makefiles` on Linux), stops at a configure-time check that names the generator it found
and the flag to pass. `export CMAKE_GENERATOR=Ninja` makes it the default for your shell.

**GCC 16.0.x snapshots.** Ubuntu ships a pre-release GCC 16 snapshot that ICEs
(`internal compiler error: in nonnull_arg_p`) building the Vulkan adapter. The released 16.1.0
builds the tree cleanly. If you hit that ICE, check `g++ --version` for `experimental`.

## Build and test

Ordinary out-of-source CMake, on Windows or Linux:

```bash
mkdir build && cd build
cmake .. -G Ninja
cmake --build .
ctest --output-on-failure
```

That is the whole thing. `MDUX_BUILD_EXAMPLES` and `MDUX_BUILD_TESTS` default to `ON`, so the
default configure already builds everything the test suite needs.

On Apple Silicon macOS, install CMake 4.3.6, Ninja, GLFW, upstream LLVM 23.1.6 and LunarG's Vulkan
SDK, source the SDK's `setup-env.sh`, then use the guarded preset:

```bash
export MDUX_LLVM_ROOT=/path/to/llvm-23.1.6
cmake --preset ninja-macos-clang
cmake --build --preset ninja-macos-clang
ctest --preset ninja-macos-clang --output-on-failure
```

The toolchain file discovers Homebrew's `llvm` installation when `MDUX_LLVM_ROOT` is unset, but
still rejects any version other than 23.1.6. MoltenVK is a Vulkan portability implementation over
Metal: application instances must enable portability enumeration and devices must enable
`VK_KHR_portability_subset` when exposed. MduX's headless harness and triangle example do this;
host applications remain responsible for the same setup.

If your default compiler is not the one you want — Ubuntu's `g++` may be an older release, or a
GCC 16 pre-release snapshot — select it with the standard variables:

```bash
CC=gcc-16 CXX=g++-16 cmake .. -G Ninja
```

### Presets

`CMakePresets.json` defines `ninja-gcc`, `ninja-gcc-debug`, `ninja-msvc`, `ninja-msvc-debug` and
`ninja-clang`, `ninja-macos-clang` and `ninja-macos-clang-debug`. They exist for CI, not for you: each workflow invokes a named configuration this
repository owns, so a reviewer can read what CI built instead of trusting that a hand-written
command line in a YAML file still matches the one in this document. Building by hand needs none
of them.

If you want one anyway — say, to reproduce a CI leg exactly:

```bash
cmake --preset ninja-gcc          # configures into build-gcc/
cmake --build --preset ninja-gcc
ctest --preset ninja-gcc --output-on-failure
```

Note that each preset uses its own binary directory (`build-gcc`, `build-clang`, …), so a preset
build and a plain `build/` one do not collide.

### Options

| Option | Default |
|---|---|
| `MDUX_BUILD_EXAMPLES` | `ON` |
| `MDUX_BUILD_TESTS` | `ON` |
| `MDUX_BUILD_DOCS` | `OFF` |
| `MDUX_ENABLE_REGULATORY_DOCS` | `ON` |
| `ENABLE_CACHE` | `ON` |
| `CACHE_OPTION` | `ccache` (`cppmcache` in CI) |
| `CACHE_BINARY` | empty (search `PATH` for `CACHE_OPTION`) |

### Compiler cache

When `ccache` is available, MduX keeps it enabled without trusting it to understand C++20 named
modules — [upstream still tracks that support as open](https://github.com/ccache/ccache/issues/1252).
Module interfaces compile directly because a cache hit cannot restore their BMI output.
On Clang, a module consumer remains cacheable, but the contents of every imported BMI are added to
its cache key; changing an exported layout therefore invalidates the consumer even when its source
is unchanged. Module command formats the launcher does not recognize bypass the cache rather than
risk a stale object. Ordinary translation units remain eligible for the selected cache.

This behavior requires ccache 4.8 or newer for cached Clang module consumers. An older ccache still
works, but named-module compilations bypass it. `-DENABLE_CACHE=OFF` disables the launcher entirely;
`-DCACHE_OPTION=<program>` selects another launcher, for which named-module compilations also bypass
the cache until that program's BMI handling is qualified. `-DCACHE_BINARY=<path>` pins a particular
cache executable, for example when bisecting a ccache version regression.

`build.cache.namedModuleIntegrity` is the negative check behind this policy: it changes the layout
of an exported struct without touching its consumer, asserts that the consumer observes the new
layout, then forces a content-identical rebuild and asserts that it was a real cache hit.

#### cppmcache

`-DCACHE_OPTION=cppmcache` selects [cppmcache](https://github.com/ambroise-leclerc/cppmcache), which
CI uses on every toolchain (#392). Unlike ccache it models named-module state itself: the key of a
module consumer holds the content of each BMI it imports, under the module's name, and a hit on a
module interface restores its BMI along with its object. MduX therefore makes it the compiler
launcher directly, without the triage described above, and module interfaces and consumers are both
cached on GCC, Clang and MSVC. A command it does not understand is passed to the compiler unchanged.
Unlike the other caches, it is never the default, so a cppmcache that is missing or does not
report a cppmcache version fails the configure step rather than being skipped with a warning. So
does a cppmcache older than 0.1.3, and a `CACHE_BINARY` that reports ccache or cppmcache when
`CACHE_OPTION` names the other: the option, the launcher and the registered tests always describe
the same cache.

With cppmcache selected, `build.cache.namedModuleIntegrity` is registered on every compiler rather
than on Clang alone, and has a second negative case: a header created earlier in the include search
order than one a cached object was compiled with must reach its includer, and so must a header that
a `__has_include` test looked for and did not find, in a fresh build directory that the populated
cache must still serve, object by object, for the unchanged units.
Since 0.4.0, cppmcache evicts the entries used least recently once its cache directory exceeds
`CPPMCACHE_MAXSIZE` (5G by default); CI sets 1G, and more for the ASan/UBSan jobs, through
cppmcache's setup action, which also restores and saves the cache (#408). Keep the limit
above what one whole build stores: a build slightly larger than it hits almost nothing (#632).
cppmcache is a prototype; ccache remains the default for local builds.

### Selecting suites

Tests are registered one CTest entry per case, with labels:

```bash
ctest --test-dir build -L evidence      # committed artifacts still bake byte-identically
ctest --test-dir build -L determinism   # ML kernels produce the frozen bit patterns
ctest --test-dir build -L noheap        # predict() allocates nothing
ctest --test-dir build -L pixel         # rendered output (needs a Vulkan ICD; lavapipe is fine)
ctest --test-dir build -L regulatory    # corpus indexes and schemas are current
```

`ctest -R <name>` selects an individual scenario by name.

### Verifying a compiled screen

`mdux-verify-ui` is a host-only build tool. It reads the committed bundle and every artifact that
bundle identifies, renders once for every approved locale (or once in the explicit locale-free
scope for a textless screen), then runs the complete obligation set:

```bash
./build/tools/mdux-verify-ui \
  --screen=generated/screen/endoscope-monitor \
  --locales=all
```

Locale subsets are deliberately rejected. Exit status `0` means every obligation held, `1` means
verification failed (a check failed or the plan contained zero obligations), `2` is command-line
misuse, and `3` means the run could not be made (for example a missing Vulkan implementation or
inconsistent artifact).

Add `--diff-image-dir=<dir>` to get a picture of a failure. Each render scope that fails writes
`<screen>.<scope>.png` there: the frame it rendered, dimmed, with every failed obligation's expected
rectangle outlined in magenta and whatever was actually found outlined in cyan. The scope is
percent-encoded, so an ordinary locale gives `endoscope-monitor.en-US.png` while a textless screen's
locale-free scope gives `<screen>.%28locale-free%29.png` — encoded rather than filtered so that two
scopes of one screen can never overwrite each other's image. It is written only on
a failure, it never goes into `generated/`, and nothing reads it back — it is for you, not for a
check. CI passes the same flag and uploads the directory when the step fails.

### Asking the compiler what the language is

Two questions `mdux-meduic` answers without a recipe:

```bash
./build/tools/mdux-meduic --grammar > /tmp/medui-grammar.json
./build/tools/mdux-meduic --explain MEDUI-E034
```

`--grammar` writes the whole contract as canonical JSON — tokens, productions with worked examples,
every component and the fields it admits, field domains, the closed `format:` and `on_press:` sets,
the governed theme tokens, and every diagnostic with its fix hint. `docs/medui/grammar.json` is that
output committed, so an agent can read it without building anything; a test fails if the two drift.

`--explain` answers for one code. A code the compiler does not publish exits 2 and says so, which is
what lets a script tell "this code means nothing here" from "this code means nothing".

### Looking at a screen that verifies

`--diff-image-dir` only ever writes on a failure, so it cannot answer the other question a rendered
screen raises: what does it look like. `--frame-image-dir=<dir>` does.

```bash
./build/tools/mdux-verify-ui \
  --screen=generated/screen/endoscope-monitor \
  --locales=all \
  --frame-image-dir=/tmp/mdux-frames
```

Every render scope *attempts* `<screen>.<scope>.frame.png` there, pass or fail — the readback exactly
as it came back, with no dimming and nothing drawn on top, because anything drawn on it would be this
tool's opinion about the screen rather than the screen. A directory it cannot create, a frame it
cannot encode or a file it cannot write is reported as a warning and changes no verdict: the image is
an attachment for a person, and a full disk must not turn a passing verification into a failing one. The name carries a `.frame` before the
extension and encodes the scope the same way, so pointing both flags at one directory keeps both
images. Like `--diff-image-dir`, it chooses a location and never an expectation: the same
obligations run in the same scopes, and the same exit status comes back, whether or not you pass it.

This is the shortest path to seeing a screen you have just authored. There is no windowed viewer for
an arbitrary screen: the examples that open a window show the screens they were built with
(see [Examples](#examples)).

You do not have to run it by hand to get it run. `mdux_compile_screen()` registers the same
invocation as the ctest `verify.screen.<id>`, so:

```bash
ctest --preset <preset> -L verify -V --no-tests=error
```

verifies every committed screen. `--no-tests=error` matters: without it, a label that matched no
screen would pass the step over nothing.

### Baking an Image

Export lossless artwork as QOI with sRGB colour channels (QOI colorspace `0`) at the exact component
size; S1 intentionally accepts neither PNG nor runtime scaling. Add a recipe such as:

```toml
[package]
id      = "brand-mark"
source  = "recipes/image/brand-mark/brand-mark.qoi"
sidecar = "pixels.rgba"
```

Register it with `mdux_bake_artifact(KIND image ...)`, then list its committed `package.json` under
the screen recipe's `[images].packages`. `mdux-imagebake` decodes QOI on the host and commits only
canonical metadata plus straight-alpha RGBA8 pixels. It refuses images larger than 4096 x 4096
pixels before allocating their decoded buffer, bounding that buffer at 64 MiB. `img("brand-mark")`
must resolve to a rectangle whose width and height equal the package's intrinsic extent; the
compiler refuses a mismatch.

## Themes

A screen can be drawn in more than one appearance. Write each as a recipe of eight-bit colours, one
per governed `Theme.Colors.*` token (`recipes/theme/dark.toml` is the shortest example), register it
with `mdux_bake_artifact(KIND theme ...)`, and list the committed `package.json` files, in selector
order, under the screen recipe's `[themes].packages`. At run time:

```cpp
auto theme = mdux::medui::ThemeBinding::create(screen, themePackages, /*index=*/1);  // refuses an index outside the set
auto frame = mdux::medui::render(screen, list, {}, {}, {}, {}, {}, {}, {}, *theme);
```

`themePackages` is the whole approved set, parsed with `mdux::theme::ThemePackage::parse()`; it must be
the packages the screen was compiled against, in the same order. Switching theme is a new `create()`.
Verify each theme with `mdux-verify-ui --screen=... --locales=all --theme=<id>`.

## Examples

Built when `MDUX_BUILD_EXAMPLES=ON`.

| Example | Demonstrates | Needs a GPU? |
|---|---|---|
| `MedicalUiExample` | building a frame with `mdux.draw` — no window, no device, no GLFW | no |
| `EcgClassifierExample` | embedded ML: fail-closed startup, golden self-test, classification | no |
| `VulkanSCTriangleExample` | a real Vulkan device rendering from the baked shader package | yes (or lavapipe) |
| `MedicalScreenMonitorExample` | a compiled screen in a window, driven by pointer and keyboard | yes (or lavapipe) |
| `ComponentGalleryExample` | every component of the dictionary, with locale, theme and direction switched live | yes (or lavapipe) |
| `InfusionControllerExample` | an illustrative, fictional infusion controller as nine compiled screens run by a host that draws nothing (`--check` needs no device; `--render=<dir>` uses a headless one) | `--render` only |

`EcgClassifierExample` opens no files at all: its model package is generated `constexpr` data and
its weights are a separately linked byte array. It links no host-tools parser. Running it prints the
golden-vector count it verified before classifying:

```
$ ./build/examples/EcgClassifierExample
MduX ECG classifier demonstrator
  NOTE: synthetic weights, no training, no clinical validity. See ADR-008.

package        : ecg-demo
layers         : 5
goldens re-run : 4 (all reproduced bit for bit)
```

Its weights are synthetic and carry no clinical meaning whatsoever — see
`recipes/model/ecg-demo.toml`.

### The component gallery

A review aid: one page per component family, over the committed `gallery-*` screens, which are ordinary
`.medui` recipes verified like any other. **Everything it shows is demonstration data**, and nothing a
press resolves to is executed. It establishes no certification, usability-validation or
production-readiness claim.

```bash
cmake --build <build-dir> --target ComponentGalleryExample
<build-dir>/examples/ComponentGalleryExample
```

The top band switches the page, the language (`en-US`, `fr-FR`, `ru-RU`, `vi-VN`), the theme (`light`,
`dark`, `high-contrast`) and the layout direction, without a restart. The right-to-left arrangement is a
**layout preview**: no right-to-left locale is approved. The page under the band takes the pointer and the
keyboard, and each press is logged with the control, what it resolved to and the requirement it traces to,
on screen (the first 64 characters) and on standard output. Page switching is the example's own code:
screens and navigation are not a library facility yet. `--page=<1..14>`, `--locale=<tag>`, `--theme=<id>`
and `--rtl` choose where it starts.

The second row of the band changes the selected component, which `< Component` and `Component >` choose and a
magenta frame marks. `Value -` and `Value +` step its value, option, row count, point count or text; `Refused
value` offers one the component does not take; `Unbind` removes its binding; `State` and `Quality` walk the
closed sets of interaction states and data qualities. The application does not bound or filter any of it: it
binds what was asked and records the frame, and when the library refuses, it takes the change back and shows the
verdict, with the library's own reason in the log. A control shown `Disabled` ignores presses because this host
makes it so. Properties fixed at compile time, such as a colour token or a range, are not edited; the pages show
variants instead.

With no window, `--render=<dir>` writes every page in every locale and theme, and right to left in
`en-US`, as PNG files; `--check` drives the controls with no device at all. CI runs both
(`ctest -R example.gallery`), and the GCC leg attaches the images as the `component-gallery` artifact.

#### Building and running it from a clean checkout

You need CMake 4.0 or later and GCC 16.1 or later (see [Prerequisites](#prerequisites); a distribution's own
CMake and `g++` are often older, and a GCC 16 pre-release snapshot is not enough). On Debian or Ubuntu the
rest is, as the Linux CI leg installs it, the Vulkan loader and a software driver, and what GLFW needs to open
a window:

```bash
sudo apt install ninja-build pkg-config libvulkan-dev vulkan-tools vulkan-utility-libraries-dev \
    spirv-tools mesa-vulkan-drivers libglfw3-dev libwayland-dev wayland-protocols libxrandr-dev \
    libxinerama-dev libxcursor-dev libxi-dev
```

Then the ordinary sequence for a new project:

```bash
git clone <this repository> && cd MduX
mkdir build && cd build
cmake .. -G Ninja
cmake --build . --target ComponentGalleryExample
./examples/ComponentGalleryExample
```

`-G Ninja` is required (see [Prerequisites](#prerequisites)); without it, `cmake ..` stops and says so. Building
only that target compiles the library and the gallery's screens, not the test suite. The configure still
fetches SpecLab, which the tests use (and GLFW, if the system has none at 3.4 or later), so the first
configure needs network access. The window needs a
display and a Vulkan device (a software driver such as Mesa's lavapipe is enough); without a display, use
`--render=<dir>` instead.

## Consuming MduX

Install, then `find_package`:

```bash
cmake --install build --prefix /your/prefix
```

```cmake
cmake_minimum_required(VERSION 4.0.0)

# Required, and it must come BEFORE project(): `import std` is still an
# experimental CMake feature gated behind a UUID that is checked when the CXX
# language is enabled. Omit it and configure fails at generate time with
# "requires that the __CMAKE::CXX23 target exist, but it was not provided by
# the toolchain" - which does not obviously point back at this line.
#
# The UUID changed in CMake 4.3. MduX rejects 4.4+ until its next value and
# behavior have been reviewed.
if(CMAKE_VERSION VERSION_GREATER_EQUAL "4.3")
    set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "451f2fe2-a8a2-47c3-bc32-94786d8fc91b")
else()
    set(CMAKE_EXPERIMENTAL_CXX_IMPORT_STD "d0edc3af-4c50-42ea-a356-e2862fe7a444")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
project(MyApp LANGUAGES CXX)

set(CMAKE_CXX_SCAN_FOR_MODULES ON)
find_package(MduX REQUIRED)

add_executable(myapp main.cpp)
target_link_libraries(myapp PRIVATE MduX::MduX)

if(23 IN_LIST CMAKE_CXX_COMPILER_IMPORT_STD)
    set_target_properties(myapp PROPERTIES CXX_MODULE_STD ON)
endif()
```

```cpp
import std;
import mdux;

int main() {
    std::println("MduX {}", mdux::Version::getString());

    if (!mdux::initialize()) {
        return 1;
    }
    // ... your application ...
    mdux::shutdown();
    return 0;
}
```

Configure with `-DCMAKE_PREFIX_PATH=/your/prefix`.

This is the same shape as the `InstallTreeConsumer` test, which installs to a scratch prefix, builds
an external project against it and runs the result — so a passing test means these instructions
work, rather than that the files merely landed on disk.

### Which target to link

| Target | Gets you | Links Vulkan? |
|---|---|---|
| `MduX::Core` | governed modules only — evidence, governance, draw, shader/ML schema, ML runtime | no |
| `MduX::MduX` | everything, including the Vulkan renderer | yes |

Link `MduX::Core` if you want the governed pieces without a Vulkan dependency. That is not a
convenience — `mdux_verify_trust_zones()` mechanically enforces that `MduXCore`'s link graph never
reaches Vulkan.

Host tools (`mdux-shaderbake`, `mdux-mlbake`, `mdux-textbake`, `mdux-imagebake`, `mdux-themebake`, `mdux-iconbake`, `mdux-meduic`,
`mdux-medui-check`, the emitters and `mdux-verify-ui`) are **not** exported. They are build-time
only.

## Limitations

Worth knowing before you build on this.

**Platforms.** Windows 10+, Linux, and Apple Silicon macOS are tested. macOS support means only the
exact upstream-Clang/libc++/MoltenVK tuple above; AppleClang, GCC, Intel hardware and unpinned SDK
combinations fail at configure time. MoltenVK translates Vulkan to Metal and does not imply native
Vulkan feature or performance parity.

**Linux Clang is unverified.** The general floor is enforced and `ninja-clang` exists, but its CI
job is manual-only ([#48](https://github.com/Compliatory/MduX/issues/48)). The automatic macOS
Clang job covers only the exact Apple Silicon tuple above. Cross-toolchain evidence claims remain
anchored by MSVC and GCC; the macOS run is an additional check, not a certification claim.

**Rendering is a vertical slice, not a UI toolkit.** `mdux.draw` records solid and textured rects
into a fixed budget, `mdux.render.vulkan` draws them, and the `.medui` path supplies bounded layout
plus baked `Label` text. The remaining component appearances and live-data geometry are still
[#17](https://github.com/Compliatory/MduX/issues/17); they are not a general widget toolkit.

**The HTML/CSS path is gone.** If you find documentation elsewhere describing `MedicalUiRenderer`,
`UiFileWatcher` or loading `.html` files, it is stale — that path was deleted by
[#127](https://github.com/Compliatory/MduX/issues/127) because it rendered nothing.

**ML is `f32` and eight operations.** Dense, Conv1D, MaxPool1D, AvgPool1D, Flatten, and
relu/sigmoid/softmax. `int8`, recurrent layers and attention are out of scope by decision, not by
omission ([ADR-008](adr/ADR-008-zero-soup-ml-inference.md)).

**Compliance metadata is a record you fill in.** `mdux::ComplianceMetadata` stores what *you* assert
about *your* device. It checks nothing and confers nothing.

## Where next

- [`architecture.md`](architecture.md) — what is in the tree, and what is planned
- [`../CONTRIBUTING.md`](../CONTRIBUTING.md) — style, formatting and PR conventions
- [`adr/`](adr/) — the decision trail, starting with trust zones (ADR-004)
- [`regulatory-compliance.md`](regulatory-compliance.md) — the scope limits this project claims
