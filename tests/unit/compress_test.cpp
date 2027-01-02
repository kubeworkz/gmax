// WP-202/WP-203: deterministic in-house compression network unit tests.

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "core/compress/compress.h"

namespace compress = gmax::compress;

namespace {

int failures = 0;

void expect(const bool condition, const std::string& label) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << label << '\n';
    }
}

std::vector<std::vector<std::uint8_t>>
bit_chains(const std::uint32_t chains, const std::uint32_t length, const std::uint32_t seed) {
    std::vector<std::vector<std::uint8_t>> out(chains, std::vector<std::uint8_t>(length, 0));
    for (std::uint32_t chain = 0; chain < chains; ++chain) {
        for (std::uint32_t bit = 0; bit < length; ++bit) {
            out[chain][bit] = static_cast<std::uint8_t>(((chain * 7 + bit * 3 + seed) % 2));
        }
    }
    return out;
}

void test_xor_roundtrip() {
    compress::CompressionConfig config;
    config.kind = compress::CompressionKind::Xor;
    config.chains = 4;
    config.channels = 3;
    config.outputs = 2;
    config.name = "xor4";
    const compress::CompressionNetwork network = compress::build_network(config);
    expect(network.chains == 4 && network.channels == 3 && network.outputs == 2,
           "xor network shape");
    expect(network.decompressor.size() == 4 && network.compactor.size() == 2,
           "xor matrix dimensions");
    bool mixed = false;
    for (const auto& list : network.decompressor) {
        mixed = mixed || list.size() > 1;
    }
    expect(mixed, "xor decompressor mixes channels");
    const compress::CompressionNetwork again = compress::build_network(config);
    expect(network == again, "network construction is deterministic");

    const std::uint32_t length = 8;
    const auto chain_in = bit_chains(4, length, 1);
    compress::CompressedVector compressed;
    std::string error;
    expect(compress::compress_inputs(network, chain_in, length, compressed, error),
           "xor compress solves any compatible vector: " + error);
    expect(compressed.channels.size() == length * network.channels, "compressed size");
    const auto expanded = compress::expand_inputs(network, compressed.channels, length);
    expect(expanded == chain_in, "xor expand reproduces chain inputs");
}

void test_compactor() {
    compress::CompressionConfig config;
    config.kind = compress::CompressionKind::Illinois;
    config.chains = 4;
    config.channels = 2;
    config.outputs = 2;
    const compress::CompressionNetwork network = compress::build_network(config);
    const std::uint32_t length = 2;
    std::vector<std::vector<std::uint8_t>> chain_out(4, std::vector<std::uint8_t>(length, 0));
    chain_out[0] = {1, 0};
    chain_out[1] = {0, 1};
    chain_out[2] = {1, 1};
    chain_out[3] = {0, 0};
    std::vector<std::uint8_t> expect_bits;
    std::vector<std::uint8_t> mask_bits;
    std::string error;
    expect(compress::compact_outputs(network, chain_out, length, expect_bits, mask_bits, error),
           "compactor accepts chain outputs: " + error);
    // output 0 = chain 0 XOR chain 2, output 1 = chain 1 XOR chain 3.
    expect(expect_bits.size() == 4 && mask_bits.size() == 4, "compactor output size");
    expect(expect_bits[0] == 0 && expect_bits[1] == 0, "compactor bit 0");
    expect(expect_bits[2] == 1 && expect_bits[3] == 1, "compactor bit 1");

    // A single unknown chain masks its whole output channel at that bit only.
    chain_out[2][0] = 2;
    expect(compress::compact_outputs(network, chain_out, length, expect_bits, mask_bits, error),
           "compactor accepts unknown chain output: " + error);
    expect(mask_bits[0] == 1 && mask_bits[1] == 0, "unknown value masks its output bit");
    expect(mask_bits[2] == 0 && mask_bits[3] == 0, "unknown value does not mask other bits");

    std::vector<std::vector<std::uint8_t>> chain_masks(4, std::vector<std::uint8_t>(length, 0));
    chain_out[2][0] = 1;
    chain_masks[1][1] = 1;
    expect(compress::compact_outputs(network, chain_out, length, expect_bits, mask_bits, error,
                                     chain_masks),
           "compactor accepts explicit masks");
    expect(mask_bits[3] == 1 && mask_bits[2] == 0, "explicit mask propagates");
}

void test_illinois() {
    compress::CompressionConfig config;
    config.kind = compress::CompressionKind::Illinois;
    config.chains = 4;
    config.channels = 2;
    config.outputs = 1;
    const compress::CompressionNetwork network = compress::build_network(config);
    expect(network.decompressor[0] == std::vector<std::uint32_t>{0} &&
               network.decompressor[1] == std::vector<std::uint32_t>{1} &&
               network.decompressor[2] == std::vector<std::uint32_t>{0} &&
               network.decompressor[3] == std::vector<std::uint32_t>{1},
           "Illinois broadcasts channel groups");
    const std::uint32_t length = 4;
    std::vector<std::vector<std::uint8_t>> chain_in(4, std::vector<std::uint8_t>(length, 0));
    chain_in[0] = {1, 0, 1, 0};
    chain_in[2] = {1, 0, 1, 0};
    chain_in[1] = {0, 1, 0, 1};
    chain_in[3] = {0, 1, 0, 1};
    compress::CompressedVector compressed;
    std::string error;
    expect(compress::compress_inputs(network, chain_in, length, compressed, error),
           "compatible Illinois chains compress: " + error);
    expect(compressed.channels.size() == length * 2, "Illinois channel size");
    expect(compress::expand_inputs(network, compressed.channels, length) == chain_in,
           "Illinois expand reproduces chain inputs");
    chain_in[2][0] = 0;
    expect(!compress::compress_inputs(network, chain_in, length, compressed, error),
           "incompatible Illinois chains are refused");
    expect(!error.empty(), "Illinois refusal has an error");
}

void test_json() {
    compress::CompressionConfig config;
    config.kind = compress::CompressionKind::Xor;
    config.chains = 4;
    config.channels = 2;
    config.outputs = 2;
    config.name = "net";
    const compress::CompressionNetwork network = compress::build_network(config);
    const std::string text = compress::write_network_json(network);
    expect(text.find("\"kind\":\"xor\"") != std::string::npos, "JSON names the kind");
    expect(text.find("\"decompressor\":[[") != std::string::npos, "JSON writes the decompressor");
    compress::CompressionNetwork read;
    std::string error;
    expect(compress::read_network_json(text, read, error), "network JSON round trip: " + error);
    expect(read == network, "network JSON round trip is structural");
    expect(!compress::read_network_json("not json", read, error), "broken JSON refused");
    std::string bad = text;
    const std::size_t pos = bad.find("\"kind\":\"xor\"");
    if (pos != std::string::npos) {
        bad.replace(pos, std::string("\"kind\":\"xor\"").size(), "\"kind\":\"magic\"");
    }
    expect(!compress::read_network_json(bad, read, error), "unknown kind refused");
    const std::string empty_channels =
        "{\"name\":\"n\",\"kind\":\"illinois\",\"channels\":2,\"chains\":1,"
        "\"outputs\":1,\"decompressor\":[[]],\"compactor\":[[0]]}";
    expect(!compress::read_network_json(empty_channels, read, error),
           "empty decompressor list refused");
    const std::string out_of_range =
        "{\"name\":\"n\",\"kind\":\"illinois\",\"channels\":2,\"chains\":1,"
        "\"outputs\":1,\"decompressor\":[[2]],\"compactor\":[[0]]}";
    expect(!compress::read_network_json(out_of_range, read, error), "out-of-range channel refused");
}

}  // namespace

int main() {
    test_xor_roundtrip();
    test_compactor();
    test_illinois();
    test_json();
    if (failures == 0) {
        std::cout << "compress: all tests passed\n";
        return 0;
    }
    std::cerr << failures << " test(s) failed\n";
    return 1;
}
