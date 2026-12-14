// The PS5 save tools talk to Garlic SaveMgr over loopback. These tests use a
// fake HTTP function so they run on every host and pin the wire contract.
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

#include "ps5h/core.h"
#include "ps5h/garlic.h"

using namespace ps5h;

namespace {

struct Call {
  std::string method;
  std::string url;
  std::string body;
};

HttpFn make_fake(std::vector<Call>* calls, bool* bad_status, bool* offline) {
  return [calls, bad_status, offline](const HttpRequest& request) -> HttpResponse {
    calls->push_back(Call{request.method, request.url, request.body});
    HttpResponse response;
    if (*offline) {
      response.error = "connection refused";
      return response;
    }
    if (*bad_status) {
      response.status = 503;
      response.body = "busy";
      return response;
    }
    response.status = 200;
    if (request.url.find("/api/status") != std::string::npos) {
      response.body = "{\"mounted\":false}";
    } else if (request.url.find("/api/saves") != std::string::npos) {
      response.body =
          "{\"saves\":[{\"title_id\":\"PPSA00001\",\"save_name\":\"slot1\"}]}";
    } else if (request.url.find("/api/mount") != std::string::npos) {
      response.body =
          "{\"title_id\":\"PPSA00001\",\"files\":[{\"name\":\"data.bin\","
          "\"dir\":false,\"size\":5}]}";
    } else if (request.url.find("/api/files") != std::string::npos) {
      response.body =
          "{\"files\":[{\"name\":\"data.bin\",\"dir\":false,\"size\":5}]}";
    } else if (request.url.find("/api/download_file") != std::string::npos) {
      response.body = "hello";
    } else if (request.url.find("/api/patch_file") != std::string::npos) {
      response.body = "{\"ok\":true,\"written\":2}";
    } else if (request.url.find("/api/unmount") != std::string::npos) {
      response.body = "{\"ok\":true}";
    } else {
      response.status = 404;
      response.body = "not found";
    }
    return response;
  };
}

Json object_with(const char* key, const Json& value) {
  Json out = Json::object();
  out[key] = value;
  return out;
}

}  // namespace

int main() {
  std::vector<Call> calls;
  bool bad_status = false;
  bool offline = false;
  ToolRegistry registry;
  register_garlic_tools(registry, make_fake(&calls, &bad_status, &offline));

  for (const char* name : {"save_status", "save_list", "save_mount", "save_files",
                           "save_read", "save_patch", "save_unmount"}) {
    assert(registry.has(name));
  }

  // Status and list are plain reads from the local manager.
  Json out = registry.find("save_status")->handler(Json::object());
  assert(out["ok"].as_bool(false));
  assert(!out["mounted"].as_bool(true));
  assert(calls.back().method == "GET");
  assert(calls.back().url == "http://127.0.0.1:8082/api/status");

  out = registry.find("save_list")->handler(Json::object());
  assert(out["ok"].as_bool(false));
  assert(out["saves"].size() == 1);
  assert(out["saves"][0]["title_id"].as_string() == "PPSA00001");

  // Mount takes the index from save_list.
  out = registry.find("save_mount")->handler(object_with("idx", Json(2)));
  assert(out["ok"].as_bool(false));
  assert(calls.back().url == "http://127.0.0.1:8082/api/mount?idx=2");
  assert(out["files"].size() == 1);
  assert(out["note"].as_string().find("save_unmount") != std::string::npos);

  out = registry.find("save_mount")->handler(object_with("idx", Json(-1)));
  assert(!out["ok"].as_bool(true));

  out = registry.find("save_files")->handler(Json::object());
  assert(out["ok"].as_bool(false));
  assert(out["files"][0]["name"].as_string() == "data.bin");

  // Read returns the raw bytes as hex plus a text copy.
  Json read_args = object_with("name", Json("data/file.bin"));
  out = registry.find("save_read")->handler(read_args);
  assert(out["ok"].as_bool(false));
  assert(out["size"].as_number() == 5);
  assert(out["hex"].as_string() == "68656c6c6f");
  assert(out["text"].as_string() == "hello");
  assert(calls.back().url.find("name=data%2Ffile.bin") != std::string::npos);

  // A patch without confirm does not reach the manager.
  const std::size_t before = calls.size();
  Json patch = object_with("name", Json("data/file.bin"));
  patch["offset"] = 16;
  patch["hex"] = "01 02";
  patch["confirm"] = false;
  out = registry.find("save_patch")->handler(patch);
  assert(!out["ok"].as_bool(true));
  assert(calls.size() == before);

  patch["confirm"] = true;
  out = registry.find("save_patch")->handler(patch);
  assert(out["ok"].as_bool(false));
  assert(calls.back().method == "POST");
  assert(calls.back().url.find("name=data%2Ffile.bin") != std::string::npos);
  assert(calls.back().url.find("offset=16") != std::string::npos);
  assert(calls.back().url.find("length=2") != std::string::npos);
  assert(calls.back().body.size() == 2);
  assert(calls.back().body[0] == 0x01);
  assert(calls.back().body[1] == 0x02);

  patch["hex"] = "zz";
  out = registry.find("save_patch")->handler(patch);
  assert(!out["ok"].as_bool(true));

  patch["hex"] = "01";
  patch["offset"] = 16.5;
  out = registry.find("save_patch")->handler(patch);
  assert(!out["ok"].as_bool(true));
  assert(out["error"].as_string().find("whole byte offset") !=
         std::string::npos);

  out = registry.find("save_unmount")->handler(Json::object());
  assert(out["ok"].as_bool(false));
  assert(calls.back().url == "http://127.0.0.1:8082/api/unmount");

  // A failed request reports the manager status, not a false success.
  bad_status = true;
  out = registry.find("save_status")->handler(Json::object());
  assert(!out["ok"].as_bool(true));
  assert(out["error"].as_string().find("503") != std::string::npos);
  bad_status = false;

  offline = true;
  out = registry.find("save_list")->handler(Json::object());
  assert(!out["ok"].as_bool(true));
  assert(out["error"].as_string().find("not reachable") != std::string::npos);
  offline = false;

  // Plan mode keeps reads and removes every write step.
  assert(is_mutating_tool("save_mount"));
  assert(is_mutating_tool("save_patch"));
  assert(is_mutating_tool("save_unmount"));
  assert(!is_mutating_tool("save_status"));
  assert(!is_mutating_tool("save_list"));
  assert(!is_mutating_tool("save_files"));
  assert(!is_mutating_tool("save_read"));
  const ToolRegistry read_only = read_only_tools(registry);
  assert(read_only.has("save_status"));
  assert(read_only.has("save_list"));
  assert(read_only.has("save_files"));
  assert(read_only.has("save_read"));
  assert(!read_only.has("save_mount"));
  assert(!read_only.has("save_patch"));
  assert(!read_only.has("save_unmount"));

  std::printf("garlic_test: ok\n");
  return 0;
}
