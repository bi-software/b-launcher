#include <core/base/fs.hpp>
#include <core/base/hash.hpp>
#include <core/base/log.hpp>
#include <core/base/platform.hpp>
#include <core/base/strings.hpp>
#include <core/installer/object_import.hpp>
#include <core/installer/resource_index.hpp>

#include <algorithm>
#include <atomic>
#include <optional>
#include <utility>

namespace b_launcher_base::install
{

namespace
{

constexpr log::logger s_log ("import");

bool
same_path (const std::filesystem::path &a, const std::filesystem::path &b)
{
  if (fs::same_file (a, b))
    return true;
  return fs::path_key (a) == fs::path_key (b);
}

bool
valid_asset_path (const planned_file &file)
{
  if (!file.sha1)
    return false;
  if (file.kind == file_kind::asset)
    return file.relative
           == "assets/objects/" + meta::asset_object_path (*file.sha1);
  auto name = path_to_utf8 (file.target.filename ());
  return fs::safe_filename (name) && name.ends_with (".json")
         && file.relative == "assets/indexes/" + name;
}

// A game directory, assets, objects/indexes or a hash bucket may itself be
// a symlink or junction. Don't create a shared file through any of them.
bool
unlinked_path (fs::path path, fs::path relative)
{
  while (!relative.empty ())
    {
      if (path.filename () != relative.filename () || fs::stat (path).is_link)
        return false;
      path = path.parent_path ();
      relative = relative.parent_path ();
    }
  return !fs::stat (path).is_link;
}

std::optional<fs::link_result>
import_asset (const planned_file &file, const fs::path &source,
              const fs::path &relative, cancellation_token token)
{
  std::error_code ec;
  if (!unlinked_path (source, relative)
      || !unlinked_path (file.target, relative)
      || !std::filesystem::is_regular_file (source, ec)
      || fs::same_file (source, file.target))
    return {};

  // Verify the actual copy/link before replacing a possibly existing file.
  // Index JSON is named by version and can be rewritten by another launcher.
  auto temp = fs::temp_sibling (file.target);
  auto how = fs::link_result::copied;
  if (file.kind == file_kind::asset_index)
    {
      if (!fs::copy_file (source, temp))
        return {};
    }
  else
    {
      auto linked = fs::link_or_copy (source, temp);
      if (!linked)
        return {};
      how = *linked;
    }
  auto st = fs::stat (temp);
  if (!st.is_link
      && (!file.strict_size || file.size < 0
          || st.size == static_cast<std::uint64_t> (file.size)))
    {
      auto hash = sha1_file (temp, token);
      if (hash && *hash == *file.sha1 && !token.is_cancelled ()
          && fs::rename_file (temp, file.target))
        return how;
    }
  (void)fs::remove_file (temp);
  return {};
}

std::filesystem::path
moved_library (const planned_file &file)
{
  if ((file.kind != file_kind::library && file.kind != file_kind::native)
      || !file.sha1 || file.size < 0 || split (file.relative, '/').size () < 5)
    return {};
  std::vector<std::pair<std::filesystem::path, int>> pending {
    { file.target.parent_path ().parent_path (), 0 }
  };
  while (!pending.empty ())
    {
      auto [directory, depth] = std::move (pending.back ());
      pending.pop_back ();
      for (const auto &[name, st] : fs::list_directory (directory))
        {
          auto candidate = directory / path_from_utf8 (name);
          if (st.is_directory)
            {
              if (depth < 2 && !st.is_link)
                pending.emplace_back (std::move (candidate), depth + 1);
              continue;
            }
          if (st.size != static_cast<std::uint64_t> (file.size)
              || same_path (candidate, file.target))
            continue;
          auto digest = sha1_file (candidate);
          if (digest && *digest == *file.sha1)
            return candidate;
        }
    }
  return {};
}

}

std::vector<std::filesystem::path>
discover_minecraft_roots (const std::filesystem::path &exclude)
{
  std::vector<std::filesystem::path> candidates;
  candidates.push_back (default_minecraft_directory ());
  if (auto extra = environment ("BLB_MINECRAFT_ROOTS"))
    for (auto part : split (*extra, path_list_separator ()))
      if (!trim (part).empty ())
        candidates.push_back (path_from_utf8 (trim (part)));
  std::vector<std::filesystem::path> out;
  for (auto &candidate : candidates)
    {
      if (!fs::stat (candidate).is_directory)
        continue;
      if (!exclude.empty () && same_path (candidate, exclude))
        continue;
      bool duplicate = false;
      for (const auto &existing : out)
        if (same_path (existing, candidate))
          duplicate = true;
      if (!duplicate)
        out.push_back (candidate);
    }
  return out;
}

import_report
import_local_objects (std::span<const planned_file> files,
                      std::span<const std::size_t> missing,
                      std::span<const std::filesystem::path> sources,
                      bool verify_hash, thread_pool *pool,
                      cancellation_token token)
{
  import_report report;
  if (missing.empty ())
    return report;
  auto &workers = pool ? *pool : thread_pool::shared ();
  std::vector<std::filesystem::path> roots;
  const auto &probe = files[missing.front ()];
  auto target_root = probe.target;
  for (auto parts = split (probe.relative, '/').size (); parts > 0; --parts)
    target_root = target_root.parent_path ();
  for (const auto &source : sources)
    {
      if (!same_path (source, target_root))
        roots.push_back (source);
    }
  auto asset_roots = roots;
  for (const auto &root : resource_index::shared ().roots ())
    if (fs::stat (root / "assets").is_directory
        && !same_path (root, target_root)
        && std::none_of (asset_roots.begin (), asset_roots.end (),
                         [&] (const auto &r) { return same_path (root, r); }))
      asset_roots.push_back (root);
  std::stable_partition (asset_roots.begin (), asset_roots.end (),
                         [&] (const auto &r)
                           { return fs::same_volume (target_root, r); });
  std::vector<char> done (missing.size (), 0);
  std::atomic<std::size_t> linked { 0 };
  std::atomic<std::size_t> copied { 0 };
  std::atomic<std::uint64_t> bytes { 0 };
  parallel_for (
      workers, missing.size (),
      [&] (std::size_t k)
        {
          if (token.is_cancelled ())
            return;
          const auto &file = files[missing[k]];
          // Mod downloads use the content index, including the user's copy/link
          // policy. Never accept a same-path JAR on size alone.
          if (file.relative.empty () || resource_index::is_mod (file.target))
            return;
          const bool asset = file.kind == file_kind::asset
                             || file.kind == file_kind::asset_index;
          if (asset && !valid_asset_path (file))
            return;
          auto relative = path_from_utf8 (file.relative);
          auto take =
              [&] (const std::filesystem::path &candidate, std::uint64_t size)
            {
              std::optional<fs::link_result> how;
              if (asset)
                how = import_asset (file, candidate, relative, token);
              else
                {
                  auto result = fs::link_or_copy (candidate, file.target);
                  if (!result)
                    {
                      s_log.debug ("cannot import {}: {}", file.relative,
                                   result.err ().message);
                      return false;
                    }
                  how = *result;
                }
              if (!how)
                return false;
              if (*how == fs::link_result::hard_link)
                ++linked;
              else
                ++copied;
              bytes += size;
              done[k] = 1;
              return true;
            };
          for (const auto &source : (asset ? asset_roots : roots))
            {
              if (token.is_cancelled ())
                return;
              auto candidate = source / relative;
              auto st = fs::stat (candidate);
              if (!st.exists || st.is_directory || (asset && st.is_link))
                continue;
              if ((file.strict_size || !file.sha1) && file.size >= 0
                  && st.size != static_cast<std::uint64_t> (file.size))
                continue;
              if (!asset && verify_hash && file.sha1)
                {
                  auto digest = sha1_file (candidate, token);
                  if (!digest || *digest != *file.sha1)
                    continue;
                }
              if (take (candidate, st.size))
                return;
            }
          if (auto moved = moved_library (file); !moved.empty ())
            take (moved, static_cast<std::uint64_t> (file.size));
        },
      16);
  report.linked = linked.load ();
  report.copied = copied.load ();
  report.bytes = bytes.load ();
  for (std::size_t k = 0; k < missing.size (); ++k)
    if (!done[k])
      report.remaining.push_back (missing[k]);
  if (report.linked || report.copied)
    s_log.info ("imported {} files ({} linked, {} copied, {} bytes)",
                report.linked + report.copied, report.linked, report.copied,
                report.bytes);
  return report;
}

}
