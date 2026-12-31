// SPDX-License-Identifier: GPL-3.0-or-later
// Prints what readPython() finds in the files that are named on the standard input. See python_names.py.
#include <iostream>

#include "python.h"
#include "util.h"

int main() {
    for (std::string file; std::getline(std::cin, file);) {
        std::cout << "@" << file << "\n";
        for (const auto& n : rsnr::readPython(rsnr::readFile(file)).names) std::cout << n.line << " " << n.isClass << " " << n.inside << " " << n.name << "\n";
    }
}
