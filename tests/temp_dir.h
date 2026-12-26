// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "util.h"

// A directory that removes itself, for tests that need real files.
class TempDir {
public:
    const rsnr::fs::path& path() const { return dir_.path(); }
    void write(const std::string& name, const std::string& text) const { rsnr::writeFile(path() / name, text); }

private:
#ifdef _WIN32  // Visual Studio does not record what it reads in the temporary directory
    rsnr::ScratchDir dir_{"rsnr-test", rsnr::fs::current_path()};
#else
    rsnr::ScratchDir dir_{"rsnr-test"};
#endif
};
