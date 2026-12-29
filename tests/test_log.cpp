#include <core/base/log.hpp>

#include <atomic>
#include <cstdio>
#include <mutex>
#include <stdexcept>
#include <string>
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

}

int
main ()
{
  blb::log::set_level (blb::log::level::info);

  // A sink that logs again (once) must not deadlock on the registry mutex.
  {
    std::mutex seen_mutex;
    std::vector<std::string> seen;
    std::atomic<bool> nested { false };
    int id = blb::log::add_sink ([&] (const blb::log::record &entry) {
      bool log_again = false;
      {
        std::lock_guard lock (seen_mutex);
        seen.emplace_back (entry.message);
        log_again = entry.message == "outer" && !nested.exchange (true);
      }
      if (log_again)
        blb::log::write (blb::log::level::info, "test", "inner");
    });
    blb::log::write (blb::log::level::info, "test", "outer");
    blb::log::remove_sink (id);
    check (seen.size () == 2, "nested log reaches the sink twice");
    check (seen.size () >= 1 && seen[0] == "outer", "outer record delivered first");
    check (seen.size () >= 2 && seen[1] == "inner", "inner record delivered from callback");
  }

  // Adding and removing sinks from inside a callback must also be safe.
  {
    std::atomic<int> extra_calls { 0 };
    int extra_id = -1;
    int remover_id = -1;
    remover_id = blb::log::add_sink ([&] (const blb::log::record &entry) {
      if (entry.message != "trigger")
        return;
      extra_id = blb::log::add_sink ([&] (const blb::log::record &) { ++extra_calls; });
      blb::log::remove_sink (remover_id);
    });
    blb::log::write (blb::log::level::info, "test", "trigger");
    check (extra_id > 0, "sink can be added from callback");
    blb::log::write (blb::log::level::info, "test", "after");
    check (extra_calls.load () == 1, "new sink receives subsequent records");
    if (extra_id > 0)
      blb::log::remove_sink (extra_id);
  }

  // A throwing sink is isolated and later sinks still receive the record.
  {
    std::atomic<int> good_calls { 0 };
    int bad_id = blb::log::add_sink ([] (const blb::log::record &) {
      throw std::runtime_error ("sink failure");
    });
    int good_id = blb::log::add_sink ([&] (const blb::log::record &) { ++good_calls; });
    bool escaped = false;
    try
      {
        blb::log::write (blb::log::level::info, "test", "isolated");
      }
    catch (...)
      {
        escaped = true;
      }
    blb::log::remove_sink (bad_id);
    blb::log::remove_sink (good_id);
    check (!escaped, "sink exception does not escape write");
    check (good_calls.load () == 1, "later sink still receives record after throwing sink");
  }

  if (failures != 0)
    return 1;
  std::printf ("all log sink checks passed\n");
  return 0;
}
