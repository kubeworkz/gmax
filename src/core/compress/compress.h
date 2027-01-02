#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gmax::compress {

// WP-202/WP-203: in-house test compression baseline. The network is a
// deterministic linear map over GF(2): the decompressor expands `channels`
// compressed input bits to `chains` scan-in streams, and the compactor folds
// `chains` scan-out streams into `outputs` observation channels.
//
// Bit layouts are deterministic and documented on each function:
//   channels vector: length * network.channels, index = bit * channels + channel
//   expect/mask:     length * network.outputs,  index = bit * outputs + output
//   per-chain data:  chain_in[chain][bit] and chain_out[chain][bit]

enum class CompressionKind : std::uint8_t { Illinois, Xor };

std::string_view compression_kind_name(CompressionKind kind);

struct CompressionConfig {
    CompressionKind kind = CompressionKind::Illinois;
    std::uint32_t chains = 4;
    std::uint32_t channels = 1;
    std::uint32_t outputs = 1;
    std::string name;
};

// `decompressor[chain]` lists the input channel indices XORed into that chain's
// scan-in. `compactor[output]` lists the scan-out chain indices XORed into that
// observation channel. Lists are sorted, unique and non-empty.
struct CompressionNetwork {
    std::string name;
    CompressionKind kind = CompressionKind::Illinois;
    std::uint32_t channels = 0;
    std::uint32_t chains = 0;
    std::uint32_t outputs = 0;
    std::vector<std::vector<std::uint32_t>> decompressor;
    std::vector<std::vector<std::uint32_t>> compactor;

    friend bool operator==(const CompressionNetwork&, const CompressionNetwork&) = default;
};

// Builds the deterministic default network:
//   Illinois: chain i receives channel i % channels (broadcast groups).
//   Xor:      chain i receives a deterministic nonzero mix of channels, starting
//             with channel i % channels.
// Compactor output j observes all chains where chain % outputs == j.
// `channels`, `chains` and `outputs` are at least 1; `outputs` is clamped to the
// chain count so every compactor channel is non-empty.
CompressionNetwork build_network(const CompressionConfig& config);

// Stable JSON document for network ingestion and reporting.
std::string write_network_json(const CompressionNetwork& network);

// Reads an externally described network. Every field is required: name, kind
// ("illinois" or "xor"), channels, chains, outputs, decompressor, compactor.
// Invalid kinds, zero sizes, malformed lists, out-of-range indices and empty
// lists are refused with an error.
bool read_network_json(std::string_view text, CompressionNetwork& network, std::string& error);

struct CompressedVector {
    std::vector<std::uint8_t> channels;
    std::vector<std::uint8_t> expect;
    std::vector<std::uint8_t> mask;
};

// Expands compressed input channels to per-chain scan-in streams. Each output
// entry has `length` bits. Values at or above 2 are treated as 0 in expansion.
std::vector<std::vector<std::uint8_t>> expand_inputs(const CompressionNetwork& network,
                                                     const std::vector<std::uint8_t>& channels,
                                                     std::uint32_t length);

// Encodes per-chain scan-in streams into `out.channels`. For Xor, solves the
// linear equations over GF(2) deterministically (free variables 0). For
// Illinois, chains that share a channel must agree at every bit; otherwise the
// encode is refused with an error.
bool compress_inputs(const CompressionNetwork& network,
                     const std::vector<std::vector<std::uint8_t>>& chain_in, std::uint32_t length,
                     CompressedVector& out, std::string& error);

// Applies the compactor to per-chain scan-out streams. Values in `chain_out`
// 0/1 are known; any value >= 2 is unknown. Optional `chain_masks` marks a bit
// as X when nonzero; if empty no explicit mask is applied. `expect` and `mask`
// are resized to `length * network.outputs`. A mask bit is set when any chain
// included in that output is unknown or masked; its expect bit is 0.
bool compact_outputs(const CompressionNetwork& network,
                     const std::vector<std::vector<std::uint8_t>>& chain_out, std::uint32_t length,
                     std::vector<std::uint8_t>& expect, std::vector<std::uint8_t>& mask,
                     std::string& error,
                     const std::vector<std::vector<std::uint8_t>>& chain_masks = {});

}  // namespace gmax::compress
