// SPDX-License-Identifier: GPL-3.0-or-later
#include "coverage.h"

#include <cctype>
#include <cstdlib>

namespace rsnr {

// Lines look like        12*:   34:    EXPECT_EQ(a, b);
// with - for a line without code, and #####, =====, $$$$$ or %%%%% for one that never ran.
std::string readGcov(std::string_view output, const fs::path& here, LineCounts& lines) {
    std::map<int, bool>* file = nullptr;
    fs::path base = here;
    std::string source;
    auto open = [&] {
        const fs::path p(source);
        file = &lines[(p.is_absolute() ? p : base / p).lexically_normal().generic_string()];
    };
    for (std::size_t at = 0; at < output.size();) {
        const std::size_t end = std::min(output.find('\n', at), output.size());
        std::string_view l = output.substr(at, end - at);
        at = end + 1;
        if (!l.empty() && l.back() == '\r') l.remove_suffix(1);
        const std::size_t first = l.find(':'), second = first == l.npos ? l.npos : l.find(':', first + 1);
        const std::string count = trim(l.substr(0, std::min(first, l.size())));
        const std::string number = second == l.npos ? "" : trim(l.substr(first + 1, second - first - 1));
        if (number.empty() || number.size() > 9 || number.find_first_not_of("0123456789") != number.npos || count.empty() || count.find_first_not_of("0123456789*-#=$%") != count.npos) {
            // The rest are names of functions with a colon at the end, and what goes wrong. With data from another build all lines count as never run.
            if (endsWith(l, ":")) continue;
            for (const char* bad : {"stamp mismatch", "checksum mismatch", ":version '", "cannot open", ": No such file", "not a gcov", "Invalid .gc", "corrupt"})
                if (l.find(bad) != l.npos) return trim(l);
            continue;
        }
        const std::string_view text = l.substr(second + 1);
        const int n = std::atoi(number.c_str());
        if (n == 0) {
            if (startsWith(text, "Source:")) { source = text.substr(7); base = here; open(); }
            else if (startsWith(text, "Working directory:")) { base = std::string(text.substr(18)); open(); }
        } else if (file && count != "-") (*file)[n] |= std::isdigit(static_cast<unsigned char>(count[0])) != 0 && count != "0" && count != "0*";
    }
    return "";
}

std::vector<std::string> gcovOf(const fs::path& compiler) {
    std::error_code ec;
    const fs::path real = fs::canonical(compiler, ec);
    // g++-13 has gcov-13, clang++-18 has llvm-cov-18, and x86_64-linux-gnu-g++ has x86_64-linux-gnu-gcov.
    for (const fs::path& c : {compiler, real}) {
        const std::string name = c.filename().string();
        for (const auto& [from, to] : {std::pair{"clang++", "llvm-cov"}, std::pair{"clang", "llvm-cov"}, std::pair{"g++", "gcov"}}) {
            const auto at = name.rfind(from);
            if (at == name.npos) continue;
            const fs::path tool = c.parent_path() / (name.substr(0, at) + to + name.substr(at + std::string(from).size()));
            if (!isExecutable(tool)) break;
            return std::string(to) == "gcov" ? std::vector<std::string>{tool.string()} : std::vector<std::string>{tool.string(), "gcov"};
        }
    }
    // On macOS /usr/bin/c++ and /usr/bin/gcov both hand over to Xcode.
    if (const fs::path tool = compiler.parent_path() / "gcov"; compiler.filename() == "c++" && isExecutable(tool)) return {tool.string()};
    return {};
}

}  // namespace rsnr
