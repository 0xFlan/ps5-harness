#include "ps5h/web_tools.h"

#include <algorithm>
#include <cctype>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "ps5h/json.h"
#include "ps5h/policy.h"

namespace ps5h {
namespace {

constexpr std::size_t kMaxQuery = 500;
constexpr std::size_t kMaxSearchResults = 20;
constexpr std::size_t kMaxPageText = 400000;
constexpr std::size_t kMaxLinks = 200;

struct Link {
  std::string text;
  std::string url;
};

struct SearchHit {
  std::string title;
  std::string url;
  std::string snippet;
};

struct PageCache {
  std::mutex mutex;
  bool have_page = false;
  std::string url;
  std::string title;
  std::string text;
  std::vector<Link> links;
};

std::string lower_ascii(std::string value) {
  for (char& c : value) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return value;
}

std::string trim_copy(const std::string& value) {
  std::size_t begin = 0;
  while (begin < value.size() &&
         std::isspace(static_cast<unsigned char>(value[begin])) != 0) {
    ++begin;
  }
  std::size_t end = value.size();
  while (end > begin &&
         std::isspace(static_cast<unsigned char>(value[end - 1])) != 0) {
    --end;
  }
  return value.substr(begin, end - begin);
}

std::size_t find_ci(const std::string& text, const std::string& needle,
                    std::size_t from = 0) {
  if (needle.empty() || from >= text.size()) return std::string::npos;
  const auto start = text.begin() + static_cast<std::ptrdiff_t>(from);
  const auto found = std::search(
      start, text.end(), needle.begin(), needle.end(),
      [](char left, char right) {
        return std::tolower(static_cast<unsigned char>(left)) ==
               std::tolower(static_cast<unsigned char>(right));
      });
  if (found == text.end()) return std::string::npos;
  return static_cast<std::size_t>(found - text.begin());
}

std::string tag_name(const std::string& tag) {
  std::size_t begin = 0;
  while (begin < tag.size() &&
         (tag[begin] == '<' || std::isspace(static_cast<unsigned char>(tag[begin])) != 0)) {
    ++begin;
  }
  std::size_t end = begin;
  while (end < tag.size() &&
         std::isalnum(static_cast<unsigned char>(tag[end])) != 0) {
    ++end;
  }
  return lower_ascii(tag.substr(begin, end - begin));
}

std::string attribute(const std::string& tag, const std::string& name) {
  const std::string lowered = lower_ascii(tag);
  const std::string wanted = lower_ascii(name);
  std::size_t position = 0;
  while ((position = lowered.find(wanted, position)) != std::string::npos) {
    const bool boundary_before =
        position == 0 ||
        std::isspace(static_cast<unsigned char>(tag[position - 1])) != 0;
    const std::size_t after = position + wanted.size();
    bool boundary_after = after >= tag.size();
    if (!boundary_after) {
      const char c = tag[after];
      boundary_after = c == '=' || std::isspace(static_cast<unsigned char>(c)) != 0 ||
                       c == '/' || c == '>';
    }
    if (!boundary_before || !boundary_after) {
      position = after;
      continue;
    }
    std::size_t cursor = after;
    while (cursor < tag.size() &&
           std::isspace(static_cast<unsigned char>(tag[cursor])) != 0) {
      ++cursor;
    }
    if (cursor >= tag.size() || tag[cursor] != '=') {
      position = after;
      continue;
    }
    ++cursor;
    while (cursor < tag.size() &&
           std::isspace(static_cast<unsigned char>(tag[cursor])) != 0) {
      ++cursor;
    }
    if (cursor >= tag.size()) return std::string();
    const char quote = tag[cursor];
    if (quote != '"' && quote != '\'') {
      std::size_t end = cursor;
      while (end < tag.size() &&
             std::isspace(static_cast<unsigned char>(tag[end])) == 0 &&
             tag[end] != '>') {
        ++end;
      }
      return tag.substr(cursor, end - cursor);
    }
    const std::size_t end = tag.find(quote, cursor + 1);
    if (end == std::string::npos) return std::string();
    return tag.substr(cursor + 1, end - cursor - 1);
  }
  return std::string();
}

std::string decode_entities(const std::string& value) {
  std::string out;
  out.reserve(value.size());
  for (std::size_t i = 0; i < value.size(); ++i) {
    if (value[i] != '&') {
      out.push_back(value[i]);
      continue;
    }
    const std::size_t semi = value.find(';', i + 1);
    if (semi == std::string::npos || semi - i > 12) {
      out.push_back('&');
      continue;
    }
    const std::string name = value.substr(i + 1, semi - i - 1);
    const std::string lowered = lower_ascii(name);
    if (lowered == "amp") {
      out.push_back('&');
    } else if (lowered == "lt") {
      out.push_back('<');
    } else if (lowered == "gt") {
      out.push_back('>');
    } else if (lowered == "quot") {
      out.push_back('"');
    } else if (lowered == "apos") {
      out.push_back('\'');
    } else if (lowered == "nbsp") {
      out.push_back(' ');
    } else if (!lowered.empty() && lowered[0] == '#') {
      unsigned long code = 0;
      bool valid = true;
      if (lowered.size() > 2 && lowered[1] == 'x') {
        for (std::size_t j = 2; j < lowered.size(); ++j) {
          const char c = lowered[j];
          if (!std::isxdigit(static_cast<unsigned char>(c))) {
            valid = false;
            break;
          }
          code = code * 16 + static_cast<unsigned long>(std::isdigit(static_cast<unsigned char>(c))
                                                            ? c - '0'
                                                            : c - 'a' + 10);
        }
      } else {
        for (std::size_t j = 1; j < lowered.size(); ++j) {
          const char c = lowered[j];
          if (!std::isdigit(static_cast<unsigned char>(c))) {
            valid = false;
            break;
          }
          code = code * 10 + static_cast<unsigned long>(c - '0');
        }
      }
      if (valid && code <= 0x10ffff && code != 0) {
        if (code < 0x80) {
          out.push_back(static_cast<char>(code));
        } else if (code < 0x800) {
          out.push_back(static_cast<char>(0xc0 | (code >> 6)));
          out.push_back(static_cast<char>(0x80 | (code & 0x3f)));
        } else if (code < 0x10000) {
          out.push_back(static_cast<char>(0xe0 | (code >> 12)));
          out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3f)));
          out.push_back(static_cast<char>(0x80 | (code & 0x3f)));
        } else {
          out.push_back(static_cast<char>(0xf0 | (code >> 18)));
          out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3f)));
          out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3f)));
          out.push_back(static_cast<char>(0x80 | (code & 0x3f)));
        }
      } else {
        out.append(value, i, semi - i + 1);
      }
    } else {
      out.append(value, i, semi - i + 1);
    }
    i = semi;
  }
  return out;
}

std::string html_to_text(const std::string& html, std::size_t limit) {
  std::string out;
  out.reserve(std::min(html.size(), limit));
  std::size_t i = 0;
  while (i < html.size() && out.size() < limit) {
    if (html[i] != '<') {
      const std::size_t next = html.find('<', i);
      const std::size_t end = next == std::string::npos ? html.size() : next;
      out += html.substr(i, end - i);
      i = end;
      continue;
    }
    const std::size_t close = html.find('>', i + 1);
    if (close == std::string::npos) break;
    const std::string tag = html.substr(i, close - i + 1);
    const std::string name = tag_name(tag);
    if (name == "script" || name == "style" || name == "noscript") {
      const std::string closing = "</" + name;
      const std::size_t skip = find_ci(html, closing, close + 1);
      if (skip == std::string::npos) break;
      const std::size_t skip_end = html.find('>', skip + closing.size());
      if (skip_end == std::string::npos) break;
      i = skip_end + 1;
      out.push_back(' ');
      continue;
    }
    if (name == "br" || name == "p" || name == "div" || name == "li" ||
        name == "tr" || name == "h1" || name == "h2" || name == "h3" ||
        name == "h4" || name == "h5" || name == "h6" || name == "section" ||
        name == "article" || name == "header" || name == "footer") {
      out.push_back('\n');
    } else if (name == "td" || name == "th") {
      out.push_back(' ');
    }
    i = close + 1;
  }
  std::string decoded = decode_entities(out);
  std::string clean;
  clean.reserve(decoded.size());
  bool space = false;
  int newlines = 0;
  for (char c : decoded) {
    if (c == '\r') continue;
    if (c == '\n') {
      while (!clean.empty() && clean.back() == ' ') clean.pop_back();
      if (newlines < 2 && !clean.empty()) clean.push_back('\n');
      ++newlines;
      space = false;
      continue;
    }
    if (std::isspace(static_cast<unsigned char>(c)) != 0) {
      space = true;
      continue;
    }
    if (space && !clean.empty() && clean.back() != '\n') clean.push_back(' ');
    clean.push_back(c);
    space = false;
    newlines = 0;
  }
  if (clean.size() > limit) clean.resize(limit);
  return trim_copy(clean);
}

std::string title_of(const std::string& html) {
  const std::size_t start = find_ci(html, "<title");
  if (start == std::string::npos) return std::string();
  const std::size_t open = html.find('>', start);
  if (open == std::string::npos) return std::string();
  const std::size_t end = find_ci(html, "</title", open + 1);
  if (end == std::string::npos) return std::string();
  return trim_copy(decode_entities(html_to_text(html.substr(open + 1, end - open - 1), 512)));
}

std::string url_decode(const std::string& value) {
  std::string out;
  out.reserve(value.size());
  for (std::size_t i = 0; i < value.size(); ++i) {
    if (value[i] == '%' && i + 2 < value.size() &&
        std::isxdigit(static_cast<unsigned char>(value[i + 1])) != 0 &&
        std::isxdigit(static_cast<unsigned char>(value[i + 2])) != 0) {
      const auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return c - 'A' + 10;
      };
      out.push_back(static_cast<char>(digit(value[i + 1]) * 16 + digit(value[i + 2])));
      i += 2;
    } else if (value[i] == '+') {
      out.push_back(' ');
    } else {
      out.push_back(value[i]);
    }
  }
  return out;
}

std::string unwrap_result_url(const std::string& href) {
  const std::size_t query = href.find("uddg=");
  if (query == std::string::npos) return href;
  std::size_t end = href.find('&', query + 5);
  if (end == std::string::npos) end = href.size();
  const std::string decoded = url_decode(href.substr(query + 5, end - query - 5));
  return (decoded.rfind("http://", 0) == 0 || decoded.rfind("https://", 0) == 0)
             ? decoded
             : href;
}

std::string resolve_url(const std::string& base, const std::string& href) {
  const std::string clean = trim_copy(decode_entities(href));
  if (clean.empty() || clean[0] == '#' || clean.rfind("javascript:", 0) == 0 ||
      clean.rfind("mailto:", 0) == 0 || clean.rfind("data:", 0) == 0) {
    return std::string();
  }
  if (clean.rfind("http://", 0) == 0 || clean.rfind("https://", 0) == 0) {
    return clean;
  }
  ParsedUrl parsed;
  if (!parse_url(base, &parsed)) return std::string();
  const std::string origin = parsed.scheme + "://" + parsed.host +
                             (parsed.port.empty() ? std::string() : ":" + parsed.port);
  if (clean.rfind("//", 0) == 0) return parsed.scheme + ":" + clean;
  if (clean[0] == '/') return origin + clean;
  const std::size_t slash = parsed.path.rfind('/');
  const std::string directory = slash == std::string::npos ? "/" : parsed.path.substr(0, slash + 1);
  return origin + directory + clean;
}

std::vector<SearchHit> search_hits(const std::string& html, const std::string& base,
                                  std::size_t limit) {
  std::vector<SearchHit> hits;
  std::size_t cursor = 0;
  while (hits.size() < limit) {
    const std::size_t start = find_ci(html, "<a", cursor);
    if (start == std::string::npos) break;
    const std::size_t open = html.find('>', start + 2);
    if (open == std::string::npos) break;
    const std::size_t close = find_ci(html, "</a", open + 1);
    if (close == std::string::npos) break;
    const std::string tag = html.substr(start, open - start + 1);
    const std::string classes = lower_ascii(attribute(tag, "class"));
    if (classes.find("result__a") != std::string::npos) {
      SearchHit hit;
      hit.title = trim_copy(html_to_text(html.substr(open + 1, close - open - 1), 300));
      hit.url = unwrap_result_url(resolve_url(base, attribute(tag, "href")));
      const std::size_t next = find_ci(html, "<a", close + 3);
      const std::size_t segment_end = next == std::string::npos ? html.size() : next;
      const std::size_t snippet_at = find_ci(html, "result__snippet", close + 3);
      if (snippet_at != std::string::npos && snippet_at < segment_end) {
        const std::size_t snippet_open = html.find('>', snippet_at);
        const std::size_t tag_start = html.rfind('<', snippet_at);
        std::string closing;
        if (snippet_open != std::string::npos && tag_start != std::string::npos) {
          const std::string name =
              tag_name(html.substr(tag_start, snippet_open - tag_start + 1));
          if (!name.empty()) closing = "</" + name;
        }
        const std::size_t snippet_close = closing.empty()
                                              ? std::string::npos
                                              : find_ci(html, closing, snippet_open + 1);
        if (snippet_open != std::string::npos && snippet_close != std::string::npos) {
          hit.snippet = trim_copy(html_to_text(
              html.substr(snippet_open + 1, snippet_close - snippet_open - 1), 600));
        }
      }
      if (!hit.title.empty() && !hit.url.empty()) hits.push_back(std::move(hit));
    }
    cursor = close + 3;
  }
  return hits;
}

std::vector<Link> links_of(const std::string& html, const std::string& base,
                           std::size_t limit = 200) {
  std::vector<Link> links;
  std::size_t cursor = 0;
  while (links.size() < limit) {
    const std::size_t start = find_ci(html, "<a", cursor);
    if (start == std::string::npos) break;
    const std::size_t open = html.find('>', start + 2);
    if (open == std::string::npos) break;
    const std::size_t close = find_ci(html, "</a", open + 1);
    if (close == std::string::npos) break;
    const std::string tag = html.substr(start, open - start + 1);
    const std::string href = attribute(tag, "href");
    if (!href.empty()) {
      const std::string url = resolve_url(base, href);
      const std::string text = trim_copy(
          html_to_text(html.substr(open + 1, close - open - 1), 512));
      if (!url.empty() && !text.empty()) links.push_back({text, url});
    }
    cursor = close + 3;
  }
  return links;
}

Json page_error(const std::string& tool, const std::string& message) {
  Json out = Json::object();
  out["ok"] = false;
  out["error"] = tool + ": " + message;
  return out;
}

HttpResponse get_url(const WebToolConfig& config, const std::string& url,
                     std::string* error) {
  if (!config.http) {
    *error = "no HTTP backend available in this build";
    return HttpResponse{};
  }
  const UrlPolicy::Decision decision = config.policy.check(url);
  if (!decision.allowed) {
    *error = "blocked by URL policy: " + decision.reason;
    return HttpResponse{};
  }
  HttpRequest request;
  request.method = "GET";
  request.url = url;
  request.max_body_bytes = config.max_body_bytes;
  request.timeout_seconds = 30;
  request.follow_redirects = false;
  request.resolved_ip = decision.resolved_ip;
  request.headers.emplace_back("Accept", "text/html,application/xhtml+xml;q=0.9,*/*;q=0.5");
  request.headers.emplace_back("User-Agent", "PS5Harness/0.1 web tools");
  HttpResponse response = config.http(request);
  if (!response.error.empty()) {
    *error = "request failed: " + response.error;
  } else if (response.status < 200 || response.status >= 300) {
    *error = "HTTP " + std::to_string(response.status);
  }
  return response;
}

bool network_open(const WebToolConfig& config, std::string* error) {
  if (!config.network_allowed || !config.network_allowed()) {
    *error = "network is disabled by the sandbox";
    return false;
  }
  return true;
}

void add_string_property(Json* properties, const std::string& name,
                         const std::string& description) {
  (*properties)[name] = Json::object();
  (*properties)[name]["type"] = "string";
  (*properties)[name]["description"] = description;
}

}  // namespace

void register_web_tools(ToolRegistry& registry, const WebToolConfig& config) {
  auto cache = std::make_shared<PageCache>();

  {
    Tool tool;
    tool.name = "web_search";
    tool.description =
        "Search the web through the configured search page. Returns bounded titles, "
        "URLs and snippets. Needs network access.";
    tool.parameters = Json::object();
    tool.parameters["type"] = "object";
    Json properties = Json::object();
    add_string_property(&properties, "query", "Search words, 1 to 500 characters.");
    properties["limit"] = Json::object();
    properties["limit"]["type"] = "integer";
    properties["limit"]["description"] = "Number of results, 1 to 20.";
    tool.parameters["properties"] = properties;
    tool.parameters["required"] = Json::array();
    tool.parameters["required"].push_back("query");
    tool.parameters["additionalProperties"] = false;
    tool.timeout_ms = 45000;
    tool.handler = [config](const Json& arguments) -> Json {
      std::string gate_error;
      if (!network_open(config, &gate_error)) return page_error("web_search", gate_error);
      const std::string query = trim_copy(arguments["query"].as_string());
      if (query.empty() || query.size() > kMaxQuery) {
        return page_error("web_search", "query must be 1 to 500 characters");
      }
      int limit = 5;
      if (arguments["limit"].is_number()) {
        limit = static_cast<int>(arguments["limit"].as_number(5));
      }
      if (limit < 1) limit = 1;
      if (limit > static_cast<int>(kMaxSearchResults)) limit = static_cast<int>(kMaxSearchResults);
      std::string url = config.search_url;
      if (url.find('?') == std::string::npos) {
        url += "?q=" + url_encode(query);
      } else {
        url += "&q=" + url_encode(query);
      }
      std::string error;
      const HttpResponse response = get_url(config, url, &error);
      if (!error.empty()) return page_error("web_search", error);
      std::vector<SearchHit> found =
          search_hits(response.body, url, static_cast<std::size_t>(limit));
      if (found.empty()) {
        // Some compatible search pages do not use DuckDuckGo's result classes.
        // Use ordinary page links as a bounded fallback.
        for (const Link& link : links_of(response.body, url, static_cast<std::size_t>(limit))) {
          if (link.url.rfind("http://", 0) == 0 || link.url.rfind("https://", 0) == 0) {
            found.push_back({link.text, link.url, std::string()});
          }
        }
      }
      Json results = Json::array();
      for (const SearchHit& hit : found) {
        Json item = Json::object();
        item["title"] = clip(hit.title, 300);
        item["url"] = clip(hit.url, 2000);
        item["snippet"] = clip(hit.snippet, 600);
        results.push_back(std::move(item));
      }
      Json out = Json::object();
      out["ok"] = true;
      out["query"] = query;
      out["results"] = results;
      out["note"] = found.empty() ? "No result links were found in the page." : "";
      return out;
    };
    registry.add(std::move(tool));
  }

  {
    Tool tool;
    tool.name = "browser_open";
    tool.description =
        "Open an http(s) page and return its title, readable text and links. The page "
        "stays in a bounded cache for browser_find and browser_links.";
    tool.parameters = Json::object();
    tool.parameters["type"] = "object";
    Json properties = Json::object();
    add_string_property(&properties, "url", "Absolute https URL (http is allowed only by the URL policy).");
    tool.parameters["properties"] = properties;
    tool.parameters["required"] = Json::array();
    tool.parameters["required"].push_back("url");
    tool.parameters["additionalProperties"] = false;
    tool.timeout_ms = 45000;
    tool.handler = [config, cache](const Json& arguments) -> Json {
      std::string gate_error;
      if (!network_open(config, &gate_error)) return page_error("browser_open", gate_error);
      const std::string url = trim_copy(arguments["url"].as_string());
      ParsedUrl parsed;
      if (!parse_url(url, &parsed) || (parsed.scheme != "http" && parsed.scheme != "https")) {
        return page_error("browser_open", "url must be an absolute http or https URL");
      }
      std::string error;
      const HttpResponse response = get_url(config, url, &error);
      if (!error.empty()) return page_error("browser_open", error);
      const std::string title = title_of(response.body);
      const std::string text = html_to_text(response.body, std::min(config.max_body_bytes, kMaxPageText));
      const std::vector<Link> links = links_of(response.body, url, kMaxLinks);
      {
        std::lock_guard<std::mutex> lock(cache->mutex);
        cache->have_page = true;
        cache->url = url;
        cache->title = title;
        cache->text = text;
        cache->links = links;
      }
      Json out = Json::object();
      out["ok"] = true;
      out["url"] = url;
      out["status"] = static_cast<long long>(response.status);
      out["title"] = title;
      out["text"] = clip(text, config.max_output_chars);
      Json link_array = Json::array();
      for (const Link& link : links) {
        Json item = Json::object();
        item["text"] = clip(link.text, 300);
        item["url"] = link.url;
        link_array.push_back(std::move(item));
      }
      out["links"] = link_array;
      out["truncated"] = text.size() > config.max_output_chars;
      return out;
    };
    registry.add(std::move(tool));
  }

  {
    Tool tool;
    tool.name = "browser_find";
    tool.description =
        "Find literal text in the page opened by browser_open. Returns bounded contexts.";
    tool.parameters = Json::object();
    tool.parameters["type"] = "object";
    Json properties = Json::object();
    add_string_property(&properties, "query", "Literal text to find, 1 to 200 characters.");
    tool.parameters["properties"] = properties;
    tool.parameters["required"] = Json::array();
    tool.parameters["required"].push_back("query");
    tool.parameters["additionalProperties"] = false;
    tool.timeout_ms = 5000;
    tool.handler = [cache](const Json& arguments) -> Json {
      const std::string query = arguments["query"].as_string();
      if (query.empty() || query.size() > 200) {
        return page_error("browser_find", "query must be 1 to 200 characters");
      }
      std::lock_guard<std::mutex> lock(cache->mutex);
      if (!cache->have_page) return page_error("browser_find", "no page is open; call browser_open first");
      const std::string lowered = lower_ascii(cache->text);
      const std::string wanted = lower_ascii(query);
      Json matches = Json::array();
      std::size_t cursor = 0;
      while (matches.size() < 10) {
        const std::size_t at = lowered.find(wanted, cursor);
        if (at == std::string::npos) break;
        const std::size_t begin = at > 120 ? at - 120 : 0;
        const std::size_t end = std::min(cache->text.size(), at + wanted.size() + 160);
        Json item = Json::object();
        item["offset"] = static_cast<long long>(at);
        item["context"] = cache->text.substr(begin, end - begin);
        matches.push_back(std::move(item));
        cursor = at + wanted.size();
      }
      Json out = Json::object();
      out["ok"] = true;
      out["url"] = cache->url;
      out["query"] = query;
      out["matches"] = matches;
      out["count"] = static_cast<long long>(matches.size());
      return out;
    };
    registry.add(std::move(tool));
  }

  {
    Tool tool;
    tool.name = "browser_links";
    tool.description =
        "List links from the page opened by browser_open, with an optional text filter.";
    tool.parameters = Json::object();
    tool.parameters["type"] = "object";
    Json properties = Json::object();
    add_string_property(&properties, "filter", "Optional case-insensitive text filter.");
    tool.parameters["properties"] = properties;
    tool.parameters["additionalProperties"] = false;
    tool.timeout_ms = 5000;
    tool.handler = [cache](const Json& arguments) -> Json {
      const std::string filter = lower_ascii(trim_copy(arguments["filter"].as_string()));
      if (filter.size() > 200) return page_error("browser_links", "filter is too long");
      std::lock_guard<std::mutex> lock(cache->mutex);
      if (!cache->have_page) return page_error("browser_links", "no page is open; call browser_open first");
      Json links = Json::array();
      for (const Link& link : cache->links) {
        if (!filter.empty() && lower_ascii(link.text).find(filter) == std::string::npos &&
            lower_ascii(link.url).find(filter) == std::string::npos) {
          continue;
        }
        Json item = Json::object();
        item["text"] = link.text;
        item["url"] = link.url;
        links.push_back(std::move(item));
      }
      Json out = Json::object();
      out["ok"] = true;
      out["url"] = cache->url;
      out["links"] = links;
      out["count"] = static_cast<long long>(links.size());
      return out;
    };
    registry.add(std::move(tool));
  }
}

}  // namespace ps5h
