#pragma once

#include <core/base/fs.hpp>
#include <core/base/hash.hpp>

#include <atomic>
#include <map>
#include <mutex>
#include <vector>

namespace b_launcher_base::install
{

struct duplicate_resource
{
  fs::path source, target;
  sha1_digest hash;
  std::uint64_t size;
};

struct reuse_preview
{
  std::vector<duplicate_resource> duplicates;
  std::uint64_t bytes = 0;
};

// Only paths discovered under configured game folders can supply files.
// The database is a cache of digests, never an authority for filesystem writes.
class resource_index
{
public:
  static resource_index &shared ();
  void configure (std::vector<fs::path> roots, bool link_mods);
  std::vector<fs::path> roots () const;
  bool
  links_enabled () const noexcept
  {
    return m_link_mods.load ();
  }

  // Background operation. A preview also checks duplicates across asset trees.
  reuse_preview scan (const fs::path &database, bool preview,
                      cancellation_token token = {});
  std::size_t optimize (const reuse_preview &plan,
                        cancellation_token token = {});

  static bool is_mod (const fs::path &file);
  // Copy an explicitly selected local file. Only managed JARs can supply links.
  result<void> copy_mod (const fs::path &source, const fs::path &target);
  // Newly extracted files have no trusted remote hash. Never link on ZIP CRC alone.
  void extracted_mod (const fs::path &file, cancellation_token token = {});
  void remember (const fs::path &file, const sha1_digest &hash);
  bool reuse_mod (const fs::path &target, const sha1_digest &expected,
                  std::int64_t size, cancellation_token token = {});

private:
  std::vector<fs::path> candidates (const sha1_digest &hash,
                                    const fs::path &target) const;
  bool link_duplicate (const duplicate_resource &item,
                       const std::vector<fs::path> &folders,
                       cancellation_token token) const;
  std::mutex m_scan_mutex;
  mutable std::mutex m_mutex;
  std::vector<fs::path> m_roots;
  std::map<sha1_digest, std::vector<fs::path>> m_mods;
  // Merge files published by download workers during a scan.
  std::map<fs::path, sha1_digest> m_recent;
  std::atomic<bool> m_link_mods { false };
};

}
