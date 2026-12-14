#include <cassert>
#include <cstdio>
#include <string>

#include "ps5h/core.h"
#include "ps5h/json.h"
#include "ps5h/policy.h"
#include "ps5h/web_tools.h"

using namespace ps5h;

namespace {

const char* kPage =
    "<html><head><title>Demo &amp; Test</title><script>bad()</script></head>"
    "<body><h1>Hello</h1><p>Alpha <b>beta</b> gamma.</p>"
    "<a href=\"/docs/page\">Docs</a>"
    "<a href=\"https://example.com/outside\">Outside</a>"
    "<a href=\"javascript:bad()\">Bad</a></body></html>";

const char* kSearchPage =
    "<html><body>"
    "<a class=\"result__a\" href=\"//duckduckgo.com/l/?uddg=https%3A%2F%2Fexample.com%2Fpage\">"
    "Example result</a>"
    "<div class=\"result__snippet\">A <b>useful</b> snippet.</div>"
    "<a class=\"result__a\" href=\"https://two.example/\">Second result</a>"
    "<div class=\"result__snippet\">Another snippet.</div>"
    "</body></html>";

std::string text_of(const Json& value) {
  return value.is_string() ? value.as_string() : value.dump();
}

Json call(const ToolRegistry& registry, const std::string& name,
          const Json& arguments) {
  const Tool* tool = registry.find(name);
  assert(tool != nullptr);
  return tool->handler(arguments);
}

}  // namespace

int main() {
  UrlPolicy loopback;
  loopback.https_only = false;
  loopback.deny_private_ranges = false;

  int requests = 0;
  std::string last_url;
  HttpFn http = [&](const HttpRequest& request) {
    ++requests;
    last_url = request.url;
    HttpResponse response;
    response.status = 200;
    response.body = request.url.find("search") != std::string::npos ? kSearchPage : kPage;
    return response;
  };

  bool network = false;
  WebToolConfig config;
  config.http = http;
  config.policy = loopback;
  config.network_allowed = [&network] { return network; };
  config.search_url = "http://127.0.0.1:1/search";
  config.max_output_chars = 1000;

  ToolRegistry registry;
  register_web_tools(registry, config);
  assert(registry.tools().size() == 4);

  Json query = Json::object();
  query["query"] = "harness";
  const Json blocked = call(registry, "web_search", query);
  assert(!blocked["ok"].as_bool(true));
  assert(text_of(blocked).find("network is disabled") != std::string::npos);
  assert(requests == 0);

  network = true;
  const Json search = call(registry, "web_search", query);
  assert(search["ok"].as_bool(false));
  assert(search["results"].size() == 2);
  assert(search["results"][0]["title"].as_string() == "Example result");
  assert(search["results"][0]["url"].as_string() == "https://example.com/page");
  assert(search["results"][0]["snippet"].as_string() == "A useful snippet.");
  assert(last_url.find("q=harness") != std::string::npos);

  Json open = Json::object();
  open["url"] = "http://127.0.0.1:1/demo";
  const Json page = call(registry, "browser_open", open);
  assert(page["ok"].as_bool(false));
  assert(page["title"].as_string() == "Demo & Test");
  assert(page["text"].as_string().find("Alpha beta gamma.") != std::string::npos);
  assert(page["text"].as_string().find("bad()") == std::string::npos);
  assert(page["links"].size() == 2);
  assert(page["links"][0]["url"].as_string() == "http://127.0.0.1:1/docs/page");
  assert(page["links"][1]["url"].as_string() == "https://example.com/outside");

  // The page cache still answers searches and links after network is closed.
  network = false;
  Json find = Json::object();
  find["query"] = "BETA";
  const Json found = call(registry, "browser_find", find);
  assert(found["ok"].as_bool(false));
  assert(found["count"].as_number() == 1);
  assert(found["matches"][0]["context"].as_string().find("beta") != std::string::npos);
  assert(found["url"].as_string() == "http://127.0.0.1:1/demo");

  Json filter = Json::object();
  filter["filter"] = "docs";
  const Json links = call(registry, "browser_links", filter);
  assert(links["ok"].as_bool(false));
  assert(links["links"].size() == 1);
  assert(links["links"][0]["url"].as_string().find("/docs/page") != std::string::npos);
  network = true;

  Json relative = Json::object();
  relative["url"] = "/relative";
  assert(!call(registry, "browser_open", relative)["ok"].as_bool(true));
  Json bad_scheme = Json::object();
  bad_scheme["url"] = "file:///tmp/nope";
  assert(!call(registry, "browser_open", bad_scheme)["ok"].as_bool(true));

  // A secure policy refuses the cleartext test URL before the backend runs.
  WebToolConfig secure = config;
  secure.policy.https_only = true;
  ToolRegistry secure_registry;
  register_web_tools(secure_registry, secure);
  const Json refused = call(secure_registry, "browser_open", open);
  assert(!refused["ok"].as_bool(true));
  assert(text_of(refused).find("URL policy") != std::string::npos);

  Json missing = Json::object();
  assert(!call(registry, "browser_find", missing)["ok"].as_bool(true));

  std::printf("web_tools_test: ok (%zu tools)\n", registry.tools().size());
  return 0;
}
