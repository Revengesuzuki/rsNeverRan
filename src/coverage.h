// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "util.h"

namespace rsnr {

using LineCounts = std::map<std::string, std::map<int, bool>>;  // file -> line with code -> did it run

// Adds the output of "gcov --stdout" or "llvm-cov gcov --stdout" for one object. Gives back what gcov complains
// about, or "". A relative file name counts from the directory in the output, or else from here.
std::string readGcov(std::string_view output, const fs::path& here, LineCounts& lines);

// The gcov that belongs to this compiler, as the beginning of a command line. Empty if there is none.
std::vector<std::string> gcovOf(const fs::path& compiler);

}  // namespace rsnr
