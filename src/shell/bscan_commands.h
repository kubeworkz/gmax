#pragma once

#include <string>

namespace gmax::shell {

class Cli;

// WP-501..WP-506: boundary-scan commands (insert_bsr, insert_bscan_netlist,
// write_bsdl, write_bscan_vectors, run_bscan_drc, verify_bscan).
bool register_bscan_commands(Cli& cli, std::string& error);

}  // namespace gmax::shell
