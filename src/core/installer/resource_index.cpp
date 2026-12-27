#include <core/base/strings.hpp>
#include <core/installer/resource_index.hpp>

#ifdef _WIN32
#include <windows.h>
#include <winsqlite/winsqlite3.h>
#else
#include <sqlite3.h>
#endif

#include <algorithm>
#include <array>
#include <system_error>

namespace b_launcher_base::install
{
namespace
{
using paths = std::vector<fs::path>;
using locations = std::map<sha1_digest, paths>;

// Keep SQLite off the download and UI threads. Each refresh prunes vanished
// files, but unchanged JARs need only a directory entry and a cache lookup.
class digest_cache
{
public:
  explicit digest_cache (const fs::path &file)
  {
    if (file.empty () || fs::stat (file.parent_path ()).is_link
        || !fs::create_directories (file.parent_path ())
        || fs::stat (file).is_link
        || sqlite3_open (path_to_utf8 (file).c_str (), &db) != SQLITE_OK)
      return;
    if (!exec ("CREATE TABLE IF NOT EXISTS mods("
               "path TEXT PRIMARY KEY,size INTEGER,mtime INTEGER,sha1 BLOB);"
               "CREATE TEMP TABLE seen(path TEXT PRIMARY KEY);BEGIN;")
        || !prepare (
            &lookup,
            "SELECT sha1 FROM mods WHERE path=? AND size=? AND mtime=?")
        || !prepare (&save, "INSERT OR REPLACE INTO mods VALUES(?,?,?,?)")
        || !prepare (&seen, "INSERT OR IGNORE INTO seen VALUES(?)"))
      return;
    ready = true;
  }

  digest_cache (const digest_cache &) = delete;
  digest_cache &operator= (const digest_cache &) = delete;

  ~digest_cache ()
  {
    sqlite3_finalize (lookup);
    sqlite3_finalize (save);
    sqlite3_finalize (seen);
    if (db)
      sqlite3_close (db);
  }

  std::optional<sha1_digest>
  read (const std::string &name, const fs::file_stat &st)
  {
    if (!ready)
      return {};
    bind (lookup, name, st);
    std::optional<sha1_digest> result;
    if (sqlite3_step (lookup) == SQLITE_ROW
        && sqlite3_column_bytes (lookup, 0) == 20)
      {
        auto bytes = static_cast<const unsigned char *> (
            sqlite3_column_blob (lookup, 0));
        if (bytes)
          std::copy_n (bytes, 20, result.emplace ().begin ());
      }
    sqlite3_reset (lookup);
    return result;
  }

  void
  record (const std::string &name, const fs::file_stat &st,
          const sha1_digest &hash, bool changed)
  {
    if (!ready)
      return;
    if (changed)
      {
        bind (save, name, st);
        sqlite3_bind_blob (save, 4, hash.data (),
                           static_cast<int> (hash.size ()), SQLITE_TRANSIENT);
        ready = sqlite3_step (save) == SQLITE_DONE;
        sqlite3_reset (save);
      }
    sqlite3_bind_text (seen, 1, name.c_str (), -1, SQLITE_TRANSIENT);
    ready = ready && sqlite3_step (seen) == SQLITE_DONE;
    sqlite3_reset (seen);
  }

  void
  commit ()
  {
    if (ready)
      exec ("DELETE FROM mods WHERE path NOT IN (SELECT path FROM "
            "seen);COMMIT;");
  }

private:
  bool
  exec (const char *sql)
  {
    return sqlite3_exec (db, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
  }

  bool
  prepare (sqlite3_stmt **statement, const char *sql)
  {
    return sqlite3_prepare_v2 (db, sql, -1, statement, nullptr) == SQLITE_OK;
  }

  static void
  bind (sqlite3_stmt *stmt, const std::string &name, const fs::file_stat &st)
  {
    sqlite3_bind_text (stmt, 1, name.c_str (), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64 (stmt, 2, static_cast<sqlite3_int64> (st.size));
    sqlite3_bind_int64 (stmt, 3, st.mtime);
  }

  sqlite3 *db = nullptr;
  sqlite3_stmt *lookup = nullptr, *save = nullptr, *seen = nullptr;
  bool ready = false;
};

bool
regular (const fs::path &path)
{
  std::error_code ec;
  return !fs::stat (path).is_link
         && std::filesystem::is_regular_file (path, ec);
}

bool
under_root (const paths &roots, const fs::path &root, const fs::path &file)
{
  if (file != file.lexically_normal ()
      || std::find (roots.begin (), roots.end (), root) == roots.end ())
    return false;
  for (auto p = file; p != root; p = p.parent_path ())
    if (p.empty () || p == p.parent_path () || fs::stat (p).is_link)
      return false;
  return !fs::stat (root).is_link;
}

bool
managed (const paths &roots, const fs::path &file)
{
  auto dir = file.parent_path ();
  auto root = dir.parent_path ();
  if (resource_index::is_mod (file))
    {
      if (std::find (roots.begin (), roots.end (), root) == roots.end ()
          && root.parent_path ().filename () == "versions")
        root = root.parent_path ().parent_path ();
    }
  else if (root.filename () == "objects"
           && root.parent_path ().filename () == "assets"
           && parse_sha1 (path_to_utf8 (file.filename ()))
           && dir.filename () == path_to_utf8 (file.filename ()).substr (0, 2))
    root = root.parent_path ().parent_path ();
  else
    return false;
  return under_root (roots, root, file);
}

// Loader edits copy staged JARs on commit. Keep this cache independent of
// installed mods, even when hard links are enabled for the final files.
bool
loader_stage (const paths &folders, const fs::path &file)
{
  auto edit = file.parent_path ().parent_path ().parent_path ();
  auto cache = edit.parent_path ();
  return edit.filename () == "loader-edit" && cache.filename () == ".blb-cache"
         && resource_index::is_mod (file)
         && under_root (folders, cache.parent_path (), file);
}

bool
mod_destination (const paths &folders, const fs::path &file)
{
  if (resource_index::is_mod (file))
    return managed (folders, file) || loader_stage (folders, file);

  // Updates download into a sibling of mods, then move into place on commit.
  auto fresh = file.parent_path ();
  auto stage = fresh.parent_path ();
  return fresh.filename () == "new"
         && path_to_utf8 (stage.filename ()).starts_with (".blb-mod-update")
         && !fs::stat (stage).is_link && !fs::stat (fresh).is_link
         && !fs::stat (file).is_link
         && managed (folders,
                     stage.parent_path () / "mods" / file.filename ());
}

void
add_mod (locations &mods, const sha1_digest &hash, const fs::path &path)
{
  auto &entries = mods[hash];
  if (std::find (entries.begin (), entries.end (), path) == entries.end ())
    entries.push_back (path);
}

bool
matches (const fs::path &path, const sha1_digest &hash,
         cancellation_token token)
{
  if (token.is_cancelled () || !regular (path))
    return false;
  auto actual = sha1_file (path, token);
  return actual && *actual == hash;
}

bool
identical (const fs::path &a, const fs::path &b, cancellation_token token)
{
  auto left = fs::native_file::open (a, fs::native_file::mode::read);
  auto right = fs::native_file::open (b, fs::native_file::mode::read);
  if (!left || !right)
    return false;
  std::array<char, 32768> x, y;
  while (!token.is_cancelled ())
    {
      auto n = left->read (x.data (), x.size ());
      auto m = right->read (y.data (), y.size ());
      if (!n || !m || *n != *m
          || !std::equal (x.begin (), x.begin () + *n, y.begin ()))
        return false;
      if (*n == 0)
        return true;
    }
  return false;
}

void
find_duplicates (const locations &groups, bool verified, reuse_preview &out,
                 cancellation_token token)
{
  for (const auto &[hash, files] : groups)
    {
      if (token.is_cancelled ())
        return;
      if (files.size () < 2)
        continue;
      // Prefer a file that already has links as the source, so a lone
      // independent copy can still be merged into an existing linked set.
      paths sources;
      auto ordered = files;
      auto independent = std::stable_partition (
          ordered.begin (), ordered.end (),
          [] (const auto &p)
            {
              std::error_code ec;
              auto count = std::filesystem::hard_link_count (p, ec);
              return !ec && count > 1;
            });
      if (independent == ordered.end ())
        continue;
      for (const auto &file : ordered)
        {
          if (token.is_cancelled ())
            return;
          // Mod previews already hashed the JARs. Asset filenames are only hints.
          if (!verified && !matches (file, hash, token))
            continue;
          auto it = std::find_if (sources.begin (), sources.end (),
                                  [&] (const auto &s)
                                    { return fs::same_volume (s, file); });
          if (it == sources.end ())
            {
              sources.push_back (file);
              continue;
            }
          std::error_code ec;
          if (fs::same_file (*it, file)
              || std::filesystem::hard_link_count (file, ec) != 1)
            continue;
          auto size = fs::stat (file).size;
          out.duplicates.push_back ({ *it, file, hash, size });
          out.bytes += size;
        }
    }
}
}

resource_index &
resource_index::shared ()
{
  static resource_index index;
  return index;
}

void
resource_index::configure (paths roots, bool link_mods)
{
  paths normalized;
  for (auto &root : roots)
    {
      if (root.empty ())
        continue;
      root = fs::absolute (root).lexically_normal ();
      if (!root.has_filename () && root != root.root_path ())
        root = root.parent_path ();
      if (std::find (normalized.begin (), normalized.end (), root)
          == normalized.end ())
        normalized.push_back (std::move (root));
    }
  std::lock_guard lock (m_mutex);
  if (m_roots != normalized)
    {
      m_mods.clear ();
      m_recent.clear ();
    }
  m_roots = std::move (normalized);
  m_link_mods = link_mods;
}

paths
resource_index::roots () const
{
  std::lock_guard lock (m_mutex);
  return m_roots;
}

bool
resource_index::is_mod (const fs::path &file)
{
  if (file.parent_path ().filename () != "mods")
    return false;
  auto name = to_lower (path_to_utf8 (file.filename ()));
  return name.ends_with (".jar") || name.ends_with (".jar.disabled");
}

paths
resource_index::candidates (const sha1_digest &hash,
                            const fs::path &target) const
{
  paths files;
  {
    std::lock_guard lock (m_mutex);
    auto it = m_mods.find (hash);
    if (it != m_mods.end ())
      files = it->second;
  }
  if (links_enabled ())
    std::stable_partition (files.begin (), files.end (), [&] (const auto &p)
                             { return fs::same_volume (p, target); });
  return files;
}

result<void>
resource_index::copy_mod (const fs::path &source, const fs::path &target)
{
  if (!links_enabled () || !is_mod (target) || !regular (source))
    return fs::copy_file (source, target);
  auto allowed = roots ();
  if (!managed (allowed, fs::absolute (target)))
    return fs::copy_file (source, target);

  // A duplicate instance already has a trusted source. Never link directly
  // to an external file (for example, one in the user's Downloads folder).
  if (is_mod (source) && managed (allowed, fs::absolute (source)))
    {
      BLB_TRY (fs::link_or_copy (source, target));
      return ok ();
    }

  BLB_TRY (fs::copy_file (source, target));
  extracted_mod (target);
  return ok ();
}

void
resource_index::extracted_mod (const fs::path &file, cancellation_token token)
{
  if (!links_enabled () || !is_mod (file) || token.is_cancelled ())
    return;
  auto path = fs::absolute (file);
  auto folders = roots ();
  if (!managed (folders, path) || !regular (path))
    return;
  auto hash = sha1_file (path, token);
  if (!hash)
    return;

  // Compare the newly written file byte for byte just as for a manual merge.
  // A failed link leaves the installed copy intact.
  for (const auto &source : candidates (*hash, path))
    {
      if (token.is_cancelled ())
        return;
      if (fs::same_file (source, path) || !fs::same_volume (source, path))
        continue;
      if (link_duplicate ({ source, path, *hash, fs::stat (path).size },
                          folders, token))
        break;
    }
  remember (path, *hash);
}

void
resource_index::remember (const fs::path &file, const sha1_digest &hash)
{
  if (!is_mod (file))
    return;
  auto path = fs::absolute (file).lexically_normal ();
  auto allowed = roots ();
  if (!managed (allowed, path))
    return;
  std::lock_guard lock (m_mutex);
  if (allowed != m_roots)
    return;
  add_mod (m_mods, hash, path);
  m_recent.insert_or_assign (path, hash);
}

bool
resource_index::reuse_mod (const fs::path &target, const sha1_digest &expected,
                           std::int64_t size, cancellation_token token)
{
  auto allowed = roots ();
  auto destination = fs::absolute (target);
  if (token.is_cancelled () || !mod_destination (allowed, destination))
    return false;
  auto st = fs::stat (target);
  if (st.exists && (size < 0 || st.size == static_cast<std::uint64_t> (size))
      && matches (target, expected, token))
    {
      remember (target, expected);
      return true;
    }
  bool link = links_enabled () && !loader_stage (allowed, destination);
  for (const auto &source : candidates (expected, target))
    {
      if (token.is_cancelled ())
        break;
      if (!managed (allowed, source)
          || (size >= 0
              && fs::stat (source).size != static_cast<std::uint64_t> (size)))
        continue;
      if (fs::same_file (source, target))
        continue;
      // Verify the staged result, including copies across volumes, before publication.
      auto temp = fs::temp_sibling (target);
      if (!regular (source)
          || !(link ? bool (fs::link_or_copy (source, temp))
                    : bool (fs::copy_file (source, temp))))
        continue;
      if ((size < 0
           || fs::stat (temp).size == static_cast<std::uint64_t> (size))
          && matches (temp, expected, token) && !token.is_cancelled ()
          && managed (allowed, source)
          && mod_destination (allowed, destination) && allowed == roots ()
          && (!link || links_enabled ()) && fs::rename_file (temp, target))
        {
          remember (target, expected);
          return true;
        }
      (void)fs::remove_file (temp);
    }
  return false;
}

reuse_preview
resource_index::scan (const fs::path &database, bool preview,
                      cancellation_token token)
{
  std::lock_guard scan_lock (m_scan_mutex);
  paths folders;
  {
    std::lock_guard lock (m_mutex);
    folders = m_roots;
    m_recent.clear ();
  }
  const bool compare_mods = preview && links_enabled ();
  locations mods, assets;
  digest_cache cache (database);
  auto scan_mods = [&] (const fs::path &dir)
    {
      if (fs::stat (dir).is_link)
        return;
      for (const auto &[name, st] : fs::list_directory (dir))
        {
          if (token.is_cancelled ())
            return;
          auto file = dir / path_from_utf8 (name);
          if (st.is_directory || st.is_link || !is_mod (file)
              || !regular (file))
            continue;
          auto key = path_to_utf8 (file);
          auto digest = cache.read (key, st);
          bool changed = !digest || compare_mods;
          if (changed)
            {
              auto hash = sha1_file (file, token);
              auto now = fs::stat (file);
              if (!hash || st.size != now.size || st.mtime != now.mtime
                  || now.is_link)
                continue;
              digest = *hash;
            }
          cache.record (key, st, *digest, changed);
          mods[*digest].push_back (file);
        }
    };

  for (const auto &root : folders)
    {
      if (token.is_cancelled ())
        return {};
      auto st_root = fs::stat (root);
      if (!st_root.is_directory || st_root.is_link)
        continue;
      scan_mods (root / "mods");
      auto versions = root / "versions";
      if (!fs::stat (versions).is_link)
        for (const auto &[id, st] : fs::list_directory (versions))
          if (st.is_directory && !st.is_link && !token.is_cancelled ())
            scan_mods (versions / path_from_utf8 (id) / "mods");
      // Asset hashes already encode the exact relative path. Normal installs
      // probe it directly. Only a manual comparison needs to walk the trees.
      auto objects = root / "assets" / "objects";
      if (!preview || folders.size () < 2 || fs::stat (root / "assets").is_link
          || fs::stat (objects).is_link)
        continue;
      for (const auto &[prefix, dir] : fs::list_directory (objects))
        {
          if (token.is_cancelled ())
            return {};
          if (!dir.is_directory || dir.is_link || prefix.size () != 2)
            continue;
          auto subdir = objects / path_from_utf8 (prefix);
          for (const auto &[name, st] : fs::list_directory (subdir))
            {
              if (token.is_cancelled ())
                return {};
              if (!st.is_directory && !st.is_link && name.starts_with (prefix))
                if (auto digest = parse_sha1 (name))
                  assets[*digest].push_back (subdir / path_from_utf8 (name));
            }
        }
    }
  if (token.is_cancelled ())
    return {};
  cache.commit ();
  reuse_preview result;
  if (preview)
    {
      find_duplicates (assets, false, result, token);
      if (compare_mods && links_enabled ())
        find_duplicates (mods, true, result, token);
    }
  {
    std::lock_guard lock (m_mutex);
    if (folders != m_roots || token.is_cancelled ())
      return {};
    // A download may have finished after its directory was enumerated.
    for (const auto &[file, hash] : m_recent)
      add_mod (mods, hash, file);
    m_recent.clear ();
    m_mods.swap (mods);
  }
  return result;
}

std::size_t
resource_index::optimize (const reuse_preview &plan, cancellation_token token)
{
  std::size_t linked = 0;
  auto folders = roots ();
  for (const auto &item : plan.duplicates)
    {
      if (token.is_cancelled () || folders != roots ())
        break;
      if (link_duplicate (item, folders, token))
        ++linked;
    }
  return linked;
}

bool
resource_index::link_duplicate (const duplicate_resource &item,
                                const paths &folders,
                                cancellation_token token) const
{
  const auto &from = item.source;
  const auto &to = item.target;
  std::error_code ec;
  auto before = fs::stat (to);
  const bool mod = is_mod (to);
  if (mod != is_mod (from) || (mod && !links_enabled ())
      || (!mod
          && (parse_sha1 (path_to_utf8 (from.filename ())) != item.hash
              || parse_sha1 (path_to_utf8 (to.filename ())) != item.hash))
      || !managed (folders, from) || !managed (folders, to) || !regular (to)
      || before.size != item.size
      || std::filesystem::hard_link_count (to, ec) != 1
      || fs::same_file (from, to) || !matches (from, item.hash, token))
    return false;

  // Never copy on a failed optimization. A changed or missing target
  // must be left alone even if the user confirmed an earlier preview.
  auto temp = fs::temp_sibling (to);
  std::filesystem::create_hard_link (from, temp, ec);
  if (ec)
    return false;
  if (identical (temp, to, token) && !token.is_cancelled ())
    {
      auto now = fs::stat (to);
      if (now.exists && !now.is_link && before.mtime == now.mtime
          && managed (folders, to) && managed (folders, from)
          && fs::same_file (from, temp)
          && std::filesystem::hard_link_count (to, ec) == 1
          && before.size == now.size && folders == roots ()
          && (!mod || links_enabled ()) && !token.is_cancelled ()
          && fs::rename_file (temp, to))
        return true;
    }
  (void)fs::remove_file (temp);
  return false;
}
}
