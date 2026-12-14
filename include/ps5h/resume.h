#pragma once

#include <string>

#include "ps5h/context.h"
#include "ps5h/recall.h"
#include "ps5h/session.h"

namespace ps5h {

// Base prompt plus the bounded project instruction chain for `cwd`, then the
// suffix (for example a plan-mode overlay). One helper for ACP, --resume and
// --continue, so every session-open path builds the same prompt.
std::string prompt_with_project_context(const std::string& base_prompt,
                                        const std::string& suffix,
                                        const std::string& context_root,
                                        const std::string& cwd,
                                        const PathGuard& read_guard,
                                        LogFn log = LogFn());

// The one code path that turns an archive record into a live session. ACP
// session/load and the CLI --resume/--continue all call it. The saved messages
// are restored unchanged except for the system message, which takes the
// current prompt so project instructions and policy rules stay current.
// `cwd` receives the directory the session ran in.
bool restore_archived_session(SessionArchive& archive,
                              const std::string& session_id,
                              const std::string& base_prompt,
                              const std::string& suffix,
                              const std::string& context_root,
                              const PathGuard& read_guard, ChatSession* session,
                              std::string* cwd, std::string* error);

}  // namespace ps5h
