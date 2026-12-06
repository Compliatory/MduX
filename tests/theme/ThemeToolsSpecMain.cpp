// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// MduX — tests/theme
// Role: Host-only theme baker test entry point.
// Zone: test | Alloc: unrestricted | Throws: allowed
// LLM: Entry for theme_tools_spec, which links MduX::ThemeBakeLib. Governed-schema scenarios belong in theme_spec.

import std;
import speclab;
#include "../framework/SpecLabBridge.hpp"

int main(int argc, char** argv) {
    return mdux::spec::main(argc, argv, "MduX Theme Tools Spec");
}
