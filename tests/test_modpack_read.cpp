#include <core/modpack/modpack.hpp>

#include <cstdio>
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
      std::fprintf (stderr, "FAIL: %s\n", what);
      ++failures;
    }
}

std::string
manifest (const std::string &overrides_field)
{
  return std::string ("{\"manifestType\":\"minecraftModpack\",\"name\":\"t\",")
         + "\"version\":\"1.0\",\"minecraft\":{\"version\":\"1.20.1\"},"
         + "\"files\":[]," + overrides_field + "}";
}

std::string
overrides_of (const std::string &json)
{
  auto parsed = blb::modpack::parse_pack_index ("manifest.json", json);
  if (!parsed)
    {
      std::fprintf (stderr, "FAIL: parse error: %s\n", parsed.err ().message.c_str ());
      ++failures;
      return {};
    }
  if (parsed->overrides.size () != 1)
    return "<wrong count>";
  return parsed->overrides.front ();
}

}

int
main ()
{
  check (overrides_of (manifest ("\"overrides\":\"overrides\"")) == "overrides/",
         "plain directory gets one trailing slash");
  check (overrides_of (manifest ("\"overrides\":\"overrides/\"")) == "overrides/",
         "trailing slash is not doubled");
  check (overrides_of (manifest ("\"overrides\":\"overrides///\"")) == "overrides/",
         "redundant trailing slashes collapse");
  check (overrides_of (manifest ("\"overrides\":\"client-overrides/\"")) == "client-overrides/",
         "custom directory with trailing slash is normalized");
  check (overrides_of (manifest ("\"overrides\":\"extra//\"")) == "extra/",
         "custom directory with redundant slashes is normalized");
  check (overrides_of (manifest ("\"overrides\":\"\"")) == "overrides/",
         "empty value falls back to overrides/");
  check (overrides_of (manifest ("\"overrides\":\"/\"")) == "overrides/",
         "slash-only value falls back to overrides/");
  check (overrides_of (manifest ("\"name\":\"t\"")) == "overrides/",
         "missing field falls back to overrides/");

  if (failures != 0)
    return 1;
  std::printf ("all modpack read checks passed\n");
  return 0;
}
