#pragma once

#include <cstddef>
#include <functional>
#include <string>

#include "ps5h/core.h"
#include "ps5h/policy.h"

namespace ps5h {

// Web search and page tools. The tools are read-only, but they make network
// requests, so every call first checks the shared network gate. URL checks use
// the same UrlPolicy as the rest of the harness; a tool cannot reach a URL that
// the policy would reject.
struct WebToolConfig {
  HttpFn http;
  UrlPolicy policy;
  // The permission layer owns this answer. A missing callback is a closed gate.
  std::function<bool()> network_allowed;
  std::string search_url = "https://html.duckduckgo.com/html/";
  std::size_t max_body_bytes = 2u * 1024u * 1024u;
  std::size_t max_output_chars = 20000;
};

// Adds web_search, browser_open, browser_find and browser_links. The three
// browser tools share one bounded page cache; a process can open one page at a
// time, which is enough for a read-only browsing step and keeps memory low.
void register_web_tools(ToolRegistry& registry, const WebToolConfig& config);

}  // namespace ps5h
