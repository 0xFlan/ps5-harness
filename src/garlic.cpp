#include "ps5h/garlic.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string>

namespace ps5h {
namespace {

constexpr std::size_t kMaxReadBytes = 8u * 1024u * 1024u;
constexpr std::size_t kMaxPatchBytes = 1u * 1024u * 1024u;
constexpr std::size_t kDefaultReadBytes = 4u * 1024u * 1024u;
constexpr std::size_t kDefaultPreviewBytes = 16u * 1024u;

Json failure(const std::string& message) {
  Json out = Json::object();
  out["ok"] = false;
  out["error"] = message;
  return out;
}

std::string join_url(const std::string& base, const std::string& path) {
  if (!base.empty() && base.back() == '/') {
    return base.substr(0, base.size() - 1) + path;
  }
  return base + path;
}

std::size_t clamp_size(double value, std::size_t low, std::size_t high) {
  if (value < static_cast<double>(low)) return low;
  if (value > static_cast<double>(high)) return high;
  return static_cast<std::size_t>(value);
}

Json api_call(const HttpFn& http, const std::string& base, const std::string& path,
              const std::string& method = "GET", const std::string& body = "",
              const std::string& content_type = "") {
  HttpRequest request;
  request.method = method;
  request.url = join_url(base, path);
  request.timeout_seconds = 180;
  if (!body.empty()) request.body = body;
  if (!content_type.empty()) {
    request.headers.push_back({"Content-Type", content_type});
  }
  const HttpResponse response = http(request);
  if (!response.error.empty()) {
    return failure("Garlic SaveMgr is not reachable at " + base + ": " +
                   response.error +
                   ". Start garlic-savemgr.elf on the PS5, then retry.");
  }
  if (!response.ok()) {
    return failure("Garlic SaveMgr returned HTTP " +
                   std::to_string(response.status) + " for " + path + ".");
  }
  try {
    Json parsed = Json::parse(response.body);
    if (!parsed.is_object()) {
      return failure("Garlic SaveMgr returned a non-object JSON response.");
    }
    if (!parsed.contains("ok")) parsed["ok"] = true;
    return parsed;
  } catch (const std::exception&) {
    return failure("Garlic SaveMgr returned invalid JSON.");
  }
}

std::string hex_of(const std::string& bytes) {
  static const char digits[] = "0123456789abcdef";
  std::string out;
  out.reserve(bytes.size() * 2);
  for (unsigned char byte : bytes) {
    out.push_back(digits[byte >> 4]);
    out.push_back(digits[byte & 0x0f]);
  }
  return out;
}

int hex_digit(unsigned char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool bytes_from_hex(const std::string& text, std::string* out,
                    std::string* error) {
  std::string clean;
  for (unsigned char c : text) {
    if (std::isspace(c) != 0) continue;
    clean.push_back(static_cast<char>(c));
  }
  if (clean.size() >= 2 && clean[0] == '0' &&
      (clean[1] == 'x' || clean[1] == 'X')) {
    clean.erase(0, 2);
  }
  if (clean.empty() || clean.size() % 2 != 0) {
    *error = "hex must contain an even number of hexadecimal digits";
    return false;
  }
  out->clear();
  out->reserve(clean.size() / 2);
  for (std::size_t i = 0; i < clean.size(); i += 2) {
    const int high = hex_digit(static_cast<unsigned char>(clean[i]));
    const int low = hex_digit(static_cast<unsigned char>(clean[i + 1]));
    if (high < 0 || low < 0) {
      *error = "hex contains a character that is not 0-9 or a-f";
      return false;
    }
    out->push_back(static_cast<char>((high << 4) | low));
  }
  return true;
}

bool looks_like_text(const std::string& bytes) {
  if (bytes.empty()) return true;
  std::size_t printable = 0;
  for (unsigned char c : bytes) {
    if (c == '\n' || c == '\r' || c == '\t' ||
        (c >= 32 && c <= 126)) {
      ++printable;
    }
  }
  return printable * 20 >= bytes.size() * 19;
}

}  // namespace

void register_garlic_tools(ToolRegistry& registry, HttpFn http,
                           const std::string& base_url) {
  if (!http) return;
  const std::string base = base_url;

  {
    Tool tool;
    tool.name = "save_status";
    tool.description =
        "PS5 only. Report whether Garlic SaveMgr is running at 127.0.0.1:8082 "
        "and whether a save is mounted. SaveMgr keeps the save on this console.";
    tool.parameters = Json::object();
    tool.parameters["type"] = "object";
    tool.parameters["properties"] = Json::object();
    tool.handler = [http, base](const Json&) {
      return api_call(http, base, "/api/status");
    };
    registry.add(std::move(tool));
  }

  {
    Tool tool;
    tool.name = "save_list";
    tool.description =
        "PS5 only. List the saves Garlic SaveMgr found on this console. Each "
        "entry has an index; pass that index to save_mount. Mount one save at a "
        "time.";
    tool.parameters = Json::object();
    tool.parameters["type"] = "object";
    tool.parameters["properties"] = Json::object();
    tool.handler = [http, base](const Json&) {
      return api_call(http, base, "/api/saves");
    };
    registry.add(std::move(tool));
  }

  {
    Tool tool;
    tool.name = "save_mount";
    tool.description =
        "PS5 only. Mount one save by its index from save_list. SaveMgr copies "
        "and decrypts it; the files stay until save_unmount. This changes console "
        "state and is hidden in plan mode.";
    Json properties = Json::object();
    properties["idx"] = Json::object();
    properties["idx"]["type"] = "integer";
    properties["idx"]["description"] =
        "Index from save_list. The list can change, so list again if a mount fails.";
    tool.parameters = Json::object();
    tool.parameters["type"] = "object";
    tool.parameters["properties"] = properties;
    tool.parameters["required"] = Json::array();
    tool.parameters["required"].push_back("idx");
    tool.handler = [http, base](const Json& arguments) {
      const double raw = arguments["idx"].as_number(-1);
      if (raw < 0 || raw != static_cast<double>(static_cast<long long>(raw))) {
        return failure("idx must be a non-negative integer from save_list");
      }
      Json out = api_call(http, base,
                          "/api/mount?idx=" +
                              std::to_string(static_cast<long long>(raw)));
      if (out["ok"].as_bool(false)) {
        out["note"] =
            "Save is mounted decrypted. Use save_files and save_read, then "
            "save_unmount to seal it.";
      }
      return out;
    };
    tool.timeout_ms = 180000;
    registry.add(std::move(tool));
  }

  {
    Tool tool;
    tool.name = "save_files";
    tool.description =
        "PS5 only. List the files in the mounted save, with their sizes and "
        "directory flags. Use a name from this list with save_read or save_patch.";
    tool.parameters = Json::object();
    tool.parameters["type"] = "object";
    tool.parameters["properties"] = Json::object();
    tool.handler = [http, base](const Json&) {
      return api_call(http, base, "/api/files");
    };
    registry.add(std::move(tool));
  }

  {
    Tool tool;
    tool.name = "save_read";
    tool.description =
        "PS5 only. Read a file from the mounted save. Returns its size, a hex "
        "dump of the first preview_bytes and text when the bytes look like text. "
        "Use save_patch at an offset to change a value. A large file is refused; "
        "raise max_bytes up to 8 MiB.";
    Json properties = Json::object();
    properties["name"] = Json::object();
    properties["name"]["type"] = "string";
    properties["name"]["description"] =
        "File name from save_files, relative to the mounted save.";
    properties["max_bytes"] = Json::object();
    properties["max_bytes"]["type"] = "integer";
    properties["max_bytes"]["description"] =
        "Maximum file size to download (1024..8388608, default 4194304).";
    properties["preview_bytes"] = Json::object();
    properties["preview_bytes"]["type"] = "integer";
    properties["preview_bytes"]["description"] =
        "Bytes shown in hex and text (1..1048576, default 16384).";
    tool.parameters = Json::object();
    tool.parameters["type"] = "object";
    tool.parameters["properties"] = properties;
    tool.parameters["required"] = Json::array();
    tool.parameters["required"].push_back("name");
    tool.handler = [http, base](const Json& arguments) {
      const std::string name = arguments["name"].as_string();
      if (name.empty()) return failure("name is required");
      const std::size_t max_bytes = clamp_size(
          arguments["max_bytes"].as_number(static_cast<double>(kDefaultReadBytes)),
          1024, kMaxReadBytes);
      const std::size_t preview = clamp_size(
          arguments["preview_bytes"].as_number(
              static_cast<double>(kDefaultPreviewBytes)),
          1, std::min(max_bytes, kMaxPatchBytes));

      HttpRequest request;
      request.url = join_url(base, "/api/download_file?name=" + url_encode(name));
      request.max_body_bytes = max_bytes;
      request.timeout_seconds = 180;
      const HttpResponse response = http(request);
      if (!response.error.empty()) {
        if (response.error.find("response exceeds") != std::string::npos) {
          return failure("The save file is larger than " +
                         std::to_string(max_bytes) +
                         " bytes. Raise max_bytes up to 8388608, or use Garlic's "
                         "web page for this file.");
        }
        return failure("Garlic SaveMgr is not reachable at " + base + ": " +
                       response.error +
                       ". Start garlic-savemgr.elf on the PS5, then retry.");
      }
      if (!response.ok()) {
        return failure("Garlic SaveMgr returned HTTP " +
                       std::to_string(response.status) + " for " + name + ".");
      }

      const std::string& body = response.body;
      const std::size_t shown = std::min(body.size(), preview);
      Json out = Json::object();
      out["ok"] = true;
      out["name"] = name;
      out["size"] = static_cast<long long>(body.size());
      out["hex"] = hex_of(body.substr(0, shown));
      out["text"] = looks_like_text(body.substr(0, shown))
                        ? body.substr(0, shown)
                        : std::string();
      out["truncated"] = shown < body.size();
      out["note"] =
          "The save is still mounted. Patch with save_patch, then save_unmount "
          "to seal it. Keep an untouched backup before any write.";
      return out;
    };
    tool.timeout_ms = 180000;
    registry.add(std::move(tool));
  }

  {
    Tool tool;
    tool.name = "save_patch";
    tool.description =
        "PS5 only. Write hex bytes at an offset in a mounted save file. Requires "
        "confirm=true. Back up the save first. After the patch, call save_unmount "
        "to re-encrypt and commit the save. Hidden in plan mode.";
    Json properties = Json::object();
    properties["name"] = Json::object();
    properties["name"]["type"] = "string";
    properties["name"]["description"] = "File name from save_files.";
    properties["offset"] = Json::object();
    properties["offset"]["type"] = "integer";
    properties["offset"]["description"] = "Byte offset to write at, from 0.";
    properties["hex"] = Json::object();
    properties["hex"]["type"] = "string";
    properties["hex"]["description"] =
        "Bytes to write, as hex pairs. Spaces and a 0x prefix are allowed.";
    properties["confirm"] = Json::object();
    properties["confirm"]["type"] = "boolean";
    properties["confirm"]["description"] =
        "Must be true. Set it only after you have an untouched backup.";
    tool.parameters = Json::object();
    tool.parameters["type"] = "object";
    tool.parameters["properties"] = properties;
    tool.parameters["required"] = Json::array();
    for (const char* key : {"name", "offset", "hex", "confirm"}) {
      tool.parameters["required"].push_back(key);
    }
    tool.handler = [http, base](const Json& arguments) {
      const std::string name = arguments["name"].as_string();
      if (name.empty()) return failure("name is required");
      if (!arguments["confirm"].as_bool(false)) {
        return failure(
            "confirm must be true. Save an untouched backup first, then call "
            "save_patch again.");
      }
      const double offset = arguments["offset"].as_number(-1);
      if (offset < 0 || offset > 4294967296.0 ||
          offset != static_cast<double>(static_cast<long long>(offset))) {
        return failure("offset must be a whole byte offset from 0");
      }
      std::string bytes;
      std::string error;
      if (!bytes_from_hex(arguments["hex"].as_string(), &bytes, &error)) {
        return failure(error);
      }
      if (bytes.empty()) return failure("hex must contain at least one byte");
      if (bytes.size() > kMaxPatchBytes) {
        return failure("a single patch is limited to 1048576 bytes");
      }
      const std::string path =
          "/api/patch_file?name=" + url_encode(name) + "&offset=" +
          std::to_string(static_cast<long long>(offset)) + "&length=" +
          std::to_string(bytes.size());
      Json out = api_call(http, base, path, "POST", bytes,
                          "application/octet-stream");
      if (out["ok"].as_bool(false)) {
        out["note"] =
            "Bytes written to the mounted save. Call save_unmount to seal the "
            "save; until then the console copy is unchanged.";
      }
      return out;
    };
    tool.timeout_ms = 180000;
    registry.add(std::move(tool));
  }

  {
    Tool tool;
    tool.name = "save_unmount";
    tool.description =
        "PS5 only. Unmount the save and re-encrypt it. Run this after a patch. "
        "Hidden in plan mode.";
    tool.parameters = Json::object();
    tool.parameters["type"] = "object";
    tool.parameters["properties"] = Json::object();
    tool.handler = [http, base](const Json&) {
      Json out = api_call(http, base, "/api/unmount");
      if (out["ok"].as_bool(false)) {
        out["note"] = "Save unmounted and sealed by SaveMgr.";
      }
      return out;
    };
    tool.timeout_ms = 180000;
    registry.add(std::move(tool));
  }
}

}  // namespace ps5h
