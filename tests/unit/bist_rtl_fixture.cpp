// WP-513: writes the generated MATS+ and March C- controllers for a 4-word x
// 4-bit macro and prints the signature the March engine computes for each on a
// clean memory. The process test compiles and simulates the RTL and compares.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>

#include "core/bist/controller.h"
#include "core/bist/march.h"

namespace bist = gmax::bist;

namespace {

bool write_file(const std::filesystem::path& path, const std::string& text) {
    std::ofstream file(path, std::ios::binary);
    if (!file) {
        return false;
    }
    file << text;
    return file.good();
}

std::string signature_hex(const std::uint32_t signature) {
    std::ostringstream out;
    out << std::hex << std::setw(8) << std::setfill('0') << signature;
    return out.str();
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: bist_rtl_fixture <output-dir>" << std::endl;
        return 2;
    }
    const std::filesystem::path directory = argv[1];
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) {
        std::cerr << "cannot create '" << directory.string() << "': " << error.message()
                  << std::endl;
        return 1;
    }
    const bist::MemoryShape shape{2, 4};
    for (const auto& item : {std::pair{std::string("mats_plus"), bist::mats_plus()},
                             std::pair{std::string("march_c_minus"), bist::march_c_minus()}}) {
        const bist::ControllerRtl rtl = bist::generate_controller(item.second, shape);
        if (!rtl.ok) {
            for (const std::string& message : rtl.errors) {
                std::cerr << item.first << ": " << message << std::endl;
            }
            return 1;
        }
        if (!write_file(directory / (item.first + ".v"), rtl.text)) {
            std::cerr << "cannot write " << item.first << ".v" << std::endl;
            return 1;
        }
        bist::ArrayMemory memory(shape);
        const bist::MarchResult result = bist::run_march(item.second, shape, memory);
        if (!result.ok || !result.passed) {
            std::cerr << item.first << ": clean run did not pass" << std::endl;
            return 1;
        }
        std::cout << item.first << "=" << signature_hex(result.signature) << std::endl;
    }
    return 0;
}
