#pragma once

#include <string>

#include "core/pattern/ir.h"

namespace gmax::pattern {

// WP-215: WGL writer over the canonical pattern IR. The writer is a thin view
// over one PatternIr and adds no IR semantics. Whitespace and comments are not
// part of IR identity, but the output is deterministic so repeated writes of
// the same IR are byte-identical.
struct WglOptions {
    std::string module_name = "patterns";
};

std::string write_wgl(const PatternIr& ir, const WglOptions& options = {});

}  // namespace gmax::pattern
