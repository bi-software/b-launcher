#include <core/base/log.hpp>
#include <core/base/zip.hpp>
#include <core/modpack/modpack.hpp>
#include <core/modpack/mods.hpp>

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace blb = b_launcher_base;

namespace {

    int failures = 0;

    void check(bool condition, const char* label) {
        if (!condition) {
            std::fprintf(stderr, "FAIL [%s]\n", label);
            ++failures;
        }
    }

    std::string cfOverridesOf(const std::string& field) {
        std::string json = "{\"manifestType\":\"minecraftModpack\",\"name\":\"t\",\"version\":\"1.0\","
                           "\"minecraft\":{\"version\":\"1.20.1\"},\"files\":[]," +
                field + "}";
        auto parsed = blb::modpack::parse_pack_index("manifest.json", json);
        if (!parsed) {
            std::fprintf(stderr, "FAIL [parse_pack_index]: %s\n", parsed.err().message.c_str());
            ++failures;
            return {};
        }
        return parsed->overrides.size() == 1 ? parsed->overrides.front() : "<wrong count>";
    }

    bool writeJar(const std::filesystem::path& path,
                  std::initializer_list<std::pair<const char*, std::string>> entries) {
        auto zip = blb::zip_writer::create(path);
        if (!zip) return false;
        for (const auto& [name, data] : entries) {
            if (!zip->add_buffer(name, data)) return false;
        }
        return static_cast<bool>(zip->close());
    }

    const blb::modpack::mod_dependency* findDep(const blb::modpack::mod_info& mod, const std::string& id) {
        for (const auto& d : mod.dependencies) {
            if (d.id == id) return &d;
        }
        return nullptr;
    }

    void testLogSinkReentrancy() {
        blb::log::set_level(blb::log::level::info);

        // Nested logging from inside a sink must not deadlock.
        {
            std::mutex seenLock;
            std::vector<std::string> seen;
            std::atomic<bool> nested{false};
            int id = blb::log::add_sink([&](const blb::log::record& entry) {
                bool logAgain = false;
                {
                    std::lock_guard guard(seenLock);
                    seen.emplace_back(entry.message);
                    logAgain = entry.message == "outer" && !nested.exchange(true);
                }
                if (logAgain) {
                    blb::log::write(blb::log::level::info, "test", "inner");
                }
            });
            blb::log::write(blb::log::level::info, "test", "outer");
            blb::log::remove_sink(id);
            check(seen.size() == 2 && seen[0] == "outer" && seen[1] == "inner", "log_nested_write");
        }

        // Adding/removing sinks inside a callback must be safe.
        {
            std::atomic<int> extraCalls{0};
            int extraId = -1;
            int selfId = -1;
            selfId = blb::log::add_sink([&](const blb::log::record& entry) {
                if (entry.message != "trigger") return;
                extraId = blb::log::add_sink([&](const blb::log::record&) { ++extraCalls; });
                blb::log::remove_sink(selfId);
            });
            blb::log::write(blb::log::level::info, "test", "trigger");
            check(extraId > 0, "log_add_sink_in_callback");
            blb::log::write(blb::log::level::info, "test", "after");
            check(extraCalls.load() == 1, "log_new_sink_called");
            if (extraId > 0) blb::log::remove_sink(extraId);
        }

        // Exceptions thrown by a sink are isolated from callers and other sinks.
        {
            std::atomic<int> goodCalls{0};
            int badId = blb::log::add_sink([](const blb::log::record&) { throw std::runtime_error("boom"); });
            int goodId = blb::log::add_sink([&](const blb::log::record&) { ++goodCalls; });
            bool escaped = false;
            try {
                blb::log::write(blb::log::level::info, "test", "isolated");
            } catch (...) {
                escaped = true;
            }
            blb::log::remove_sink(badId);
            blb::log::remove_sink(goodId);
            check(!escaped && goodCalls.load() == 1, "log_sink_exception_isolated");
        }
    }

    void testCurseForgeOverrides() {
        check(cfOverridesOf("\"overrides\":\"overrides\"") == "overrides/", "cf_overrides_plain");
        check(cfOverridesOf("\"overrides\":\"overrides/\"") == "overrides/", "cf_overrides_trailing_slash");
        check(cfOverridesOf("\"overrides\":\"overrides///\"") == "overrides/", "cf_overrides_multi_slash");
        check(cfOverridesOf("\"overrides\":\"client-overrides/\"") == "client-overrides/", "cf_overrides_custom");
        check(cfOverridesOf("\"overrides\":\"extra\\\\\"") == "extra/", "cf_overrides_backslash");
        check(cfOverridesOf("\"overrides\":\"\"") == "overrides/", "cf_overrides_empty");
        check(cfOverridesOf("\"overrides\":\"/\"") == "overrides/", "cf_overrides_slash_only");
        check(cfOverridesOf("\"author\":\"a\"") == "overrides/", "cf_overrides_missing");
    }

    void testModDependencyArrays() {
        auto dir = std::filesystem::temp_directory_path() / "blb-test-core-fixes";
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);

        // Fabric alternatives array.
        {
            auto path = dir / "fabric.jar";
            check(writeJar(path,
                           {{"fabric.mod.json",
                             R"({"schemaVersion":1,"id":"ex","version":"1.0.0","depends":{"geckolib":["<4.4.0",">=4.4.1"],"cloth":">=11.0.0","empty":[]}})"}}),
                  "fabric_jar_written");
            auto mod = blb::modpack::read_mod(path);
            check(static_cast<bool>(mod), "fabric_mod_read");
            if (mod) {
                auto* gecko = findDep(*mod, "geckolib");
                check(gecko != nullptr && gecko->version == "<4.4.0 || >=4.4.1" && gecko->required,
                      "fabric_array_joined");
                if (gecko) {
                    check(!blb::modpack::version_in_range("4.4.0", gecko->version), "fabric_gap_rejected");
                    check(blb::modpack::version_in_range("4.3.9", gecko->version), "fabric_first_alt");
                    check(blb::modpack::version_in_range("4.4.1", gecko->version), "fabric_second_alt");
                }
                auto* cloth = findDep(*mod, "cloth");
                check(cloth != nullptr && cloth->version == ">=11.0.0", "fabric_string_unchanged");
                auto* empty = findDep(*mod, "empty");
                check(empty != nullptr && empty->version.empty() &&
                              blb::modpack::version_in_range("1.0.0", empty->version),
                      "fabric_empty_array");
            }
        }

        // Quilt versions array & optional flag.
        {
            auto path = dir / "quilt.jar";
            check(writeJar(path,
                           {{"quilt.mod.json",
                             R"({"schema_version":1,"quilt_loader":{"id":"qmod","version":"1.0.0","depends":[{"id":"qsl","versions":["<1.0.0",">=2.0.0"]},{"id":"qfa","versions":">=7.0.0"},{"id":"opt","versions":[">=3.0.0"],"optional":true}]}})"}}),
                  "quilt_jar_written");
            auto mod = blb::modpack::read_mod(path);
            check(static_cast<bool>(mod), "quilt_mod_read");
            if (mod) {
                auto* qsl = findDep(*mod, "qsl");
                check(qsl != nullptr && qsl->version == "<1.0.0 || >=2.0.0" && qsl->required, "quilt_array_joined");
                if (qsl) {
                    check(!blb::modpack::version_in_range("1.5.0", qsl->version), "quilt_gap_rejected");
                    check(blb::modpack::version_in_range("2.1.0", qsl->version), "quilt_second_alt");
                }
                auto* qfa = findDep(*mod, "qfa");
                check(qfa != nullptr && qfa->version == ">=7.0.0", "quilt_string_unchanged");
                auto* opt = findDep(*mod, "opt");
                check(opt != nullptr && !opt->required && opt->version == ">=3.0.0", "quilt_optional_array");
            }
        }

        std::filesystem::remove_all(dir, ec);
    }
}

int main() {
    testLogSinkReentrancy();
    testCurseForgeOverrides();
    testModDependencyArrays();
    if (failures != 0) {
        std::fprintf(stderr, "%d core fix test(s) failed\n", failures);
        return 1;
    }
    std::printf("All core fix tests passed.\n");
    return 0;
}
