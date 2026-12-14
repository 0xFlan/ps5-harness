#include "ps5h/media_tools.h"

#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "ps5h/json.h"
#include "ps5h/paths.h"
#include "ps5h/policy.h"

namespace ps5h {
namespace {

std::string lower_ascii(std::string value) {
  for (char& c : value) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return value;
}

std::string extension_of(const std::string& path) {
  const std::size_t slash = path.find_last_of("/\\");
  const std::size_t dot = path.find_last_of('.');
  if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
    return std::string();
  }
  return lower_ascii(path.substr(dot + 1));
}

std::string audio_type(const std::string& path) {
  const std::string ext = extension_of(path);
  if (ext == "mp3" || ext == "mpeg") return "audio/mpeg";
  if (ext == "wav") return "audio/wav";
  if (ext == "m4a") return "audio/mp4";
  if (ext == "ogg" || ext == "oga") return "audio/ogg";
  if (ext == "flac") return "audio/flac";
  if (ext == "webm") return "audio/webm";
  return "application/octet-stream";
}

std::string image_type(const std::string& path, const std::string& bytes) {
  if (bytes.size() >= 8 && bytes.compare(0, 8, "\x89PNG\r\n\x1a\n") == 0) {
    return "image/png";
  }
  if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xff &&
      static_cast<unsigned char>(bytes[1]) == 0xd8) {
    return "image/jpeg";
  }
  if (bytes.size() >= 6 && bytes.compare(0, 6, "GIF87a") == 0) return "image/gif";
  if (bytes.size() >= 6 && bytes.compare(0, 6, "GIF89a") == 0) return "image/gif";
  if (bytes.size() >= 12 && bytes.compare(0, 4, "RIFF") == 0 &&
      bytes.compare(8, 4, "WEBP") == 0) {
    return "image/webp";
  }
  const std::string ext = extension_of(path);
  if (ext == "png") return "image/png";
  if (ext == "jpg" || ext == "jpeg") return "image/jpeg";
  if (ext == "gif") return "image/gif";
  if (ext == "webp") return "image/webp";
  return std::string();
}

std::string base64_encode(const std::string& bytes) {
  static constexpr char kAlphabet[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((bytes.size() + 2) / 3 * 4);
  std::size_t i = 0;
  while (i + 2 < bytes.size()) {
    const unsigned int value =
        (static_cast<unsigned char>(bytes[i]) << 16) |
        (static_cast<unsigned char>(bytes[i + 1]) << 8) |
        static_cast<unsigned char>(bytes[i + 2]);
    out.push_back(kAlphabet[(value >> 18) & 0x3f]);
    out.push_back(kAlphabet[(value >> 12) & 0x3f]);
    out.push_back(kAlphabet[(value >> 6) & 0x3f]);
    out.push_back(kAlphabet[value & 0x3f]);
    i += 3;
  }
  if (i < bytes.size()) {
    unsigned int value = static_cast<unsigned char>(bytes[i]) << 16;
    if (i + 1 < bytes.size()) value |= static_cast<unsigned char>(bytes[i + 1]) << 8;
    out.push_back(kAlphabet[(value >> 18) & 0x3f]);
    out.push_back(kAlphabet[(value >> 12) & 0x3f]);
    out.push_back(i + 1 < bytes.size() ? kAlphabet[(value >> 6) & 0x3f] : '=');
    out.push_back('=');
  }
  return out;
}

std::string safe_field(std::string value) {
  for (char& c : value) {
    if (c == '\r' || c == '\n' || c == '"') c = '_';
  }
  return value;
}

bool read_bounded_file(const MediaToolConfig& config, const std::string& path,
                       std::size_t limit, std::string* bytes, std::string* error) {
  const std::string canonical = canonical_path(path);
  if (canonical.empty() || !config.read_guard.allows(canonical)) {
    *error = "file is outside the read roots";
    return false;
  }
  if (looks_secret(canonical)) {
    *error = "secret-looking file names are not allowed";
    return false;
  }
  struct stat info {};
  if (::stat(canonical.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) {
    *error = "file does not exist or is not a regular file";
    return false;
  }
  if (info.st_size <= 0 || static_cast<unsigned long long>(info.st_size) > limit) {
    *error = "file exceeds the size limit";
    return false;
  }
  FILE* file = std::fopen(canonical.c_str(), "rb");
  if (file == nullptr) {
    *error = "cannot open file";
    return false;
  }
  bytes->clear();
  bytes->reserve(static_cast<std::size_t>(info.st_size));
  char buffer[16384];
  std::size_t got = 0;
  while ((got = std::fread(buffer, 1, sizeof buffer, file)) > 0) {
    if (bytes->size() + got > limit) {
      std::fclose(file);
      *error = "file exceeds the size limit";
      return false;
    }
    bytes->append(buffer, got);
  }
  const bool failed = std::ferror(file) != 0;
  std::fclose(file);
  if (failed) {
    *error = "cannot read file";
    return false;
  }
  return true;
}

Json media_error(const std::string& tool, const std::string& message) {
  Json out = Json::object();
  out["ok"] = false;
  out["error"] = tool + ": " + message;
  return out;
}

std::string provider_url(const std::string& base, const std::string& path) {
  std::string url = base;
  while (!url.empty() && url.back() == '/') url.pop_back();
  return url + path;
}

bool authorize(const MediaToolConfig& config, const std::string& url,
               std::string* error, std::string* resolved_ip) {
  if (!config.network_allowed || !config.network_allowed()) {
    *error = "network is disabled by the sandbox";
    return false;
  }
  const UrlPolicy::Decision decision = config.policy.check(url);
  if (!decision.allowed) {
    *error = "blocked by URL policy: " + decision.reason;
    return false;
  }
  *resolved_ip = decision.resolved_ip;
  return true;
}

HttpResponse post_json(const MediaToolConfig& config, const std::string& url,
                       const std::string& body, const std::string& content_type,
                       const std::string& resolved_ip, const std::string& key,
                       std::string* error) {
  if (!config.http) {
    *error = "no HTTP backend available in this build";
    return HttpResponse{};
  }
  HttpRequest request;
  request.method = "POST";
  request.url = url;
  request.body = body;
  request.headers.emplace_back("Content-Type", content_type);
  request.headers.emplace_back("Authorization", "Bearer " + key);
  request.max_body_bytes = config.max_response_bytes;
  request.timeout_seconds = 180;
  request.follow_redirects = false;
  request.resolved_ip = resolved_ip;
  HttpResponse response = config.http(request);
  if (!response.error.empty()) {
    *error = "request failed: " + response.error;
  } else if (response.status < 200 || response.status >= 300) {
    *error = "HTTP " + std::to_string(response.status) + ": " + clip(response.body, 600);
  }
  return response;
}

std::string field_text(const Json& content) {
  if (content.is_string()) return content.as_string();
  if (!content.is_array()) return std::string();
  std::string text;
  for (const Json& part : content.items()) {
    if (part["text"].is_string()) text += part["text"].as_string();
  }
  return text;
}

}  // namespace

void register_media_tools(ToolRegistry& registry, const MediaToolConfig& config) {
  {
    Tool tool;
    tool.name = "media_transcribe";
    tool.description =
        "Transcribe an audio file with an OpenAI-compatible speech endpoint. The "
        "audio must be inside the read roots. Needs network access.";
    tool.parameters = Json::object();
    tool.parameters["type"] = "object";
    Json properties = Json::object();
    properties["path"] = Json::object();
    properties["path"]["type"] = "string";
    properties["path"]["description"] = "Audio file path inside the read roots.";
    properties["language"] = Json::object();
    properties["language"]["type"] = "string";
    properties["language"]["description"] = "Optional ISO-639-1 language hint.";
    properties["prompt"] = Json::object();
    properties["prompt"]["type"] = "string";
    properties["prompt"]["description"] = "Optional short transcription hint.";
    tool.parameters["properties"] = properties;
    tool.parameters["required"] = Json::array();
    tool.parameters["required"].push_back("path");
    tool.parameters["additionalProperties"] = false;
    tool.timeout_ms = 200000;
    tool.handler = [config](const Json& arguments) -> Json {
      const std::string path = arguments["path"].as_string();
      if (path.empty()) return media_error("media_transcribe", "path is required");
      std::string error;
      const std::string url = provider_url(config.base_url, "/audio/transcriptions");
      std::string resolved_ip;
      if (!authorize(config, url, &error, &resolved_ip)) {
        return media_error("media_transcribe", error);
      }
      std::string key;
      if (config.env) key = config.env(config.api_key_env);
      if (key.empty()) {
        return media_error("media_transcribe", "missing credential: environment variable " +
                                                   config.api_key_env + " is unset");
      }
      if (key.find('\r') != std::string::npos || key.find('\n') != std::string::npos) {
        return media_error("media_transcribe", "credential contains an invalid character");
      }
      std::string audio;
      if (!read_bounded_file(config, path, config.max_audio_bytes, &audio, &error)) {
        return media_error("media_transcribe", error);
      }

      std::string boundary = "ps5h-media-" + std::to_string(audio.size());
      while (audio.find(boundary) != std::string::npos) boundary += "x";
      std::string body;
      const auto part = [&body, &boundary](const std::string& name, const std::string& value) {
        body += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"" +
                safe_field(name) + "\"\r\n\r\n" + safe_field(value) + "\r\n";
      };
      part("model", config.transcription_model);
      const std::string language = safe_field(arguments["language"].as_string());
      if (!language.empty()) part("language", language);
      const std::string prompt = safe_field(arguments["prompt"].as_string());
      if (!prompt.empty()) part("prompt", prompt);
      body += "--" + boundary +
              "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"" +
              safe_field(path.substr(path.find_last_of("/\\") == std::string::npos
                                         ? 0
                                         : path.find_last_of("/\\") + 1)) +
              "\"\r\nContent-Type: " + audio_type(path) + "\r\n\r\n";
      body += audio;
      body += "\r\n--" + boundary + "--\r\n";

      HttpResponse response = post_json(config, url, body,
                                        "multipart/form-data; boundary=" + boundary,
                                        resolved_ip, key, &error);
      if (!error.empty()) return media_error("media_transcribe", error);
      Json parsed;
      try {
        parsed = Json::parse(response.body);
      } catch (const JsonError& failure) {
        return media_error("media_transcribe", std::string("provider returned invalid JSON: ") +
                                                   failure.what());
      }
      const std::string text = parsed["text"].as_string();
      if (text.empty()) return media_error("media_transcribe", "provider returned no text");
      Json out = Json::object();
      out["ok"] = true;
      out["text"] = text;
      return out;
    };
    registry.add(std::move(tool));
  }

  {
    Tool tool;
    tool.name = "media_vision";
    tool.description =
        "Describe or answer a question about an image file with an OpenAI-compatible "
        "vision model. The image must be inside the read roots. Needs network access.";
    tool.parameters = Json::object();
    tool.parameters["type"] = "object";
    Json properties = Json::object();
    properties["path"] = Json::object();
    properties["path"]["type"] = "string";
    properties["path"]["description"] = "Image file path inside the read roots.";
    properties["prompt"] = Json::object();
    properties["prompt"]["type"] = "string";
    properties["prompt"]["description"] = "Question or description request.";
    tool.parameters["properties"] = properties;
    tool.parameters["required"] = Json::array();
    tool.parameters["required"].push_back("path");
    tool.parameters["additionalProperties"] = false;
    tool.timeout_ms = 180000;
    tool.handler = [config](const Json& arguments) -> Json {
      const std::string path = arguments["path"].as_string();
      if (path.empty()) return media_error("media_vision", "path is required");
      std::string error;
      const std::string url = provider_url(config.base_url, "/chat/completions");
      std::string resolved_ip;
      if (!authorize(config, url, &error, &resolved_ip)) {
        return media_error("media_vision", error);
      }
      std::string key;
      if (config.env) key = config.env(config.api_key_env);
      if (key.empty()) {
        return media_error("media_vision", "missing credential: environment variable " +
                                               config.api_key_env + " is unset");
      }
      if (key.find('\r') != std::string::npos || key.find('\n') != std::string::npos) {
        return media_error("media_vision", "credential contains an invalid character");
      }
      std::string image;
      if (!read_bounded_file(config, path, config.max_image_bytes, &image, &error)) {
        return media_error("media_vision", error);
      }
      const std::string type = image_type(path, image);
      if (type.empty()) return media_error("media_vision", "unsupported image format");
      const std::string prompt = arguments["prompt"].as_string("Describe the image in detail.");
      Json text_part = Json::object();
      text_part["type"] = "text";
      text_part["text"] = prompt.empty() ? std::string("Describe the image in detail.") : prompt;
      Json image_url = Json::object();
      image_url["url"] = "data:" + type + ";base64," + base64_encode(image);
      Json image_part = Json::object();
      image_part["type"] = "image_url";
      image_part["image_url"] = image_url;
      Json content = Json::array();
      content.push_back(text_part);
      content.push_back(image_part);
      Json message = Json::object();
      message["role"] = "user";
      message["content"] = content;
      Json messages = Json::array();
      messages.push_back(message);
      Json body_value = Json::object();
      body_value["model"] = config.vision_model;
      body_value["messages"] = messages;
      const HttpResponse response =
          post_json(config, url, body_value.dump(), "application/json", resolved_ip, key, &error);
      if (!error.empty()) return media_error("media_vision", error);
      Json parsed;
      try {
        parsed = Json::parse(response.body);
      } catch (const JsonError& failure) {
        return media_error("media_vision", std::string("provider returned invalid JSON: ") +
                                                   failure.what());
      }
      const Json& returned = parsed["choices"][std::size_t{0}]["message"]["content"];
      const std::string text = field_text(returned);
      if (text.empty()) return media_error("media_vision", "provider returned no text");
      Json out = Json::object();
      out["ok"] = true;
      out["text"] = text;
      return out;
    };
    registry.add(std::move(tool));
  }
}

}  // namespace ps5h
