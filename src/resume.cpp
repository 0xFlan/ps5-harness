#include "ps5h/resume.h"

#include <string>
#include <utility>

namespace ps5h {

std::string prompt_with_project_context(const std::string& base_prompt,
                                        const std::string& suffix,
                                        const std::string& context_root,
                                        const std::string& cwd,
                                        const PathGuard& read_guard,
                                        LogFn log) {
  std::string out = base_prompt;
  const std::string target = cwd.empty() ? context_root : cwd;
  if (!read_guard.empty() && !context_root.empty() && !target.empty()) {
    const ContextLoad context =
        load_context_chain(context_root, target, read_guard);
    if (!context.files.empty() && !context.block.empty()) {
      if (log) {
        log("project context: " + std::to_string(context.files.size()) +
            " file(s), " + std::to_string(context.bytes) + " bytes");
      }
      out += context.block;
    }
  }
  out += suffix;
  return out;
}

bool restore_archived_session(SessionArchive& archive,
                              const std::string& session_id,
                              const std::string& base_prompt,
                              const std::string& suffix,
                              const std::string& context_root,
                              const PathGuard& read_guard, ChatSession* session,
                              std::string* cwd, std::string* error) {
  if (error != nullptr) error->clear();
  if (cwd != nullptr) cwd->clear();
  if (session == nullptr) {
    if (error != nullptr) *error = "no destination for the resumed session";
    return false;
  }
  SessionRecord record;
  std::string load_error;
  if (!archive.load(session_id, &record, &load_error)) {
    if (error != nullptr) *error = load_error;
    return false;
  }
  const std::string effective_cwd =
      record.cwd.empty() ? canonical_path(context_root) : record.cwd;
  const std::string prompt = prompt_with_project_context(
      base_prompt, suffix, context_root, effective_cwd, read_guard);
  session->reset(prompt);
  session->id = record.id;
  session->messages = record.messages;
  if (session->messages[0]["role"].as_string() != "system") {
    Json rebuilt = Json::array();
    Json system = Json::object();
    system["role"] = "system";
    system["content"] = prompt;
    rebuilt.push_back(std::move(system));
    for (const Json& message : session->messages.items()) {
      rebuilt.push_back(message);
    }
    session->messages = std::move(rebuilt);
  } else {
    session->messages[0]["content"] = prompt;
  }
  session->system_prompt = prompt;
  session->cwd = effective_cwd;
  if (cwd != nullptr) *cwd = effective_cwd;
  return true;
}

}  // namespace ps5h
