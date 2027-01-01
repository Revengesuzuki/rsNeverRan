// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace rsnr {

// def or class that is not inside a function.
struct PythonName {
    std::string name;
    int line = 0;       // of the word def or class
    bool isClass = false;
    int inside = -1;    // the class around it, as its place in the list
    bool nested = false;  // in an if, try, with or loop, so it may not be there
    bool off = false;     // __test__ = False
    bool on = false;      // __test__ = True, which counts more than that of a base
    int deleted = 0;      // the line of del
    std::string bases;    // class: what stands in the parentheses
    std::vector<std::string> marks;  // decorators without the @, and pytestmark of a class
};

struct PythonImport {
    std::string module;  // as written, with dots in front
    std::string name;    // "*" for all, empty for the module itself
    std::string as;      // what it is called here
    int line = 0;
    bool nested = false;  // as above
};

struct PythonFile {
    std::vector<PythonName> names;
    std::vector<PythonImport> imports;
    std::vector<std::string> marks;  // pytestmark
    bool off = false;                // __test__ = False for the whole file
};

// No Python is started, and nothing is imported. Strings are "" in everything that this gives back.
PythonFile readPython(std::string_view text);

}  // namespace rsnr
