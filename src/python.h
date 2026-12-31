// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace rsnr {

// def or class in a Python file that is not inside a function. No Python is started, and nothing is imported.
struct PythonName {
    std::string name;
    int line = 0;       // of the word def or class
    bool isClass = false;
    int inside = -1;    // the class around it, as its place in the list
    std::string bases;  // class: what stands in the parentheses
};

std::vector<PythonName> readPython(std::string_view text);

}  // namespace rsnr
