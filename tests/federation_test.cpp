// The LAN session mesh: origin rules, the peer table, remote calls and the
// three tools. Every HTTP exchange goes through a stub, so the test asserts the
// exact requests a real peer would receive.

#include <cassert>
#include <cstdio>
#include <mutex>
#include <string>

#include "ps5h/federation.h"
#include "ps5h/json.h"

using namespace ps5h;

namespace {

struct Stub {
  std::mutex mutex;
  std::string url;
  std::string method;
  std::string auth;
  std::string body;
  std::string reply = "{}";
  std::string error;
  long status = 200;
  int calls = 0;

  HttpFn fn() {
    return [this](const HttpRequest& request) -> HttpResponse {
      std::lock_guard<std::mutex> lock(mutex);
      ++calls;
      url = request.url;
      method = request.method;
      body = request.body;
      auth.clear();
      for (const auto& header : request.headers) {
        if (header.first == "Authorization") auth = header.second;
      }
      HttpResponse response;
      response.status = status;
      response.body = reply;
      response.error = error;
      return response;
    };
  }
};

PeerNode self() {
  PeerNode node;
  node.name = "livingroom-ps5";
  node.platform = "ps5";
  node.build = "build-1";
  node.model = "qwen3.5-0.8b";
  node.role = "session";
  return node;
}

PeerLink link() {
  PeerLink value;
  value.name = "mac";
  value.origin = "http://192.168.4.26:8787";
  value.token = "fedcba9876543210";
  return value;
}

}  // namespace

int main() {
  std::string reason;
  assert(valid_peer_origin("http://192.168.4.26:8787", &reason));
  assert(valid_peer_origin("http://127.0.0.1:8787", &reason));
  assert(valid_peer_origin("http://localhost:8787", &reason));
  assert(valid_peer_origin("https://harness.example.net", &reason));
  assert(valid_peer_origin("https://192.168.4.26:8787", &reason));
  assert(!valid_peer_origin("http://example.com:8787", &reason));
  assert(!valid_peer_origin("http://192.168.4.26", &reason));
  assert(!valid_peer_origin("http://192.168.4.26:8787/admin", &reason));
  assert(!valid_peer_origin("http://192.168.4.26:8787/?x=1", &reason));
  assert(!valid_peer_origin("http://user:pw@192.168.4.26:8787", &reason));
  assert(!valid_peer_origin("ftp://192.168.4.26:8787", &reason));
  assert(!valid_peer_origin("", &reason));
  assert(!valid_peer_origin("http://192.168.4.26:0", &reason));

  assert(valid_peer_name("livingroom-ps5"));
  assert(valid_peer_name("mac.studio_2"));
  assert(!valid_peer_name(""));
  assert(!valid_peer_name("bad name"));
  assert(!valid_peer_name("slash/name"));
  assert(!valid_peer_name(std::string(41, 'a')));

  Stub stub;
  auto mesh = std::make_shared<PeerMesh>(
      stub.fn(), "0123456789abcdef", self());

  std::string error;
  assert(mesh->add_link(link(), &error));
  assert(mesh->add_link(link(), &error));  // same name updates in place
  assert(mesh->link_count() == 1);
  assert(!mesh->add_link(PeerLink{"bad name", link().origin, link().token},
                         &error));
  assert(!mesh->add_link(PeerLink{"short", link().origin, "short"}, &error));
  assert(!mesh->add_link(
      PeerLink{"path", "http://192.168.4.26:8787/x", link().token}, &error));

  PeerLink trailing = link();
  trailing.name = "trailing";
  trailing.origin = "http://192.168.4.26:8787/";
  assert(mesh->add_link(trailing, &error));
  assert(mesh->link("trailing").origin == "http://192.168.4.26:8787");

  stub.reply =
      "{\"ok\":true,\"service\":\"ps5-harness\",\"protocol\":2,"
      "\"node\":\"mac\",\"platform\":\"macos\",\"build\":\"build-2\","
      "\"model\":\"gpt-4o-mini\",\"busy\":false,"
      "\"compute\":true,\"compute_model\":\"qwen3.5-0.8b\"}";
  const Json info = mesh->node_info("mac", &error);
  assert(error.empty());
  assert(info["platform"].as_string() == "macos");
  assert(stub.url == "http://192.168.4.26:8787/api/node");
  assert(stub.method == "GET");
  assert(stub.auth == "Bearer fedcba9876543210");

  Json peers = mesh->peers_json();
  assert(peers["ok"].as_bool());
  assert(peers["self"]["name"].as_string() == "livingroom-ps5");
  assert(peers["self"]["platform"].as_string() == "ps5");
  assert(peers["count"].as_number() == 2);
  assert(peers["peers"].is_array());
  bool saw_mac = false;
  for (const Json& item : peers["peers"].items()) {
    if (item["name"].as_string() != "mac") continue;
    saw_mac = true;
    assert(item["reachable"].as_bool());
    assert(item["platform"].as_string() == "macos");
    assert(item["model"].as_string() == "gpt-4o-mini");
    assert(item["compute"].as_bool());
    assert(item["compute_model"].as_string() == "qwen3.5-0.8b");
  }
  assert(saw_mac);
  assert(peers.dump().find("fedcba9876543210") == std::string::npos);

  stub.status = 401;
  const Json denied = mesh->node_info("mac", &error);
  assert(denied.is_null());
  assert(error == "peer rejected the token");

  stub.status = 200;
  stub.error.clear();
  stub.reply =
      "{\"ok\":true,\"answer\":\"11\",\"usage\":{\"total_tokens\":57,"
      "\"steps\":2},\"steps\":2}";
  PeerAsk ask = mesh->ask("mac", "count the files under /data", 90);
  assert(ask.ok);
  assert(ask.answer == "11");
  assert(ask.steps == 2);
  assert(stub.method == "POST");
  assert(stub.url == "http://192.168.4.26:8787/api/peer/ask");
  assert(stub.auth == "Bearer fedcba9876543210");
  const Json sent = Json::parse(stub.body);
  assert(sent["task"].as_string() == "count the files under /data");
  assert(sent["timeout_seconds"].as_number() == 90);

  stub.status = 409;
  ask = mesh->ask("mac", "count again", 90);
  assert(!ask.ok);
  assert(ask.error.find("busy") != std::string::npos);

  stub.status = 200;
  stub.error = "connect timeout";
  ask = mesh->ask("mac", "count once more", 90);
  assert(!ask.ok);
  assert(ask.error.find("connect timeout") != std::string::npos);
  stub.error.clear();

  ask = mesh->ask("missing", "anything", 5);
  assert(!ask.ok);
  assert(ask.error.find("unknown peer") != std::string::npos);
  ask = mesh->ask("mac", std::string(PeerMesh::kMaxTaskChars + 1, 'x'), 5);
  assert(!ask.ok);
  assert(ask.error.find("16000") != std::string::npos);

  int status = 200;
  const Json none = mesh->local_ask("hello", &status);
  assert(!none["ok"].as_bool(false));
  assert(status == 503);
  mesh->set_local_ask([](const std::string& task, int* code) -> Json {
    *code = 200;
    Json out = Json::object();
    out["ok"] = true;
    out["answer"] = task;
    return out;
  });
  const Json local = mesh->local_ask("peer round trip", &status);
  assert(status == 200);
  assert(local["answer"].as_string() == "peer round trip");
  assert(mesh->peers_json()["turns"].as_bool());
  mesh->set_local_ask(nullptr);

  ToolRegistry registry;
  register_peer_tools(registry, mesh);
  assert(registry.has("peer_list"));
  assert(registry.has("peer_ask"));
  assert(registry.has("peer_discover"));
  assert(registry.find("peer_ask")->timeout_ms >= 600000);

  stub.reply =
      "{\"ok\":true,\"answer\":\"done\",\"usage\":{\"total_tokens\":9,"
      "\"steps\":1},\"steps\":1}";
  Json arguments = Json::object();
  arguments["peer"] = "mac";
  arguments["task"] = "say done";
  const Json answer = registry.find("peer_ask")->handler(arguments);
  assert(answer["ok"].as_bool(false));
  assert(answer["answer"].as_string() == "done");
  assert(answer["peer"].as_string() == "mac");

  Json list_arguments = Json::object();
  const Json listed = registry.find("peer_list")->handler(list_arguments);
  assert(listed["ok"].as_bool());
  assert(listed["count"].as_number() == 2);

  assert(mesh->remove_link("mac"));
  assert(!mesh->remove_link("mac"));
  assert(mesh->link_count() == 1);
  assert(mesh->remove_link("trailing"));
  assert(mesh->link_count() == 0);

  // A 20+ machine mixed LAN needs more than a handful of peer entries. The mesh
  // holds 64 links, refuses the 65th by name, and probes them with a bounded
  // worker pool rather than one thread per link.
  for (int index = 0; index < static_cast<int>(PeerMesh::kMaxLinks); ++index) {
    std::string name = "peer-" + std::to_string(index);
    PeerLink many = link();
    many.name = name;
    std::string many_error;
    if (!mesh->add_link(many, &many_error)) {
      std::printf("link %d failed: %s\n", index, many_error.c_str());
      assert(false);
    }
  }
  assert(mesh->link_count() == PeerMesh::kMaxLinks);
  PeerLink extra = link();
  extra.name = "peer-over-limit";
  assert(!mesh->add_link(extra, &error));
  assert(error.find("64") != std::string::npos);
  Json many_json = mesh->peers_json();
  assert(many_json["count"].as_number() == 64);
  assert(many_json["limit"].as_number() == 64);
  assert(many_json["peers"].size() == 64);

  stub.reply =
      "{\"ok\":true,\"service\":\"ps5-harness\",\"protocol\":2,"
      "\"node\":\"mac\",\"platform\":\"macos\",\"build\":\"build-2\","
      "\"model\":\"gpt-4o-mini\",\"busy\":false,"
      "\"compute\":true,\"compute_model\":\"qwen3.5-0.8b\"}";
  const std::vector<PeerCompute> pool = mesh->compute_candidates(nullptr);
  assert(pool.size() == 64);
  assert(pool[0].model == "qwen3.5-0.8b");
  assert(!pool[0].link.token.empty());
  stub.reply =
      "{\"ok\":true,\"service\":\"ps5-harness\",\"protocol\":2,"
      "\"node\":\"mac\",\"platform\":\"macos\",\"build\":\"build-2\","
      "\"model\":\"gpt-4o-mini\",\"busy\":false,"
      "\"compute\":false,\"compute_model\":\"\"}";
  assert(mesh->compute_candidates(nullptr).empty());

  std::printf("federation_test: ok\n");
  return 0;
}
