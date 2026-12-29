#include <core/modpack/modpack_impl.hpp>

#include <iostream>
#include <string>

namespace blb = b_launcher_base;

namespace
{

int failures = 0;

void
check (bool condition, const char *what)
{
  if (!condition)
    {
      std::cerr << "FAIL: " << what << '\n';
      ++failures;
    }
}

blb::modpack::detail::remote_file
fallback (int id, const std::string &name)
{
  nlohmann::json file { { "id", id },
                        { "fileName", name },
                        { "downloadUrl", "" } };
  return blb::modpack::detail::curseforge_remote_file (file);
}

}

int
main ()
{
  // File IDs below 1000 in the remainder must keep the leading zeroes on ForgeCDN.
  auto low = fallback (1005, "example-mod 1.0.jar");
  check (low.url == "https://edge.forgecdn.net/files/1/005/example-mod%201.0.jar",
         "id 1005 uses /files/1/005/");
  check (low.file_name == "example-mod 1.0.jar", "file name is preserved");

  auto zero = fallback (1000, "a.jar");
  check (zero.url == "https://edge.forgecdn.net/files/1/000/a.jar",
         "remainder zero is padded to 000");

  auto tiny = fallback (7, "a.jar");
  check (tiny.url == "https://edge.forgecdn.net/files/0/007/a.jar",
         "single digit remainder is padded to 007");

  auto wide = fallback (12345, "b.jar");
  check (wide.url == "https://edge.forgecdn.net/files/12/345/b.jar",
         "three digit remainder is unchanged");

  auto large = fallback (123456789, "c.jar");
  check (large.url == "https://edge.forgecdn.net/files/123456/789/c.jar",
         "large id keeps quotient and padded remainder");

  // An explicit API download URL always wins over the CDN fallback.
  nlohmann::json explicit_file { { "id", 1005 },
                                 { "fileName", "x.jar" },
                                 { "downloadUrl", "https://cdn.example/x.jar" } };
  auto direct = blb::modpack::detail::curseforge_remote_file (explicit_file);
  check (direct.url == "https://cdn.example/x.jar", "explicit URL is kept");

  if (failures != 0)
    return 1;
  std::cout << "all curseforge url checks passed\n";
  return 0;
}
