// WP-106: runs every fuzz seed corpus through its reader. Built with the normal
// compiler so the corpora are exercised in the default ctest matrix even when
// the libFuzzer targets (clang only) are not built. Each corpus must contain at
// least one valid seed and at least one malformed seed, and a malformed seed
// must return a non-empty error, never an empty one.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "core/frontend/liberty.h"
#include "core/frontend/yosys.h"
#include "core/pattern/stil.h"

namespace {

int failures = 0;

std::vector<std::filesystem::path> corpus_files(const std::string& name) {
    std::vector<std::filesystem::path> files;
    const std::filesystem::path directory = std::filesystem::path(GMAX_FUZZ_CORPUS_DIR) / name;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(directory, error)) {
        if (entry.is_regular_file()) {
            files.push_back(entry.path());
        }
    }
    return files;
}

std::string read_text(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

}  // namespace

int main() {
    {
        const std::vector<std::filesystem::path> files = corpus_files("stil");
        bool valid = false;
        bool malformed = false;
        for (const std::filesystem::path& path : files) {
            const gmax::pattern::StilReadResult result = gmax::pattern::read_stil(read_text(path));
            if (result.ok) {
                valid = true;
            } else {
                malformed = true;
                if (result.error.empty()) {
                    std::cerr << "FAIL STIL seed " << path.string() << " failed without an error"
                              << std::endl;
                    ++failures;
                }
            }
        }
        if (files.empty() || !valid) {
            std::cerr << "FAIL the STIL corpus needs at least one valid seed" << std::endl;
            ++failures;
        }
        if (!malformed) {
            std::cerr << "FAIL the STIL corpus needs at least one malformed seed" << std::endl;
            ++failures;
        }
    }
    {
        const std::vector<std::filesystem::path> files = corpus_files("liberty");
        bool valid = false;
        bool malformed = false;
        for (const std::filesystem::path& path : files) {
            gmax::frontend::Library library;
            const gmax::db::Status status = gmax::frontend::read_library(read_text(path), library);
            if (status.ok()) {
                if (!library.cells.empty()) {
                    valid = true;
                }
            } else {
                malformed = true;
                if (status.message().empty()) {
                    std::cerr << "FAIL Liberty seed " << path.string() << " failed without an error"
                              << std::endl;
                    ++failures;
                }
            }
        }
        if (files.empty() || !valid) {
            std::cerr << "FAIL the Liberty corpus needs at least one valid seed" << std::endl;
            ++failures;
        }
        if (!malformed) {
            std::cerr << "FAIL the Liberty corpus needs at least one malformed seed" << std::endl;
            ++failures;
        }
    }
    {
        const std::vector<std::filesystem::path> files = corpus_files("yosys");
        bool valid = false;
        bool malformed = false;
        for (const std::filesystem::path& path : files) {
            const gmax::frontend::ImportResult result =
                gmax::frontend::import_yosys_json(read_text(path), "top");
            if (result.ok) {
                valid = true;
            } else {
                malformed = true;
                bool has_message = false;
                for (const gmax::frontend::Diagnostic& diagnostic : result.diagnostics) {
                    if (diagnostic.is_error() && !diagnostic.message.empty()) {
                        has_message = true;
                        break;
                    }
                }
                if (!has_message) {
                    std::cerr << "FAIL Yosys seed " << path.string() << " failed without an error"
                              << std::endl;
                    ++failures;
                }
            }
        }
        if (files.empty() || !valid) {
            std::cerr << "FAIL the Yosys corpus needs at least one valid seed" << std::endl;
            ++failures;
        }
        if (!malformed) {
            std::cerr << "FAIL the Yosys corpus needs at least one malformed seed" << std::endl;
            ++failures;
        }
    }
    if (failures != 0) {
        return 1;
    }
    std::cout << "fuzz seeds: all corpora ran" << std::endl;
    return 0;
}
