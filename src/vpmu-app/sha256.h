// license:BSD-3-Clause

// VPMU app: SHA-256 (FIPS 180-4), for the setup's list of VPMU's files
#pragma once

#include "common.h"

// The file's SHA-256 in lower-case hex, or empty if it can not be read
std::string sha256_file(const fs::path& p);
std::string sha256_hex(std::string_view data);
