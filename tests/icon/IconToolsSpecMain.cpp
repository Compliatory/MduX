// SPDX-License-Identifier: EUPL-1.2
// Author: Ambroise Leclerc
// Created: 2026-12-07
//
// MduX — tests/icon
// Role: Symbol schema and baker test entry point.
// Zone: test | Alloc: unrestricted | Throws: allowed
// LLM: Entry for icon_tools_spec, which links MduX::IconBakeLib. Compiling an Icon is medui_tools_spec's.

import std;
import speclab;
#include "../framework/SpecLabBridge.hpp"

int main(int argc, char** argv) {
    return mdux::spec::main(argc, argv, "MduX Icon Tools Spec");
}
