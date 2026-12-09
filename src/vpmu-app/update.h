// license:BSD-3-Clause

// VPMU app: "Check for updates": one request to GitHub's latest-release API, made only when the button is clicked;
// nothing but the User-Agent (VPMU/<version>) and Accept headers goes with it
#pragma once

#include "common.h"

struct UpdateResult
{
   bool ok = false;          // the request was answered
   bool newer = false;       // a newer VPMU is out
   bool no_http = false;     // this system can not make the request (Linux without libcurl): open the releases page
   std::string latest;       // its version
   std::string url;          // its release page
   std::string error;
};

UpdateResult check_for_update();

// The tag of GitHub's answer ("v1.2.3"), empty if none; exposed for the tests
std::string json_string(const std::string& json, const std::string& key);
