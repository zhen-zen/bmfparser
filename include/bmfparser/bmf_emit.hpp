//  SPDX-License-Identifier: GPL-2.0-only
//
//  bmf_emit.hpp
//  bmfparser
//
//  Layer 3 (userspace C++14): emitters and stdlib allocator helper over the
//  freestanding BmfDocument AST.

#ifndef BMFPARSER_BMF_EMIT_HPP
#define BMFPARSER_BMF_EMIT_HPP

#include "bmfparser/bmf_core.hpp"

#include <string>

// Userspace malloc/free-backed allocator for BmfArena.
BmfAllocator bmf_stdlib_allocator();

// Lossless 1:1 JSON representation of BmfDocument (declaration order, binary
// types, array bounds, all qualifiers with flavors & source offsets, and
// diagnostics).
std::string bmf_emit_ast_json(const BmfDocument &doc, int indent_step = 2);

#endif  // BMFPARSER_BMF_EMIT_HPP
