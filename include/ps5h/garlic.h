#pragma once

#include <string>

#include "ps5h/core.h"

namespace ps5h {

// Drives a Garlic SaveMgr instance running on this console. SaveMgr mounts a
// save decrypted, exposes the files, and re-encrypts it on unmount; this client
// never handles the console's save keys. The URL is fixed to loopback so saves
// stay on the PS5. The tools are registered by the PS5 build only.
void register_garlic_tools(ToolRegistry& registry, HttpFn http,
                           const std::string& base_url = "http://127.0.0.1:8082");

}  // namespace ps5h
