// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdlib>
#include <string>

#include <unistd.h>

#include "util.h"

// A directory that removes itself, for tests that need real files.
class TempDir {
public:
    TempDir() {
        std::string t = (rsnr::fs::temp_directory_path() / "rsnr-test-XXXXXX").string();
        if (!mkdtemp(t.data())) throw std::runtime_error("mkdtemp failed");
        path_ = rsnr::fs::canonical(t);
    }
    ~TempDir() {
        std::error_code ec;
        rsnr::fs::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    const rsnr::fs::path& path() const { return path_; }
    void write(const std::string& name, const std::string& text) const { rsnr::writeFile(path_ / name, text); }

private:
    rsnr::fs::path path_;
};
