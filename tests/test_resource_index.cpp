#include <core/base/strings.hpp>
#include <core/installer/object_import.hpp>
#include <core/installer/resource_index.hpp>

#include <array>
#include <iostream>
#include <stdexcept>

using namespace b_launcher_base;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error (std::to_string (__LINE__) + ": " #expr); } while (false)

namespace
{
struct sandbox
{
  fs::path dir = std::filesystem::temp_directory_path () / ("blb-reuse-" + random_bytes_hex (12));
  sandbox () { CHECK (std::filesystem::create_directory (dir)); }
  ~sandbox () { (void)fs::remove_all (dir); }
};

bool
can_link (const fs::path &root)
{
  auto a = root / "link-source", b = root / "link-test";
  CHECK (fs::write_file (a, "probe"));
  std::error_code ec;
  std::filesystem::create_hard_link (a, b, ec);
  if (ec)
    std::cout << "Hard links unavailable, testing copy fallback and safe skip: "
              << ec.message () << '\n';
  return !ec;
}

void
test_mods (const fs::path &dir, bool links)
{
  install::resource_index index;
  auto a = dir / "first", b = dir / "second";
  auto db = dir / "cache" / "resources.sqlite";
  auto original = a / "versions" / "one" / "mods" / "a.jar.disabled";
  auto copy = b / "mods" / "renamed.jar";
  auto hash = sha1::digest ("contents");
  CHECK (fs::write_file (original, "contents"));
  CHECK (fs::write_file (a / "config" / "wrong.jar", "ignore"));
  index.configure ({ a / "", b }, false);
  index.scan (db, false);
  CHECK (fs::stat (db).size > 0);
  CHECK (!index.reuse_mod (copy, sha1::digest ("ignore"), -1));
  CHECK (!index.reuse_mod (copy, hash, 12));
  CHECK (index.reuse_mod (copy, hash, 8));
  CHECK (!fs::same_file (original, copy));
  CHECK (*fs::read_file (copy) == "contents");
  CHECK (index.scan (db, true).duplicates.empty ());

  index.configure ({ a, b }, true);
  auto plan = index.scan (db, true);
  CHECK (plan.duplicates.size () == 1 && plan.bytes == 8);
  CHECK (!fs::same_file (original, copy));
  CHECK (fs::write_file_atomic (copy, "modified"));
  CHECK (index.optimize (plan) == 0);
  CHECK (*fs::read_file (copy) == "modified");
  CHECK (fs::write_file_atomic (copy, "contents"));
  plan = index.scan (db, true);
  cancellation_source cancel;
  cancel.cancel ();
  CHECK (!index.reuse_mod (b / "mods" / "cancel.jar", hash, -1, cancel.token ()));
  CHECK (index.optimize (plan, cancel.token ()) == 0);
  CHECK (index.optimize (plan) == (links ? 1u : 0u));
  CHECK (fs::same_file (original, copy) == links);
  CHECK (index.optimize (plan) == 0);
  CHECK (index.scan (db, true).duplicates.empty () == links);

  // Replacement of one name must leave all other names intact.
  CHECK (fs::write_file_atomic (copy, "new data"));
  CHECK (*fs::read_file (original) == "contents");
  auto staged = b / ".blb-mod-update-123" / "new" / "dependency.jar";
  CHECK (index.reuse_mod (staged, hash, -1));
  CHECK (fs::same_file (original, staged) == links);
  CHECK (*fs::read_file (staged) == "contents");
  CHECK (fs::remove_file (original));
  CHECK (!index.reuse_mod (copy, hash, -1));
  CHECK (*fs::read_file (copy) == "new data");
  index.scan (db, false);
  CHECK (!index.reuse_mod (original, hash, -1));
  CHECK (index.reuse_mod (original, sha1::digest ("new data"), -1));
  CHECK (fs::same_file (original, copy) == links);
  index.configure ({ a }, false);
  CHECK (fs::remove_file (original));
  index.scan (db, false);
  CHECK (!index.reuse_mod (original, sha1::digest ("new data"), -1));

  // Invalid cache must not prevent indexing or authorize arbitrary paths.
  CHECK (fs::write_file_atomic (db, "invalid"));
  index.configure ({ a, b }, false);
  index.scan (db, false);
  CHECK (index.reuse_mod (original, sha1::digest ("new data"), -1));
  CHECK (!fs::same_file (original, copy));

  // Simulate stale entries for files replaced between refreshes.
  CHECK (fs::write_file_atomic (original, "replaced"));
  CHECK (fs::write_file_atomic (copy, "replaced"));
  auto intact = b / "mods" / "unchanged.jar";
  CHECK (fs::write_file (intact, "keep me"));
  CHECK (!index.reuse_mod (intact, sha1::digest ("new data"), 8));
  CHECK (*fs::read_file (intact) == "keep me");
  for (const auto &[name, st] : fs::list_directory (intact.parent_path ()))
    CHECK (!name.ends_with (".part"));
}

void
test_downloads (const fs::path &dir)
{
  auto &index = install::resource_index::shared ();
  auto a = dir / "source", b = dir / "destination";
  index.configure ({ a, b }, false);
  auto file = a / "versions" / "one" / "mods" / "existing.jar";
  CHECK (fs::write_file (file, "local mod"));
  index.scan ({}, false);
  net::download_task mod;
  mod.target = b / "versions" / "other" / "mods" / "renamed.jar.disabled";
  mod.sha1 = sha1::digest ("local mod");
  mod.size = 9;
  mod.urls = { "invalid-scheme://unused" };
  auto staged = mod;
  staged.target = b / ".blb-mod-update" / "new" / "other.jar";
  staged.staged_mod = true;
  auto bad = mod;
  bad.target = b / "mods" / "bad.jar";
  bad.sha1.reset ();
  net::download_options options;
  options.retries = 0;
  net::download_client downloader (options);
  std::array batch { mod, bad, staged };
  auto report = downloader.run (batch);
  CHECK (report.succeeded == 2 && report.bytes == 0);
  CHECK (report.failures.size () == 1 && report.failures[0].index == 1);
  CHECK (*fs::read_file (mod.target) == "local mod");
  CHECK (*fs::read_file (staged.target) == "local mod");
  CHECK (!fs::same_file (mod.target, file));
  CHECK (!fs::exists (bad.target));
  CHECK (fs::remove_file (file));
  CHECK (fs::remove_file (staged.target));
  CHECK (downloader.run ({ &staged, 1 }).ok ());
  CHECK (*fs::read_file (staged.target) == "local mod");
  index.configure ({}, false);
}

void
test_assets (const fs::path &dir, bool links)
{
  auto &index = install::resource_index::shared ();
  auto a = dir / "a", b = dir / "b";
  index.configure ({ a, b }, false);
  install::planned_file f;
  f.kind = install::file_kind::asset;
  f.sha1 = sha1::digest ("asset");
  auto hex = to_hex (*f.sha1);
  f.relative = "assets/objects/" + hex.substr (0, 2) + "/" + hex;
  f.target = b / f.relative;
  f.size = 5;
  auto source = a / f.relative;
  std::array<std::size_t, 1> missing { 0 };
  thread_pool pool (2);
  auto run = [&] {
    return install::import_local_objects ({ &f, 1 }, missing, {}, false, &pool);
  };
  CHECK (fs::write_file (source, "wrong"));
  CHECK (run ().remaining.size () == 1);
  CHECK (fs::write_file (source, "asset"));
  auto report = run ();
  CHECK (report.remaining.empty ());
  CHECK (links ? report.linked == 1 : report.copied == 1);
  CHECK (fs::same_file (source, f.target) == links);
  CHECK (*fs::read_file (f.target) == "asset");
  CHECK (fs::write_file_atomic (f.target, "asset"));
  auto plan = index.scan ({}, true);
  CHECK (plan.duplicates.size () == 1 && plan.bytes == 5);
  index.configure ({ b }, false);
  CHECK (index.optimize (plan) == 0);
  index.configure ({ a, b }, false);
  CHECK (index.optimize (plan) == (links ? 1u : 0u));
  CHECK (fs::same_file (source, f.target) == links);
  CHECK (*fs::read_file (f.target) == "asset");
  f.kind = install::file_kind::asset_index;
  f.relative = "assets/indexes/42.json";
  source = a / f.relative;
  f.target = b / f.relative;
  CHECK (fs::write_file (source, "asset"));
  CHECK (run ().copied == 1);
  CHECK (!fs::same_file (source, f.target));
  CHECK (*fs::read_file (f.target) == "asset");
  index.configure ({}, false);
}
}

int
main ()
{
  try
    {
      sandbox temp;
      bool links = can_link (temp.dir);
      test_mods (temp.dir, links);
      test_assets (temp.dir, links);
      test_downloads (temp.dir);
      std::cout << "Resource reuse tests passed\n";
      return 0;
    }
  catch (const std::exception &e)
    {
      std::cerr << "Resource reuse check failed: " << e.what () << '\n';
      return 1;
    }
}
