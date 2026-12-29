#include <core/java/java_requirement.hpp>

#include <cstdio>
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

blb::java::java_installation
installed (int major, blb::cpu_arch arch)
{
  blb::java::java_installation j;
  j.major = major;
  j.arch = arch;
  j.version = std::to_string (major) + ".0.0";
  return j;
}

}

int
main ()
{
  const auto host = blb::current_platform ().arch;

  // Real Mojang legacy metadata: 1.12.2 / 1.16.5 use jre-legacy major 8 and
  // main class net.minecraft.client.main.Main (no LaunchWrapper library).
  blb::meta::version legacy;
  legacy.id = "1.12.2";
  legacy.main_class = "net.minecraft.client.main.Main";
  blb::meta::java_version_ref ref;
  ref.component = "jre-legacy";
  ref.major_version = 8;
  legacy.java_version = ref;
  auto req = blb::java::requirement_for (legacy);
  check (req.min_major == 8, "legacy minimum remains 8");
  check (req.preferred_major == 8, "legacy preferred remains 8");
  check (req.max_major == 8, "legacy explicit major 8 gets upper bound 8");
  check (req.component == "jre-legacy", "legacy component preserved");

  auto java21 = installed (21, host);
  auto java17 = installed (17, host);
  auto java8 = installed (8, host);
  check (!blb::java::satisfies (java21, req), "Java 21 no longer satisfies legacy Minecraft");
  check (!blb::java::satisfies (java17, req), "Java 17 no longer satisfies legacy Minecraft");
  check (blb::java::satisfies (java8, req), "Java 8 still satisfies legacy Minecraft");

  std::vector<blb::java::java_installation> onlyNewer { java21, java17 };
  check (!blb::java::select_java (onlyNewer, req).has_value (),
         "selection fails with only newer JVMs so resolve_java downloads jre-legacy");
  std::vector<blb::java::java_installation> mixed { java21, java8, java17 };
  auto picked = blb::java::select_java (mixed, req);
  check (picked.has_value () && picked->major == 8, "selection picks Java 8 when available");

  // Explicit metadata without a component name is still pinned to legacy 8.
  blb::meta::version bare = legacy;
  bare.java_version->component.clear ();
  auto bare_req = blb::java::requirement_for (bare);
  check (bare_req.max_major == 8, "legacy cap does not depend on component spelling");
  check (!blb::java::satisfies (java17, bare_req), "bare legacy metadata rejects newer JVM");

  // Modern explicit metadata must keep accepting newer runtimes.
  blb::meta::version modern;
  modern.id = "1.20.1";
  modern.main_class = "net.minecraft.client.main.Main";
  blb::meta::java_version_ref modern_ref;
  modern_ref.component = "java-runtime-gamma";
  modern_ref.major_version = 17;
  modern.java_version = modern_ref;
  auto modern_req = blb::java::requirement_for (modern);
  check (modern_req.min_major == 17 && modern_req.max_major == 0,
         "modern metadata remains open-ended above its minimum");
  check (blb::java::satisfies (java17, modern_req), "Java 17 satisfies modern metadata");
  check (blb::java::satisfies (java21, modern_req), "Java 21 still satisfies modern metadata");
  check (!blb::java::satisfies (installed (16, host), modern_req), "Java 16 is too old for modern metadata");

  if (failures != 0)
    return 1;
  std::printf ("all java requirement checks passed\n");
  return 0;
}
