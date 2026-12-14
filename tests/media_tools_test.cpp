#include <sys/stat.h>
#include <unistd.h>

#include <cassert>
#include <cstdio>
#include <string>

#include "ps5h/core.h"
#include "ps5h/json.h"
#include "ps5h/media_tools.h"
#include "ps5h/paths.h"
#include "ps5h/policy.h"

using namespace ps5h;

namespace {

std::string make_temp_dir() {
  char pattern[] = "/tmp/ps5h-media-XXXXXX";
  char* made = ::mkdtemp(pattern);
  assert(made != nullptr);
  return std::string(made);
}

void write_bytes(const std::string& path, const std::string& bytes) {
  FILE* file = std::fopen(path.c_str(), "wb");
  assert(file != nullptr);
  assert(std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size());
  std::fclose(file);
}

Json call(const ToolRegistry& registry, const std::string& name,
          const Json& arguments) {
  const Tool* tool = registry.find(name);
  assert(tool != nullptr);
  return tool->handler(arguments);
}

std::string text_of(const Json& value) {
  return value.is_string() ? value.as_string() : value.dump();
}

}  // namespace

int main() {
  const std::string root = make_temp_dir();
  std::string guard_error;
  PathGuard guard = PathGuard::from_roots({root}, &guard_error);
  assert(!guard.empty());

  const std::string audio = root + "/clip.wav";
  const std::string image = root + "/cat.png";
  write_bytes(audio, "RIFFTESTAUDIO");
  write_bytes(image, std::string("\x89PNG\r\n\x1a\n", 8) + "IMAGEDATA");

  int requests = 0;
  HttpRequest captured;
  HttpFn http = [&](const HttpRequest& request) {
    ++requests;
    captured = request;
    HttpResponse response;
    response.status = 200;
    if (request.url.find("transcriptions") != std::string::npos) {
      response.body = "{\"text\":\"hello from audio\"}";
    } else {
      response.body = "{\"choices\":[{\"message\":{\"content\":\"a cat on a mat\"}}]}";
    }
    return response;
  };

  UrlPolicy loopback;
  loopback.https_only = false;
  loopback.deny_private_ranges = false;

  MediaToolConfig config;
  config.http = http;
  config.env = [](const std::string& name) {
    return name == "TEST_MEDIA_KEY" ? std::string("secret-key") : std::string();
  };
  config.policy = loopback;
  config.read_guard = guard;
  config.network_allowed = [] { return true; };
  config.base_url = "http://127.0.0.1:1/v1";
  config.api_key_env = "TEST_MEDIA_KEY";
  config.max_audio_bytes = 100;
  config.max_image_bytes = 100;

  ToolRegistry registry;
  register_media_tools(registry, config);
  assert(registry.tools().size() == 2);

  Json audio_args = Json::object();
  audio_args["path"] = audio;
  audio_args["language"] = "en";
  const Json transcribed = call(registry, "media_transcribe", audio_args);
  assert(transcribed["ok"].as_bool(false));
  assert(transcribed["text"].as_string() == "hello from audio");
  assert(requests == 1);
  assert(captured.url == "http://127.0.0.1:1/v1/audio/transcriptions");
  bool saw_auth = false;
  for (const auto& header : captured.headers) {
    if (header.first == "Authorization" && header.second == "Bearer secret-key") {
      saw_auth = true;
    }
  }
  assert(saw_auth);
  assert(captured.body.find("multipart/form-data") == std::string::npos);
  assert(captured.body.find("name=\"model\"") != std::string::npos);
  assert(captured.body.find("whisper-1") != std::string::npos);
  assert(captured.body.find("name=\"file\"; filename=\"clip.wav\"") != std::string::npos);
  assert(captured.body.find("RIFFTESTAUDIO") != std::string::npos);

  Json image_args = Json::object();
  image_args["path"] = image;
  image_args["prompt"] = "What is in this image?";
  const Json described = call(registry, "media_vision", image_args);
  assert(described["ok"].as_bool(false));
  assert(described["text"].as_string() == "a cat on a mat");
  assert(requests == 2);
  assert(captured.url == "http://127.0.0.1:1/v1/chat/completions");
  const Json body = Json::parse(captured.body);
  assert(body["messages"][0]["content"][0]["text"].as_string() ==
         "What is in this image?");
  assert(body["messages"][0]["content"][1]["image_url"]["url"].as_string().rfind(
             "data:image/png;base64,", 0) == 0);

  bool network = false;
  MediaToolConfig closed = config;
  closed.network_allowed = [&network] { return network; };
  ToolRegistry closed_registry;
  register_media_tools(closed_registry, closed);
  const int before = requests;
  const Json denied = call(closed_registry, "media_transcribe", audio_args);
  assert(!denied["ok"].as_bool(true));
  assert(text_of(denied).find("network is disabled") != std::string::npos);
  assert(requests == before);

  MediaToolConfig no_key = config;
  no_key.env = [](const std::string&) { return std::string(); };
  ToolRegistry no_key_registry;
  register_media_tools(no_key_registry, no_key);
  const Json missing_key = call(no_key_registry, "media_vision", image_args);
  assert(!missing_key["ok"].as_bool(true));
  assert(text_of(missing_key).find("missing credential") != std::string::npos);

  MediaToolConfig tiny = config;
  tiny.max_audio_bytes = 4;
  ToolRegistry tiny_registry;
  register_media_tools(tiny_registry, tiny);
  const Json too_big = call(tiny_registry, "media_transcribe", audio_args);
  assert(!too_big["ok"].as_bool(true));
  assert(text_of(too_big).find("size limit") != std::string::npos);

  const std::string outside = make_temp_dir() + "/outside.wav";
  write_bytes(outside, "RIFFOUTSIDE");
  Json outside_args = Json::object();
  outside_args["path"] = outside;
  const Json refused = call(registry, "media_transcribe", outside_args);
  assert(!refused["ok"].as_bool(true));
  assert(text_of(refused).find("outside the read roots") != std::string::npos);

  const std::string not_image = root + "/notes.txt";
  write_bytes(not_image, "plain text");
  Json bad_image = Json::object();
  bad_image["path"] = not_image;
  const Json unsupported = call(registry, "media_vision", bad_image);
  assert(!unsupported["ok"].as_bool(true));
  assert(text_of(unsupported).find("unsupported image format") != std::string::npos);

  std::printf("media_tools_test: ok (%zu tools)\n", registry.tools().size());
  return 0;
}
