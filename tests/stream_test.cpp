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

Agent make_agent(HttpFn http, ToolRegistry& registry) {
  return Agent(local_config(), std::move(http), registry,
               [](const std::string&) { return std::string(); },
               [](const std::string&) {}, [](const std::string&) {},
               UrlPolicy{}, SecretSet{});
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
  test_json_parser_rejects_non_stream();
  std::printf("stream_test: ok\n");
  return 0;
}
