#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/bscan/cells.h"
#include "core/bscan/tap.h"
#include "core/db/design.h"

namespace gmax::bscan {

// WP-503: the IEEE 1149.1 BSDL writer, linter and round-trip parser. The writer
// emits one entity/architecture with the package pin map, TAP attributes,
// instruction register, IDCODE, boundary length and boundary register. A file
// is released only after the linter and round-trip parse accept it.

struct BsdlOptions {
    std::string entity;   // defaults to the top module name
    std::string package;  // defaults to bsr.package
    TapConfig tap;
    TapPinMap pins;
};

struct BsdlResult {
    bool ok = false;
    std::string text;
    std::vector<std::string> errors;
};

BsdlResult write_bsdl(const db::Design& design, const BoundaryScan& bsr,
                      const BsdlOptions& options);

struct BsdlIssue {
    bool error = true;
    std::string message;
};

struct BsdlValidation {
    bool ok = false;
    std::vector<BsdlIssue> issues;
    std::size_t error_count() const;
    std::size_t warning_count() const;
};

struct BsdlCell {
    std::uint32_t index = 0;
    std::string type;
    std::string port;
    std::string function;
    std::string safe;
    std::int32_t control = -1;
    std::int32_t disval = 0;
    std::string rslt;

    friend bool operator==(const BsdlCell&, const BsdlCell&) = default;
};

struct BsdlDevice {
    std::string entity;
    std::string architecture;
    std::string package;
    std::uint32_t instruction_length = 0;
    std::uint32_t idcode = 0;
    bool has_idcode_register = false;
    std::string instruction_capture;
    std::vector<std::pair<std::string, std::string>> opcodes;  // name, bits (MSB..LSB)
    std::vector<std::pair<std::string, std::string>> ports;    // name, direction
    std::vector<std::pair<std::string, std::string>> pin_map;  // port, pin
    std::uint32_t boundary_length = 0;
    std::vector<BsdlCell> cells;
};

struct BsdlParseResult {
    bool ok = false;
    BsdlDevice device;
    std::vector<std::string> errors;
};

BsdlParseResult parse_bsdl(std::string_view text);
BsdlValidation validate_bsdl(std::string_view text);

// True when the parsed device describes the same boundary register, TAP and
// package as the model. `error` names the first mismatch.
bool bsdl_matches(const BsdlDevice& device, const db::Design& design, const BoundaryScan& bsr,
                  const BsdlOptions& options, std::string& error);

}  // namespace gmax::bscan
