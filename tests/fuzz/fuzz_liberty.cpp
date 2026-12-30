// WP-106 libFuzzer target for the Liberty reader: the statement parser and the
// library importer must turn malformed text into a status or diagnostic, never a
// crash.

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "core/frontend/liberty.h"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, const std::size_t size) {
    const std::string_view text(reinterpret_cast<const char*>(data), size);
    std::vector<gmax::frontend::Item> items;
    (void)gmax::frontend::parse_items(text, items);
    gmax::frontend::Library library;
    (void)gmax::frontend::read_library(text, library);
    return 0;
}
