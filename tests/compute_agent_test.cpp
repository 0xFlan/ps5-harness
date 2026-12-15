// The peer-compute route is deliberately narrow: a fixed /api/compute/v1 path,
// a bearer token from the peer link, and no provider-key fallback. This test
// pins those properties without a network or a real model.

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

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

  // An automatic compute pool tries each validated peer route in order. A busy
  // first peer returns 409; the next peer answers. Each attempt carries only its
  // own peer token and model, and a compute turn never asks for streaming.
  int pool_calls = 0;
  std::vector<std::string> pool_urls;
  std::vector<std::string> pool_auths;
  std::vector<std::string> pool_bodies;
  HttpFn pool_http = [&](const HttpRequest& request) -> HttpResponse {
    ++pool_calls;
    pool_urls.push_back(request.url);
    pool_bodies.push_back(request.body);
    std::string auth;
    for (const auto& header : request.headers) {
      if (header.first == "Authorization") auth = header.second;
    }
    pool_auths.push_back(auth);
    HttpResponse response;
    if (request.url.find("192.168.1.5") != std::string::npos) {
      response.status = 409;
      response.body = "{\"ok\":false,\"error\":\"compute is busy\"}";
      return response;
    }
    response.status = 200;
    response.body =
        "{\"model\":\"pool-b\",\"choices\":[{\"message\":{\"role\":"
        "\"assistant\",\"content\":\"pool answer\"}}],\"usage\":{"
        "\"prompt_tokens\":2,\"completion_tokens\":3,\"total_tokens\":5}}";
    return response;
  };
  ModelConfig pool_config;
  pool_config.base_url = "https://provider.invalid/v1";
  pool_config.model = "configured";
  pool_config.compute_peer = "auto";
  Agent pooled(pool_config, pool_http, registry, [](const std::string&) { return ""; },
               quiet, quiet, policy, SecretSet{});
  pooled.set_compute_routes({
      ComputeRoute{"studio", "http://192.168.1.5:8787", "pool-token-one-0123456789",
                   "pool-a"},
      ComputeRoute{"laptop", "https://192.168.1.6:8787", "pool-token-two-0123456789",
                   "pool-b"},
  });
  Json messages = Json::array();
  Json user = Json::object();
  user["role"] = "user";
  user["content"] = "hello pool";
  messages.push_back(user);
  AgentOptions pool_options;
  pool_options.max_steps = 1;
  pool_options.system_prompt = "pool test";
  std::string streamed;
  pool_options.on_stream = [&streamed](const std::string& delta) {
    streamed += delta;
  };
  std::string pool_answer;
  assert(pooled.run_messages(&messages, pool_options, nullptr, &pool_answer));
  assert(pool_answer == "pool answer");
  assert(streamed == "pool answer");
  assert(pool_calls == 2);
  assert(pool_urls[0] == "http://192.168.1.5:8787/api/compute/v1/chat/completions");
  assert(pool_urls[1] == "https://192.168.1.6:8787/api/compute/v1/chat/completions");
  assert(pool_auths[0] == "Bearer pool-token-one-0123456789");
  assert(pool_auths[1] == "Bearer pool-token-two-0123456789");
  assert(pool_bodies[0].find("\"model\":\"pool-a\"") != std::string::npos);
  assert(pool_bodies[1].find("\"model\":\"pool-b\"") != std::string::npos);
  assert(pool_bodies[0].find("\"stream\"") == std::string::npos);
  assert(pool_bodies[1].find("\"stream\"") == std::string::npos);

  // When every pooled route fails, the agent stops without falling through to
  // the configured provider or sending the provider key anywhere.
  int failed_calls = 0;
  HttpFn busy_http = [&](const HttpRequest&) -> HttpResponse {
    ++failed_calls;
    HttpResponse response;
    response.status = 409;
    response.body = "{\"ok\":false,\"error\":\"compute is busy\"}";
    return response;
  };
  Agent all_busy(pool_config, busy_http, registry,
                 [](const std::string&) { return "provider-key"; }, quiet, quiet,
                 policy, SecretSet{});
  all_busy.set_compute_routes({
      ComputeRoute{"studio", "http://192.168.1.5:8787", "pool-token-one-0123456789",
                   "pool-a"},
      ComputeRoute{"laptop", "http://192.168.1.6:8787", "pool-token-two-0123456789",
                   "pool-b"},
  });
  Json failed_messages = Json::array();
  failed_messages.push_back(user);
  AgentOptions plain_options;
  plain_options.max_steps = 1;
  plain_options.system_prompt = "pool failure";
  assert(!all_busy.run_messages(&failed_messages, plain_options));
  assert(failed_calls == 2);

  std::printf("compute_agent_test: ok\n");
  return 0;
}
