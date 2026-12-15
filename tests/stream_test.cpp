#include <cassert>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "ps5h/agent.h"
#include "ps5h/core.h"
#include "ps5h/json.h"
#include "ps5h/policy.h"
#include "ps5h/secrets.h"
#include "ps5h/stream.h"

using namespace ps5h;

namespace {

ModelConfig local_config() {
  ModelConfig config;
  config.base_url = "http://127.0.0.1:18081/v1";
  config.model = "stream-stub";
  config.local_model = true;
  config.temperature = 0.0;
  return config;
}

HttpResponse stream_response(const HttpRequest& request,
                             const std::vector<std::string>& events) {
  HttpResponse response;
  response.status = 200;
  for (const std::string& event : events) {
    const std::string line = "data: " + event + "\n\n";
    response.body += line;
    if (request.on_chunk) {
      // Split inside the event to prove the parser retains partial lines.
      const std::size_t middle = line.size() / 2;
      request.on_chunk(line.substr(0, middle));
      request.on_chunk(line.substr(middle));
    }
  }
  return response;
}

std::string json_text_reply(const std::string& content) {
  Json message = Json::object();
  message["role"] = "assistant";
  message["content"] = content;
  Json choice = Json::object();
  choice["message"] = message;
  Json root = Json::object();
  root["choices"] = Json::array();
  root["choices"].push_back(choice);
  return root.dump();
}

Agent make_agent(ModelConfig config, HttpFn http, ToolRegistry& registry) {
  return Agent(std::move(config), std::move(http), registry,
               [](const std::string&) { return std::string(); },
               [](const std::string&) {}, [](const std::string&) {},
               UrlPolicy{}, SecretSet{});
}

Agent make_agent(HttpFn http, ToolRegistry& registry) {
  return make_agent(local_config(), std::move(http), registry);
}

void test_stream_text() {
  std::string streamed;
  std::size_t requests = 0;
  HttpFn http = [&](const HttpRequest& request) {
    ++requests;
    const Json body = Json::parse(request.body);
    assert(body["stream"].as_bool(false));
    assert(body["stream_options"]["include_usage"].as_bool(false));
    return stream_response(
        request,
        {"{\"model\":\"stub-model\",\"choices\":[{\"index\":0,\"delta\":{\"content\":\"Hel\"}}]}",
         "{\"choices\":[{\"index\":0,\"delta\":{\"content\":\"lo\"}}]}",
         "{\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}],"
         "\"usage\":{\"prompt_tokens\":7,\"completion_tokens\":2,\"total_tokens\":9}}",
         "[DONE]"});
  };
  ToolRegistry registry;
  Agent agent = make_agent(http, registry);
  AgentOptions options;
  options.max_steps = 2;
  options.system_prompt = "test";
  options.on_stream = [&streamed](const std::string& chunk) { streamed += chunk; };
  AgentRunStats stats;
  assert(agent.run("hello", options, &stats));
  assert(requests == 1);
  assert(streamed == "Hello");
  assert(stats.total_tokens == 9);
  assert(!stats.cancelled);
}

void test_streamed_tool_calls() {
  std::size_t requests = 0;
  int handler_calls = 0;
  std::string streamed;
  HttpFn http = [&](const HttpRequest& request) {
    ++requests;
    if (requests == 1) {
      return stream_response(
          request,
          {"{\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,"
           "\"id\":\"call_1\",\"type\":\"function\",\"function\":{\"name\":\"echo\","
           "\"arguments\":\"{\\\"text\\\":\"}}]}}]}",
           "{\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,"
           "\"function\":{\"arguments\":\"\\\"hi\\\"}\"}}]}}]}",
           "{\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"tool_calls\"}]}",
           "[DONE]"});
    }
    assert(request.body.find("\"tool_call_id\":\"call_1\"") != std::string::npos);
    assert(request.body.find("handled hi") != std::string::npos);
    return stream_response(
        request,
        {"{\"choices\":[{\"index\":0,\"delta\":{\"content\":\"done\"}}]}",
         "[DONE]"});
  };

  ToolRegistry registry;
  Tool echo;
  echo.name = "echo";
  echo.description = "echo";
  echo.parameters = Json::object();
  echo.parameters["type"] = "object";
  echo.parameters["properties"] = Json::object();
  echo.handler = [&handler_calls](const Json& arguments) -> Json {
    ++handler_calls;
    return Json("handled " + arguments["text"].as_string());
  };
  registry.add(std::move(echo));

  Agent agent = make_agent(http, registry);
  AgentOptions options;
  options.max_steps = 3;
  options.system_prompt = "test";
  options.on_stream = [&streamed](const std::string& chunk) { streamed += chunk; };
  assert(agent.run("use echo", options));
  assert(requests == 2);
  assert(handler_calls == 1);
  assert(streamed == "done");
}

void test_json_fallback() {
  std::string streamed;
  HttpFn http = [&](const HttpRequest& request) {
    assert(Json::parse(request.body)["stream"].as_bool(false));
    HttpResponse response;
    response.status = 200;
    response.body = json_text_reply("plain fallback");
    return response;
  };
  ToolRegistry registry;
  Agent agent = make_agent(http, registry);
  AgentOptions options;
  options.max_steps = 2;
  options.system_prompt = "test";
  options.on_stream = [&streamed](const std::string& chunk) { streamed += chunk; };
  assert(agent.run("hello", options));
  assert(streamed == "plain fallback");
}

void test_cancel_during_stream() {
  int handler_calls = 0;
  bool cancel = false;
  HttpFn http = [&](const HttpRequest& request) {
    HttpResponse response = stream_response(
        request,
        {"{\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,"
         "\"id\":\"call_cancel\",\"type\":\"function\",\"function\":{\"name\":\"echo\","
         "\"arguments\":\"{}\"}}]}}]}",
         "[DONE]"});
    // The person pressed Stop while the provider was finishing the tool call.
    cancel = true;
    return response;
  };
  ToolRegistry registry;
  Tool echo;
  echo.name = "echo";
  echo.description = "echo";
  echo.parameters = Json::object();
  echo.parameters["type"] = "object";
  echo.parameters["properties"] = Json::object();
  echo.handler = [&handler_calls](const Json&) -> Json {
    ++handler_calls;
    return Json("must not run");
  };
  registry.add(std::move(echo));

  Agent agent = make_agent(http, registry);
  AgentOptions options;
  options.max_steps = 3;
  options.system_prompt = "test";
  options.cancel = [&cancel]() { return cancel; };
  AgentRunStats stats;
  assert(!agent.run("stop", options, &stats));
  assert(stats.cancelled);
  assert(handler_calls == 0);
}

void test_cancel_before_tool_handler() {
  int handler_calls = 0;
  int cancel_checks = 0;
  HttpFn http = [&](const HttpRequest& request) {
    return stream_response(
        request,
        {"{\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":0,"
         "\"id\":\"call_stop\",\"type\":\"function\",\"function\":{\"name\":\"echo\","
         "\"arguments\":\"{}\"}}]}}]}",
         "[DONE]"});
  };
  ToolRegistry registry;
  Tool echo;
  echo.name = "echo";
  echo.description = "echo";
  echo.parameters = Json::object();
  echo.parameters["type"] = "object";
  echo.parameters["properties"] = Json::object();
  echo.handler = [&handler_calls](const Json&) -> Json {
    ++handler_calls;
    return Json("must not run");
  };
  registry.add(std::move(echo));

  Agent agent = make_agent(http, registry);
  AgentOptions options;
  options.max_steps = 3;
  options.system_prompt = "test";
  // The first three checks are at run start, completion start and completion
  // return. The fourth is the tool-loop boundary; only there does Stop win.
  options.cancel = [&cancel_checks]() { return ++cancel_checks >= 4; };
  AgentRunStats stats;
  assert(!agent.run("stop before tool", options, &stats));
  assert(stats.cancelled);
  assert(handler_calls == 0);
}

// A reintroduced fixed clamp fails here and names the field it cut.
void require_capability(bool condition, const char* field) {
  if (condition) return;
  std::fprintf(stderr,
               "model capability clamp: %s was lowered or dropped\n", field);
  assert(condition);
}

void test_model_capability_forwarding() {
  const auto body_for = [](const ModelConfig& config, HttpRequest* seen) {
    HttpFn http = [seen](const HttpRequest& request) {
      *seen = request;
      HttpResponse response;
      response.status = 200;
      response.body = json_text_reply("ok");
      return response;
    };
    ToolRegistry registry;
    Agent agent = make_agent(config, http, registry);
    AgentOptions options;
    options.max_steps = 1;
    options.system_prompt = "test";
    assert(agent.run("hello", options));
    return Json::parse(seen->body);
  };

  ModelConfig large;
  large.base_url = "https://example.com/v1";
  large.model = "large-model";
  large.max_tokens = 65536;
  large.max_output_tokens = 65536;
  large.context_window = 1048576;
  large.request_timeout_seconds = 3600;
  large.reasoning_effort = "xhigh";
  HttpRequest large_request;
  const Json large_body = body_for(large, &large_request);
  require_capability(large_body["max_tokens"].as_number() == 65536,
                     "max_tokens");
  require_capability(large_body["reasoning_effort"].as_string() == "xhigh",
                     "reasoning_effort");
  require_capability(large_request.timeout_seconds == 3600,
                     "request_timeout_seconds");

  // The same path keeps a small model's own smaller values.
  ModelConfig small = large;
  small.model = "small-model";
  small.max_tokens = 1024;
  small.max_output_tokens = 1024;
  small.context_window = 32768;
  small.request_timeout_seconds = 0;
  small.reasoning_effort = "low";
  HttpRequest small_request;
  const Json small_body = body_for(small, &small_request);
  require_capability(small_body["max_tokens"].as_number() == 1024,
                     "max_tokens");
  require_capability(small_body["reasoning_effort"].as_string() == "low",
                     "reasoning_effort");
  require_capability(small_request.timeout_seconds == 0,
                     "request_timeout_seconds");

  // The resolver itself: a published ceiling caps, the wire invents nothing
  // smaller, and the context budget follows the model window.
  std::string field;
  require_capability(
      effective_max_output_tokens(65536, 0, &field) == 65536 && field.empty(),
      "max_output_tokens");
  require_capability(effective_max_output_tokens(65536, 8192, &field) == 8192 &&
                         field == "max_output_tokens",
                     "max_output_tokens");
  require_capability(effective_context_chars(0, 1048576, 131072) ==
                         static_cast<std::size_t>((1048576 - 131072) * 4),
                     "context_chars");
  require_capability(
      effective_context_chars(500000, 1048576, 131072, &field) == 500000 &&
          field.empty(),
      "context_chars");
  require_capability(effective_context_chars(0, 32768, 4096) ==
                         static_cast<std::size_t>((32768 - 4096) * 4),
                     "context_chars");
  require_capability(effective_request_timeout_seconds(3600, 0) == 3600,
                     "request_timeout_seconds");
  require_capability(effective_max_steps(500, 0) == 500, "max_steps");
  require_capability(effective_tool_output_chars(20000, 1048576, 65536) ==
                         static_cast<std::size_t>((1048576 - 65536) * 4 / 2),
                     "tool_output_bytes");
  require_capability(effective_tool_output_chars(20000, 0, 0) == 20000,
                     "tool_output_bytes");
}

void test_reasoning_effort_forwarding() {
  bool direct_seen = false;
  HttpFn direct_http = [&](const HttpRequest& request) {
    const Json body = Json::parse(request.body);
    assert(body["reasoning_effort"].as_string() == "high");
    direct_seen = true;
    HttpResponse response;
    response.status = 200;
    response.body = json_text_reply("direct ok");
    return response;
  };
  ToolRegistry registry;
  ModelConfig cloud;
  cloud.base_url = "https://example.com/v1";
  cloud.model = "reasoning-test";
  cloud.reasoning_effort = "high";
  Agent direct = make_agent(cloud, direct_http, registry);
  AgentOptions options;
  options.max_steps = 2;
  options.system_prompt = "test";
  assert(direct.run("hello", options));
  assert(direct_seen);

  bool local_seen = false;
  HttpFn local_http = [&](const HttpRequest& request) {
    const Json body = Json::parse(request.body);
    assert(!body.contains("reasoning_effort"));
    local_seen = true;
    HttpResponse response;
    response.status = 200;
    response.body = json_text_reply("local ok");
    return response;
  };
  ModelConfig local = local_config();
  local.reasoning_effort = "high";
  Agent on_device = make_agent(local, local_http, registry);
  assert(on_device.run("hello", options));
  assert(local_seen);
}

void test_json_parser_rejects_non_stream() {
  StreamAccumulator stream;
  std::string error;
  stream.feed("{\"choices\":[]}");
  assert(!stream.finish(&error));
  assert(error.find("not an SSE") != std::string::npos);
}

}  // namespace

int main() {
  test_stream_text();
  test_streamed_tool_calls();
  test_json_fallback();
  test_cancel_during_stream();
  test_cancel_before_tool_handler();
  test_reasoning_effort_forwarding();
  test_model_capability_forwarding();
  test_json_parser_rejects_non_stream();
  std::printf("stream_test: ok\n");
  return 0;
}
