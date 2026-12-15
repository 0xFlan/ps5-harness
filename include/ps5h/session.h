#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "ps5h/agent.h"
#include "ps5h/model_limits.h"

namespace ps5h {

struct SessionSearchMatch {
  std::size_t index = 0;
  std::string role;
  std::string snippet;
};

// A persistent conversation for the LAN UI. It owns the OpenAI-style message
// array so tool calls and their results survive across user turns.
//
// Context discipline: the transcript is measured approximately (bytes / 4) and
// compacted by asking the model for a dense summary only when it would exceed
// the configured budget. The newest user turns are always kept verbatim.
struct ChatSession {
  Json messages = Json::array();
  std::string id;
  // Directory this session runs in. Archived with the session so --continue
  // can choose the newest session for one project folder.
  std::string cwd;
  std::string system_prompt;
  std::size_t context_chars = kDefaultContextChars;
  std::size_t compactions = 0;
  AgentRunStats last_stats;

  void reset(const std::string& prompt);
  bool send(Agent& agent, const std::string& prompt, const AgentOptions& options,
            std::string* answer, std::string* error);
  bool compact(Agent& agent, const AgentOptions& options, std::string* error);

  std::size_t approximate_chars() const;
  std::size_t message_count() const {
    std::size_t count = 0;
    for (const Json& message : messages.items()) {
      if (message["role"].as_string() != "system") ++count;
    }
    return count;
  }

  bool save(const std::string& path, std::string* error) const;
  bool load(const std::string& path, const std::string& default_prompt,
            std::string* error);

  // Creates an independent copy with a new id. The source and the fork share
  // no mutable state; the caller can save or run either session separately.
  bool fork(ChatSession* out, std::string* error) const;

  // Literal, case-sensitive search over message content. Results are capped at
  // max_matches (1..200) and snippets are bounded to 200 bytes.
  std::vector<SessionSearchMatch> search(const std::string& text,
                                         std::size_t max_matches = 50) const;
};

}  // namespace ps5h
