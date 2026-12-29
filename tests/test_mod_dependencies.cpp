#include <core/base/zip.hpp>
#include <core/modpack/mods.hpp>

#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace blb = b_launcher_base;

namespace
{

int failures = 0;

void
check (bool condition, const char *what)
{
  if (!condition)
    {
      std::fprintf (stderr, "FAIL: %s\n", what);
      ++failures;
    }
}

bool
write_jar (const std::filesystem::path &path,
           std::initializer_list<std::pair<const char *, std::string>> entries)
{
  auto zip = blb::zip_writer::create (path);
  if (!zip)
    return false;
  for (const auto &[name, data] : entries)
    if (!zip->add_buffer (name, data))
      return false;
  return static_cast<bool> (zip->close ());
}

const blb::modpack::mod_dependency *
dependency (const blb::modpack::mod_info &mod, const std::string &id)
{
  for (const auto &d : mod.dependencies)
    if (d.id == id)
      return &d;
  return nullptr;
}

}

int
main ()
{
  auto dir = std::filesystem::temp_directory_path () / "blb-test-mod-deps";
  std::error_code ec;
  std::filesystem::remove_all (dir, ec);
  std::filesystem::create_directories (dir, ec);

  // Fabric: alternatives are OR-ed; the second predicate must be honoured.
  {
    auto path = dir / "fabric-example.jar";
    bool written = write_jar (path,
      { { "fabric.mod.json",
          R"({"schemaVersion":1,"id":"examplemod","version":"1.0.0","depends":{"geckolib":["<4.4.0",">=4.4.1"],"cloth-config":">=11.0.0","empty":[]}})" } });
    check (written, "fabric test jar written");
    auto mod = blb::modpack::read_mod (path);
    check (static_cast<bool> (mod), "fabric mod read");
    if (mod)
      {
        auto *gecko = dependency (*mod, "geckolib");
        check (gecko != nullptr, "fabric array dependency present");
        if (gecko)
          {
            check (gecko->version == "<4.4.0 || >=4.4.1", "fabric alternatives joined with ||");
            check (gecko->required, "fabric depends entry is required");
            check (blb::modpack::version_in_range ("4.4.0", gecko->version) == false,
                   "fabric range gap is reported as conflict");
            check (blb::modpack::version_in_range ("4.4.1", gecko->version),
                   "fabric second alternative is accepted");
            check (blb::modpack::version_in_range ("4.3.9", gecko->version),
                   "fabric first alternative is accepted");
          }
        auto *cloth = dependency (*mod, "cloth-config");
        check (cloth != nullptr && cloth->version == ">=11.0.0", "fabric string predicate unchanged");
        auto *empty = dependency (*mod, "empty");
        check (empty != nullptr && empty->version.empty (), "fabric empty array means unconstrained");
        check (empty != nullptr && blb::modpack::version_in_range ("1.0.0", empty->version),
               "fabric empty array accepts any version");
      }
  }

  // Quilt: versions may be an array or a single string.
  {
    auto path = dir / "quilt-example.jar";
    bool written = write_jar (path,
      { { "quilt.mod.json",
          R"({"schema_version":1,"quilt_loader":{"id":"quiltmod","version":"1.0.0","metadata":{"name":"Quilt Mod"},"depends":[{"id":"qsl","versions":["<1.0.0",">=2.0.0"]},{"id":"quilted_fabric_api","versions":">=7.0.0"},{"id":"optional_mod","versions":[">=3.0.0"],"optional":true}]}})" } });
    check (written, "quilt test jar written");
    auto mod = blb::modpack::read_mod (path);
    check (static_cast<bool> (mod), "quilt mod read");
    if (mod)
      {
        auto *qsl = dependency (*mod, "qsl");
        check (qsl != nullptr, "quilt array dependency present");
        if (qsl)
          {
            check (qsl->version == "<1.0.0 || >=2.0.0", "quilt versions array joined with ||");
            check (qsl->required, "quilt dependency required by default");
            check (blb::modpack::version_in_range ("1.5.0", qsl->version) == false,
                   "quilt versions array no longer drops constraint");
            check (blb::modpack::version_in_range ("2.1.0", qsl->version),
                   "quilt second alternative is accepted");
          }
        auto *qfa = dependency (*mod, "quilted_fabric_api");
        check (qfa != nullptr && qfa->version == ">=7.0.0", "quilt single string predicate unchanged");
        auto *opt = dependency (*mod, "optional_mod");
        check (opt != nullptr && !opt->required, "quilt optional flag preserved");
        check (opt != nullptr && opt->version == ">=3.0.0", "quilt optional array keeps alternatives");
      }
  }

  std::filesystem::remove_all (dir, ec);
  if (failures != 0)
    return 1;
  std::printf ("all mod dependency checks passed\n");
  return 0;
}
