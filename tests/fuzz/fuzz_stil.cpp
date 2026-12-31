// WP-106 libFuzzer target for the STIL/SPF reader. The reader must reject any
// input with a clean error, never crash, and never read or write out of bounds.

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/pattern/stil.h"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, const std::size_t size) {
    const std::string_view text(reinterpret_cast<const char*>(data), size);
    const gmax::pattern::StilReadResult result = gmax::pattern::read_stil(text);
    (void)result;
    return 0;
}
