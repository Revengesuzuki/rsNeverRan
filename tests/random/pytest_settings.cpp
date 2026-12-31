// SPDX-License-Identifier: GPL-3.0-or-later
// Prints what readPytestSettings() finds in the files that are named on the command line. See pytest_settings.py.
#include <iostream>

#include "pytest.h"
#include "util.h"

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        const rsnr::fs::path file(argv[i]);
        rsnr::PytestSettings s;
        std::cout << rsnr::readPytestSettings(file.filename().string(), rsnr::readFile(file), s);
        for (const auto* words : {&s.files, &s.classes, &s.functions, &s.testpaths, &s.norecurse, &s.options}) {
            std::cout << '\1';
            for (const auto& w : *words) std::cout << w << '\2';
        }
        std::cout << '\3';
    }
}
