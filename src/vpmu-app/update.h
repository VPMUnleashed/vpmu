// license:BSD-3-Clause

// VPMU app: "Check for updates" and "Download and install". Only when clicked: one request to GitHub's latest-release
// API for VPMUnleashed/vpmu; then, if asked, that release's file for this system and its SHA256SUMS.txt, from the
// release's own download addresses over HTTPS. The file's SHA-256 must be the one SHA256SUMS.txt (and GitHub's own
// record of the file, when it gives one) names before anything is run. Nothing but the User-Agent (VPMU/<version>)
// and Accept headers goes with the requests.
#pragma once

#include "common.h"
#include "platform.h"

struct Vpx;

struct UpdateResult
{
   bool ok = false;          // the request was answered
   bool newer = false;       // a newer VPMU is out
   bool no_http = false;     // this system can not make the request (Linux without libcurl): open the releases page
   std::string latest;       // its version
   std::string tag;          // its release's tag ("v1.2.3")
   std::string url;          // its release page
   std::string asset;        // its file for this system ("" if it has none)
   uint64_t asset_size = 0;
   std::string asset_digest; // GitHub's SHA-256 of it, when the release's record gives one
   std::string error;
};

UpdateResult check_for_update();

// The release's file for this system: VPMU-<tag>-windows-x64-setup.exe, VPMU-<tag>-linux-x64.tar.gz, ...
std::string update_asset_name(const std::string& tag);
fs::path update_dir();              // where it is downloaded and unpacked: <temp>/VPMU-update
fs::path update_log();              // the installer's log: <temp>/vpmu-update.log

// Downloads the release's file and SHA256SUMS.txt into update_dir() and checks the file's SHA-256: its path, else
// false and why. transfer: its progress, and its stop
bool download_update(const UpdateResult& u, plat::Transfer& transfer, fs::path& file, std::string& error);

// What installs a downloaded, checked release for this VPX: Windows: its setup, for the same VPX folders and VPMU's
// own folder (from_window: its progress shows and it opens VPMU again; else nothing shows); Linux, macOS: the release
// unpacked (tar) and its install.sh. Empty and why if it can not
std::vector<std::string> update_command(const Vpx& x, const fs::path& file, bool from_window, std::string& error);

// Exposed for the tests: the first "key": "value" of a JSON text, its escapes undone, and the SHA-256 that a
// sha256sum-style list names for a file
std::string json_string(const std::string& json, const std::string& key);
std::string listed_hash(const std::string& sums, const std::string& name);
