// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <map>
#include <set>
#include <string>
#include <string_view>

namespace rsnr {

// What programs wrote while they ran their tests. Names are without spaces, because Catch2 wraps long ones.
struct Results {
    std::set<std::string> ran;
    std::map<std::string, std::string> skipped;  // test, or suite of Boost.Test with a "/" at the end -> the reason, may be empty
    std::string all;                             // GoogleTest: nothing ran because its environment said so

    void add(const Results& other);
    // Was this test only skipped? If so, why. In doubt it ran.
    bool skips(const std::string& name, std::string& why) const;
};

Results readOutput(std::string_view output);  // of GoogleTest, Catch2 or Boost.Test

// LastTest.log of CTest: the name of each entry with what its program wrote.
std::map<std::string, Results> readTestLog(std::string_view log);

}  // namespace rsnr
