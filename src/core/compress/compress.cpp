#include "core/compress/compress.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/frontend/json.h"

namespace gmax::compress {
namespace {

using frontend::JsonValue;

bool read_u32(const JsonValue& object, const std::string_view key, std::uint32_t& out,
              std::string& error) {
    const JsonValue* field = object.find(key);
    if (field == nullptr || field->kind != JsonValue::Kind::Number || field->number < 1.0 ||
        field->number > 4294967295.0 || std::floor(field->number) != field->number) {
        error = "'" + std::string(key) + "' must be a positive integer";
        return false;
    }
    out = static_cast<std::uint32_t>(field->number);
    return true;
}

bool read_list(const JsonValue& field, const std::uint32_t limit, std::vector<std::uint32_t>& out,
               std::string& error, const std::string_view label) {
    if (field.kind != JsonValue::Kind::Array || field.array.empty()) {
        error = "'" + std::string(label) + "' must be a non-empty array";
        return false;
    }
    out.clear();
    out.reserve(field.array.size());
    for (const auto& item : field.array) {
        if (item == nullptr || item->kind != JsonValue::Kind::Number || item->number < 0.0 ||
            item->number >= static_cast<double>(limit) ||
            std::floor(item->number) != item->number) {
            error = "'" + std::string(label) + "' has an out-of-range index";
            return false;
        }
        out.push_back(static_cast<std::uint32_t>(item->number));
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return true;
}

void append_list(std::ostringstream& out, const std::vector<std::uint32_t>& list) {
    out << '[';
    for (std::size_t index = 0; index < list.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        out << list[index];
    }
    out << ']';
}

bool normalize_lists(CompressionNetwork& network, std::string& error) {
    if (network.channels == 0 || network.chains == 0 || network.outputs == 0) {
        error = "network sizes must be positive";
        return false;
    }
    if (network.decompressor.size() != network.chains) {
        error = "decompressor must have one list per scan chain";
        return false;
    }
    if (network.compactor.size() != network.outputs) {
        error = "compactor must have one list per output channel";
        return false;
    }
    for (std::vector<std::uint32_t>& list : network.decompressor) {
        if (list.empty()) {
            error = "decompressor chain list must not be empty";
            return false;
        }
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());
        for (const std::uint32_t channel : list) {
            if (channel >= network.channels) {
                error = "decompressor channel index out of range";
                return false;
            }
        }
    }
    for (std::vector<std::uint32_t>& list : network.compactor) {
        if (list.empty()) {
            error = "compactor output list must not be empty";
            return false;
        }
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());
        for (const std::uint32_t chain : list) {
            if (chain >= network.chains) {
                error = "compactor chain index out of range";
                return false;
            }
        }
    }
    return true;
}

}  // namespace

std::string_view compression_kind_name(const CompressionKind kind) {
    return kind == CompressionKind::Illinois ? "illinois" : "xor";
}

CompressionNetwork build_network(const CompressionConfig& config) {
    CompressionNetwork network;
    network.name = config.name.empty() ? "compress" : config.name;
    network.kind = config.kind;
    network.channels = std::max<std::uint32_t>(1, config.channels);
    network.chains = std::max<std::uint32_t>(1, config.chains);
    network.outputs = std::max<std::uint32_t>(1, std::min(config.outputs, network.chains));
    network.decompressor.resize(network.chains);
    for (std::uint32_t chain = 0; chain < network.chains; ++chain) {
        const std::uint32_t base = chain % network.channels;
        network.decompressor[chain].push_back(base);
        if (network.kind == CompressionKind::Xor && network.channels > 1) {
            const std::uint32_t second = (base + (chain / network.channels) + 1) % network.channels;
            if (second != base) {
                network.decompressor[chain].push_back(second);
            }
            const std::uint32_t third = (2 * chain + 1) % network.channels;
            if (third != base && third != second) {
                network.decompressor[chain].push_back(third);
            }
            std::sort(network.decompressor[chain].begin(), network.decompressor[chain].end());
        }
    }
    network.compactor.resize(network.outputs);
    for (std::uint32_t chain = 0; chain < network.chains; ++chain) {
        network.compactor[chain % network.outputs].push_back(chain);
    }
    return network;
}

std::string write_network_json(const CompressionNetwork& network) {
    std::ostringstream out;
    out << "{\"name\":\"" << network.name << "\",\"kind\":\"" << compression_kind_name(network.kind)
        << "\",\"channels\":" << network.channels << ",\"chains\":" << network.chains
        << ",\"outputs\":" << network.outputs << ",\"decompressor\":[";
    for (std::size_t index = 0; index < network.decompressor.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        append_list(out, network.decompressor[index]);
    }
    out << "],\"compactor\":[";
    for (std::size_t index = 0; index < network.compactor.size(); ++index) {
        if (index != 0) {
            out << ',';
        }
        append_list(out, network.compactor[index]);
    }
    out << "]}\n";
    return out.str();
}

bool read_network_json(const std::string_view text, CompressionNetwork& network,
                       std::string& error) {
    JsonValue root;
    if (!frontend::parse_json(text, root, error)) {
        return false;
    }
    if (!root.is_object()) {
        error = "compression network must be a JSON object";
        return false;
    }
    CompressionNetwork parsed;
    const JsonValue* name = root.find("name");
    if (name == nullptr || name->kind != JsonValue::Kind::String || name->text.empty()) {
        error = "'name' must be a non-empty string";
        return false;
    }
    parsed.name = name->text;
    const JsonValue* kind = root.find("kind");
    if (kind == nullptr || kind->kind != JsonValue::Kind::String) {
        error = "'kind' must be a string";
        return false;
    }
    if (kind->text == "illinois") {
        parsed.kind = CompressionKind::Illinois;
    } else if (kind->text == "xor") {
        parsed.kind = CompressionKind::Xor;
    } else {
        error = "'kind' must be illinois or xor";
        return false;
    }
    if (!read_u32(root, "channels", parsed.channels, error) ||
        !read_u32(root, "chains", parsed.chains, error) ||
        !read_u32(root, "outputs", parsed.outputs, error)) {
        return false;
    }
    const JsonValue* decompressor = root.find("decompressor");
    if (decompressor == nullptr || decompressor->kind != JsonValue::Kind::Array ||
        decompressor->array.size() != parsed.chains) {
        error = "'decompressor' must have one list per chain";
        return false;
    }
    const JsonValue* compactor = root.find("compactor");
    if (compactor == nullptr || compactor->kind != JsonValue::Kind::Array ||
        compactor->array.size() != parsed.outputs) {
        error = "'compactor' must have one list per output";
        return false;
    }
    parsed.decompressor.resize(parsed.chains);
    for (std::size_t chain = 0; chain < parsed.chains; ++chain) {
        if (decompressor->array[chain] == nullptr ||
            !read_list(*decompressor->array[chain], parsed.channels, parsed.decompressor[chain],
                       error, "decompressor")) {
            return false;
        }
    }
    parsed.compactor.resize(parsed.outputs);
    for (std::size_t output = 0; output < parsed.outputs; ++output) {
        if (compactor->array[output] == nullptr ||
            !read_list(*compactor->array[output], parsed.chains, parsed.compactor[output], error,
                       "compactor")) {
            return false;
        }
    }
    if (!normalize_lists(parsed, error)) {
        return false;
    }
    network = std::move(parsed);
    return true;
}

std::vector<std::vector<std::uint8_t>> expand_inputs(const CompressionNetwork& network,
                                                     const std::vector<std::uint8_t>& channels,
                                                     const std::uint32_t length) {
    std::vector<std::vector<std::uint8_t>> chain_in(network.chains,
                                                    std::vector<std::uint8_t>(length, 0));
    if (channels.size() != static_cast<std::size_t>(length) * network.channels) {
        return {};
    }
    for (std::uint32_t chain = 0; chain < network.chains; ++chain) {
        for (std::uint32_t bit = 0; bit < length; ++bit) {
            std::uint8_t value = 0;
            for (const std::uint32_t channel : network.decompressor[chain]) {
                const std::uint8_t input =
                    channels[static_cast<std::size_t>(bit) * network.channels + channel];
                if (input == 1) {
                    value ^= 1;
                }
            }
            chain_in[chain][bit] = value;
        }
    }
    return chain_in;
}

bool compress_inputs(const CompressionNetwork& network,
                     const std::vector<std::vector<std::uint8_t>>& chain_in,
                     const std::uint32_t length, CompressedVector& out, std::string& error) {
    if (chain_in.size() != network.chains) {
        error = "chain input count does not match the network";
        return false;
    }
    for (const auto& chain : chain_in) {
        if (chain.size() != length) {
            error = "chain input length does not match";
            return false;
        }
    }
    out = CompressedVector{};
    out.channels.assign(static_cast<std::size_t>(length) * network.channels, 0);
    if (network.kind == CompressionKind::Illinois) {
        std::vector<std::uint8_t> assigned(network.channels, 0);
        std::vector<std::uint8_t> known(network.channels, 0);
        for (std::uint32_t bit = 0; bit < length; ++bit) {
            std::fill(assigned.begin(), assigned.end(), 0);
            std::fill(known.begin(), known.end(), 0);
            for (std::uint32_t chain = 0; chain < network.chains; ++chain) {
                if (network.decompressor[chain].size() != 1) {
                    error = "Illinois broadcast needs one channel per chain";
                    return false;
                }
                const std::uint32_t channel = network.decompressor[chain][0];
                const std::uint8_t value = chain_in[chain][bit] == 1 ? 1 : 0;
                if (known[channel] != 0 && assigned[channel] != value) {
                    error = "Illinois broadcast chains disagree at bit " + std::to_string(bit);
                    return false;
                }
                known[channel] = 1;
                assigned[channel] = value;
            }
            for (std::uint32_t channel = 0; channel < network.channels; ++channel) {
                out.channels[static_cast<std::size_t>(bit) * network.channels + channel] =
                    assigned[channel];
            }
        }
        return true;
    }

    // Xor: solve A * x = b over GF(2) for each bit. Gaussian elimination over
    // network.channels variables; free variables stay zero, so the result is
    // deterministic.
    for (std::uint32_t bit = 0; bit < length; ++bit) {
        std::vector<std::vector<std::uint8_t>> rows(
            network.chains, std::vector<std::uint8_t>(network.channels + 1, 0));
        for (std::uint32_t chain = 0; chain < network.chains; ++chain) {
            for (const std::uint32_t channel : network.decompressor[chain]) {
                rows[chain][channel] ^= 1;
            }
            rows[chain][network.channels] = chain_in[chain][bit] == 1 ? 1 : 0;
        }
        std::vector<std::uint32_t> pivot_column(network.chains, network.channels);
        std::uint32_t rank = 0;
        for (std::uint32_t column = 0; column < network.channels && rank < network.chains;
             ++column) {
            std::uint32_t pivot = rank;
            while (pivot < network.chains && rows[pivot][column] == 0) {
                ++pivot;
            }
            if (pivot == network.chains) {
                continue;
            }
            std::swap(rows[rank], rows[pivot]);
            for (std::uint32_t row = 0; row < network.chains; ++row) {
                if (row != rank && rows[row][column] != 0) {
                    for (std::uint32_t c = column; c <= network.channels; ++c) {
                        rows[row][c] ^= rows[rank][c];
                    }
                }
            }
            pivot_column[rank] = column;
            ++rank;
        }
        for (std::uint32_t row = rank; row < network.chains; ++row) {
            bool all_zero = true;
            for (std::uint32_t column = 0; column < network.channels; ++column) {
                if (rows[row][column] != 0) {
                    all_zero = false;
                    break;
                }
            }
            if (all_zero && rows[row][network.channels] != 0) {
                error =
                    "Xor decompressor cannot reproduce chain inputs at bit " + std::to_string(bit);
                return false;
            }
        }
        for (std::uint32_t row = 0; row < rank; ++row) {
            out.channels[static_cast<std::size_t>(bit) * network.channels + pivot_column[row]] =
                rows[row][network.channels];
        }
    }
    return true;
}

bool compact_outputs(const CompressionNetwork& network,
                     const std::vector<std::vector<std::uint8_t>>& chain_out,
                     const std::uint32_t length, std::vector<std::uint8_t>& expect,
                     std::vector<std::uint8_t>& mask, std::string& error,
                     const std::vector<std::vector<std::uint8_t>>& chain_masks) {
    if (chain_out.size() != network.chains) {
        error = "chain output count does not match the network";
        return false;
    }
    for (const auto& chain : chain_out) {
        if (chain.size() != length) {
            error = "chain output length does not match";
            return false;
        }
    }
    if (!chain_masks.empty()) {
        if (chain_masks.size() != network.chains) {
            error = "chain mask count does not match the network";
            return false;
        }
        for (const auto& chain : chain_masks) {
            if (chain.size() != length) {
                error = "chain mask length does not match";
                return false;
            }
        }
    }
    expect.assign(static_cast<std::size_t>(length) * network.outputs, 0);
    mask.assign(static_cast<std::size_t>(length) * network.outputs, 0);
    for (std::uint32_t output = 0; output < network.outputs; ++output) {
        for (std::uint32_t bit = 0; bit < length; ++bit) {
            std::uint8_t value = 0;
            std::uint8_t masked = 0;
            for (const std::uint32_t chain : network.compactor[output]) {
                const std::uint8_t sample = chain_out[chain][bit];
                const bool chain_masked = !chain_masks.empty() && chain_masks[chain][bit] != 0;
                if (sample >= 2 || chain_masked) {
                    masked = 1;
                } else if (sample == 1) {
                    value ^= 1;
                }
            }
            const std::size_t index = static_cast<std::size_t>(bit) * network.outputs + output;
            mask[index] = masked;
            expect[index] = masked != 0 ? 0 : value;
        }
    }
    return true;
}

}  // namespace gmax::compress
