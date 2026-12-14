#pragma once

#include <cstddef>
#include <memory>
#include <string>

#include "ps5h/core.h"
#include "ps5h/json.h"
#include "ps5h/paths.h"
#include "ps5h/permissions.h"

namespace ps5h {

// Bounded persisted state for delegated children. A child id can be passed back
// to the delegate tool to continue the same transcript. Files are named only by
// the generated id, capped, pruned, and written through the permission layer.
class SubagentStore {
 public:
  SubagentStore(std::string directory,
                std::shared_ptr<PermissionManager> permissions,
                std::size_t max_children = 32,
                std::size_t max_file_bytes = 262144,
                std::size_t max_total_bytes = 8u * 1024u * 1024u);

  bool enabled() const { return !directory_.empty() && permissions_ != nullptr; }
  const std::string& directory() const { return directory_; }

  bool save(const std::string& child_id, const std::string& profile,
            const Json& messages, std::string* error);
  bool load(const std::string& child_id, std::string* profile,
            Json* messages, std::string* error) const;

 private:
  void prune() const;
  std::string directory_;
  PathGuard guard_;
  std::shared_ptr<PermissionManager> permissions_;
  std::size_t max_children_ = 32;
  std::size_t max_file_bytes_ = 65536;
  std::size_t max_total_bytes_ = 4u * 1024u * 1024u;
};

}  // namespace ps5h
