// WP-106: runs every fuzz seed corpus through its reader. Built with the normal
// compiler so the corpora are exercised in the default ctest matrix even when
// the libFuzzer targets (clang only) are not built. Each corpus must contain at
// least one file and at least one valid document for its reader.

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
        for (const std::filesystem::path& path : files) {
            const gmax::pattern::StilReadResult result = gmax::pattern::read_stil(read_text(path));
            if (result.ok) {
                valid = true;
            } else if (result.error.empty()) {
                std::cerr << "FAIL STIL seed " << path.string() << " failed without an error"
                          << std::endl;
                ++failures;
            }
        }
        if (files.empty() || !valid) {
            std::cerr << "FAIL the STIL corpus needs at least one valid seed" << std::endl;
            ++failures;
        }
    }
    {
        const std::vector<std::filesystem::path> files = corpus_files("liberty");
        bool valid = false;
        for (const std::filesystem::path& path : files) {
            gmax::frontend::Library library;
            const gmax::db::Status status = gmax::frontend::read_library(read_text(path), library);
            if (status.ok() && !library.cells.empty()) {
                valid = true;
            }
        }
        if (files.empty() || !valid) {
            std::cerr << "FAIL the Liberty corpus needs at least one valid seed" << std::endl;
            ++failures;
        }
    }
    {
        const std::vector<std::filesystem::path> files = corpus_files("yosys");
        bool valid = false;
        for (const std::filesystem::path& path : files) {
            const gmax::frontend::ImportResult result =
                gmax::frontend::import_yosys_json(read_text(path), "top");
            if (result.ok) {
                valid = true;
            }
        }
        if (files.empty() || !valid) {
            std::cerr << "FAIL the Yosys corpus needs at least one valid seed" << std::endl;
            ++failures;
        }
    }
    if (failures != 0) {
        return 1;
    }
    std::cout << "fuzz seeds: all corpora ran" << std::endl;
    return 0;
}
