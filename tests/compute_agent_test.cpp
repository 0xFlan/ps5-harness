// The peer-compute route is deliberately narrow: a fixed /api/compute/v1 path,
// a bearer token from the peer link, and no provider-key fallback. This test
// pins those properties without a network or a real model.

#include <cassert>
#include <cstdio>
#include <string>

#include "ps5h/agent.h"
#include "ps5h/core.h"
#include "ps5h/policy.h"
#include "ps5h/secrets.h"

using namespace ps5h;

namespace {

std::string authorization(const HttpRequest& request) {
  for (const auto& header : request.headers) {
    if (header.first == "Authorization") return header.second;
  }
  return std::string();
}

std::string completion_body() {
  return "{\"model\":\"remote\",\"choices\":[{\"message\":{\"role\":"
         "\"assistant\",\"content\":\"ok\"}}],\"usage\":{\"prompt_tokens\":1,"
         "\"completion_tokens\":1,\"total_tokens\":2}}";
}

}  // namespace

int main() {
  int calls = 0;
  HttpRequest seen;
  HttpFn http = [&](const HttpRequest& request) -> HttpResponse {
    ++calls;
    seen = request;
    HttpResponse response;
    response.status = 200;
    response.body = completion_body();
    return response;
  };
  LogFn quiet = [](const std::string&) {};
  ToolRegistry registry;
  UrlPolicy policy;  // https-only: the compute branch must not use this policy.
  AgentOptions options;
  options.max_steps = 1;
  options.system_prompt = "compute test";

  ModelConfig config;
  config.base_url = "http://192.168.1.5:8787/api/compute/v1";
  config.model = "remote";
  config.compute_peer = "studio";
  config.api_key_env = "SHOULD_NOT_BE_USED";
  Agent agent(config, http, registry, [](const std::string&) { return "wrong"; },
              quiet, quiet, policy, SecretSet{});
  agent.set_compute_token("0123456789abcdef");
  assert(agent.run("hello", options));
  assert(calls == 1);
  assert(seen.url == "http://192.168.1.5:8787/api/compute/v1/chat/completions");
  assert(authorization(seen) == "Bearer 0123456789abcdef");
  assert(seen.body.find("\"model\":\"remote\"") != std::string::npos);

  // A compute route with any other path is refused before the HTTP client.
  ModelConfig wrong = config;
  wrong.base_url = "http://192.168.1.5:8787/v1";
  Agent bad(wrong, http, registry, [](const std::string&) { return ""; },
            quiet, quiet, policy, SecretSet{});
  assert(!bad.run("hello", options));
  assert(calls == 1);

  // A compute route without the peer token never calls out.
  ModelConfig no_key = config;
  Agent missing(no_key, http, registry, [](const std::string&) { return ""; },
                quiet, quiet, policy, SecretSet{});
  assert(!missing.run("hello", options));
  assert(calls == 1);

  std::printf("compute_agent_test: ok\n");
  return 0;
}
