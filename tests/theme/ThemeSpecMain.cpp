// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// MduX — tests/theme
// Role: Baked-theme schema and selection test entry point.
// Zone: test | Alloc: unrestricted | Throws: allowed
// LLM: Entry for theme_spec, the governed mdux.theme.schema and ThemeBinding suite linking MduX::Core only. Keep
//      host-tool scenarios (recipe parsing, baking) in theme_tools_spec so this binary stays std-only evidence.

import std;
import speclab;
#include "../framework/SpecLabBridge.hpp"

int main(int argc, char** argv) {
    return mdux::spec::main(argc, argv, "MduX Theme Spec");
}
