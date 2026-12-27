#include "app/instances/ResourceReuse.h"
#include "app/system/Config.h"
#include "app/system/Platform.h"

#include <core/base/i18n.hpp>
#include <core/base/strings.hpp>
#include <core/base/zip.hpp>
#include <core/installer/game_installer.hpp>
#include <core/installer/object_import.hpp>
#include <core/installer/resource_index.hpp>
#include <core/instance/instance_manager.hpp>

#include "core/modpack/modpack_impl.hpp"

#include <array>
#include <iostream>
#include <stdexcept>
#include <thread>

using namespace b_launcher_base;

#define CHECK(expr) \
    do { \
        if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); \
    } while (false)

// Keep application-level scans and preferences inside the test sandbox.
namespace {
    fs::path cache;
    bool writable = true;
}
namespace Platform {
    fs::path cacheDirectory() {
        return cache;
    }
    fs::path userDirectory() {
        return cache;
    }
    void wakeMainLoop() {}
}
namespace Config {
    nlohmann::json& data() {
        static auto settings = nlohmann::json::object();
        return settings;
    }
    bool save() {
        return writable;
    }
}

namespace {
    struct sandbox {
        fs::path dir = std::filesystem::temp_directory_path() / ("blb-reuse-" + random_bytes_hex(12));
        sandbox() {
            CHECK(std::filesystem::create_directory(dir));
        }
        ~sandbox() {
            (void) fs::remove_all(dir);
        }
    };

    bool can_link(const fs::path& root) {
        auto a = root / "link-source", b = root / "link-test";
        CHECK(fs::write_file(a, "probe"));
        std::error_code ec;
        std::filesystem::create_hard_link(a, b, ec);
        if (ec) std::cout << "Hard links unavailable, testing copy fallback and safe skip: " << ec.message() << '\n';
        return !ec;
    }

    void test_mods(const fs::path& dir, bool links) {
        install::resource_index index;
        auto a = dir / "first", b = dir / "second";
        auto db = dir / "cache" / "resources.sqlite";
        auto original = a / "versions" / "one" / "mods" / "a.jar.disabled";
        auto copy = b / "mods" / "renamed.jar";
        auto hash = sha1::digest("contents");
        CHECK(fs::write_file(original, "contents"));
        CHECK(fs::write_file(a / "config" / "wrong.jar", "ignore"));
        index.configure({a / "", b, a, {}}, false);
        CHECK(index.roots().size() == 2);
        index.scan(db, false);
        CHECK(fs::stat(db).size > 0);
        CHECK(!index.reuse_mod(copy, sha1::digest("ignore"), -1));
        CHECK(!index.reuse_mod(copy, hash, 12));
        CHECK(index.reuse_mod(copy, hash, 8));
        CHECK(!fs::same_file(original, copy));
        CHECK(*fs::read_file(copy) == "contents");
        CHECK(index.scan(db, true).duplicates.empty());

        index.configure({a, b}, true);
        auto plan = index.scan(db, true);
        CHECK(plan.duplicates.size() == 1 && plan.bytes == 8);
        CHECK(!fs::same_file(original, copy));
        CHECK(fs::write_file_atomic(copy, "modified"));
        CHECK(index.optimize(plan) == 0);
        CHECK(*fs::read_file(copy) == "modified");
        CHECK(fs::write_file_atomic(copy, "contents"));
        plan = index.scan(db, true);
        cancellation_source cancel;
        cancel.cancel();
        CHECK(!index.reuse_mod(b / "mods" / "cancel.jar", hash, -1, cancel.token()));
        CHECK(index.optimize(plan, cancel.token()) == 0);
        CHECK(index.optimize(plan) == (links ? 1u : 0u));
        CHECK(fs::same_file(original, copy) == links);
        CHECK(index.optimize(plan) == 0);
        CHECK(index.scan(db, true).duplicates.empty() == links);

        // Replacement of one name must leave all other names intact.
        CHECK(fs::write_file_atomic(copy, "new data"));
        CHECK(*fs::read_file(original) == "contents");
        auto staged = b / ".blb-mod-update-123" / "new" / "dependency.jar";
        CHECK(index.reuse_mod(staged, hash, -1));
        CHECK(fs::same_file(original, staged) == links);
        CHECK(*fs::read_file(staged) == "contents");
        CHECK(fs::remove_file(original));
        CHECK(!index.reuse_mod(copy, hash, -1));
        CHECK(*fs::read_file(copy) == "new data");
        index.scan(db, false);
        CHECK(!index.reuse_mod(original, hash, -1));
        CHECK(index.reuse_mod(original, sha1::digest("new data"), -1));
        CHECK(fs::same_file(original, copy) == links);
        index.configure({a}, false);
        CHECK(fs::remove_file(original));
        index.scan(db, false);
        CHECK(!index.reuse_mod(original, sha1::digest("new data"), -1));

        // Invalid cache must not prevent indexing or authorize arbitrary paths.
        CHECK(fs::write_file_atomic(db, "invalid"));
        index.configure({a, b}, false);
        index.scan(db, false);
        CHECK(index.reuse_mod(original, sha1::digest("new data"), -1));
        CHECK(!fs::same_file(original, copy));

        // Simulate stale entries for files replaced between refreshes.
        CHECK(fs::write_file_atomic(original, "replaced"));
        CHECK(fs::write_file_atomic(copy, "replaced"));
        auto intact = b / "mods" / "unchanged.jar";
        CHECK(fs::write_file(intact, "keep me"));
        CHECK(!index.reuse_mod(intact, sha1::digest("new data"), 8));
        CHECK(*fs::read_file(intact) == "keep me");
        for (const auto& [name, st] : fs::list_directory(intact.parent_path()))
            CHECK(!name.ends_with(".part"));
    }

    void test_downloads(const fs::path& dir) {
        auto& index = install::resource_index::shared();
        auto a = dir / "source", b = dir / "destination";
        index.configure({a, b}, false);
        auto file = a / "versions" / "one" / "mods" / "existing.jar";
        CHECK(fs::write_file(file, "local mod"));
        index.scan({}, false);
        net::download_task mod;
        mod.target = b / "versions" / "other" / "mods" / "renamed.jar.disabled";
        mod.sha1 = sha1::digest("local mod");
        mod.size = 9;
        mod.urls = {"invalid-scheme://unused"};
        auto staged = mod;
        staged.target = b / ".blb-mod-update" / "new" / "other.jar";
        staged.staged_mod = true;
        auto bad = mod;
        bad.target = b / "mods" / "bad.jar";
        bad.sha1.reset();
        net::download_options options;
        options.retries = 0;
        net::download_client downloader(options);
        std::array batch{mod, bad, staged};
        auto report = downloader.run(batch);
        CHECK(report.succeeded == 2 && report.reused == 2 && report.bytes == 0);
        CHECK(report.failures.size() == 1 && report.failures[0].index == 1);
        CHECK(*fs::read_file(mod.target) == "local mod");
        CHECK(*fs::read_file(staged.target) == "local mod");
        CHECK(!fs::same_file(mod.target, file));
        CHECK(!fs::exists(bad.target));
        CHECK(fs::remove_file(file));
        CHECK(fs::remove_file(staged.target));
        staged.urls.clear();
        staged.strict_size = false;
        staged.size = 999;
        progress_tracker progress(nullptr, "local");
        auto local = downloader.run({&staged, 1}, &progress);
        CHECK(local.ok() && local.reused == 1 && local.bytes == 0);
        CHECK(progress.done_bytes() == 999 && progress.total_bytes() == 999);
        CHECK(progress.done_items() == 1 && progress.total_items() == 1);
        CHECK(*fs::read_file(staged.target) == "local mod");
        install::install_options opts;
        opts.discover_import_sources = false;
        install::game_installer installer(meta::game_layout(b), opts);
        install::planned_file item;
        item.relative = "versions/pack/mods/new.jar";
        item.target = b / item.relative;
        item.sha1 = mod.sha1;
        item.size = mod.size;
        auto result = installer.ensure_files({item});
        CHECK(result && result->imported == 1 && result->downloaded == 0 && result->downloaded_bytes == 0);
        CHECK(*fs::read_file(item.target) == "local mod");
        CHECK(!fs::same_file(item.target, mod.target));
        index.configure({a, b}, true);
        item.relative.clear();
        item.target = b / ".blb-cache" / "loader-edit" / "job" / "mods" / "addon.jar";
        auto edit = installer.ensure_files({item});
        CHECK(edit && edit->imported == 1 && edit->downloaded == 0);
        CHECK(!fs::same_file(item.target, mod.target));
        CHECK(*fs::read_file(item.target) == "local mod");
        CHECK(!index.reuse_mod(b / "unmanaged" / "mods" / "addon.jar", *item.sha1, item.size));
        auto miss = staged;
        miss.target = b / "mods" / "missing.jar";
        miss.staged_mod = false;
        miss.sha1.reset();
        CHECK(!downloader.run({&miss, 1}).ok());
        CHECK(!fs::exists(miss.target));
        index.configure({}, false);
    }

    void test_assets(const fs::path& dir, bool links) {
        auto& index = install::resource_index::shared();
        auto a = dir / "a", b = dir / "b";
        index.configure({a, b}, false);
        install::planned_file f;
        f.kind = install::file_kind::asset;
        f.sha1 = sha1::digest("asset");
        auto hex = to_hex(*f.sha1);
        f.relative = "assets/objects/" + hex.substr(0, 2) + "/" + hex;
        f.target = b / f.relative;
        f.size = 5;
        auto source = a / f.relative;
        std::array<std::size_t, 1> missing{0};
        thread_pool pool(2);
        auto run = [&] { return install::import_local_objects({&f, 1}, missing, {}, false, &pool); };
        CHECK(fs::write_file(source, "wrong"));
        CHECK(fs::write_file(f.target, "saved"));
        CHECK(run().remaining.size() == 1);
        CHECK(*fs::read_file(f.target) == "saved");
        CHECK(fs::list_directory(f.target.parent_path()).size() == 1);
        CHECK(fs::write_file(source, "asset"));
        auto report = run();
        CHECK(report.remaining.empty());
        CHECK(links ? report.linked == 1 : report.copied == 1);
        CHECK(fs::same_file(source, f.target) == links);
        CHECK(*fs::read_file(f.target) == "asset");
        CHECK(fs::write_file_atomic(f.target, "asset"));
        auto plan = index.scan({}, true);
        CHECK(plan.duplicates.size() == 1 && plan.bytes == 5);
        index.configure({b}, false);
        CHECK(index.optimize(plan) == 0);
        index.configure({a, b}, false);
        CHECK(index.optimize(plan) == (links ? 1u : 0u));
        CHECK(fs::same_file(source, f.target) == links);
        CHECK(*fs::read_file(f.target) == "asset");
        f.kind = install::file_kind::asset_index;
        f.relative = "assets/indexes/42.json";
        source = a / f.relative;
        f.target = b / f.relative;
        CHECK(fs::write_file(source, "asset"));
        CHECK(run().copied == 1);
        CHECK(!fs::same_file(source, f.target));
        CHECK(*fs::read_file(f.target) == "asset");
        CHECK(fs::remove_file(f.target));
        f.sha1.reset();
        std::array roots{a};
        CHECK(install::import_local_objects({&f, 1}, missing, roots, false, &pool).remaining.size() == 1);
        CHECK(!fs::exists(f.target));
        f.kind = install::file_kind::asset;
        f.sha1 = sha1::digest("asset");
        f.target = b / "assets" / "objects" / "ff" / "invalid";
        CHECK(run().remaining.size() == 1);
        CHECK(!fs::exists(f.target));
        index.configure({}, false);
    }

    void test_instances(const fs::path& dir, bool links) {
        auto root = dir / "game";
        auto& index = install::resource_index::shared();
        index.configure({root}, false);
        meta::game_layout layout(root);
        instance::instance_manager manager(layout, instance::isolation_mode::all);
        CHECK(fs::write_file(layout.version_json("one"), R"({"id":"one","mainClass":"Main"})"));
        auto source = layout.version_dir("one");
        auto mod = source / "mods" / "example.JAR.disabled";
        CHECK(fs::write_file(mod, "mod"));
        CHECK(fs::write_file(source / "mods" / "notes.txt", "notes"));
        CHECK(fs::write_file(source / "mods" / "nested" / "other.jar", "mod"));
        CHECK(fs::write_file(source / "config" / "config.jar", "mod"));
        CHECK(manager.duplicate("one", "copy", true));
        CHECK(!fs::same_file(mod, layout.version_dir("copy") / "mods" / mod.filename()));
        index.configure({root}, true);
        CHECK(manager.duplicate("one", "linked", true));
        auto cloned = layout.version_dir("linked");
        CHECK(fs::same_file(mod, cloned / "mods" / mod.filename()) == links);
        for (auto path : {"mods/notes.txt", "mods/nested/other.jar", "config/config.jar"}) {
            CHECK(fs::exists(cloned / path));
            CHECK(!fs::same_file(source / path, cloned / path));
        }

        auto external = dir / "downloads" / "external.jar";
        auto added = root / "mods" / "added.jar";
        CHECK(fs::write_file(external, "unique"));
        CHECK(index.copy_mod(external, added));
        CHECK(!fs::same_file(external, added));
        auto next = cloned / "mods" / "another.jar";
        CHECK(index.copy_mod(external, next));
        CHECK(fs::same_file(added, next) == links);
        CHECK(fs::write_file(external, "edited"));
        CHECK(*fs::read_file(added) == "unique");

        // Loader installers and edit transactions keep their own cache files.
        auto installer = root / "libraries" / "example-installer.jar";
        auto stage = layout.cache() / "loader-edit" / "job" / "mods" / "addon.jar";
        auto installed = source / "mods" / "addon.jar";
        auto updated = cloned / "mods" / "addon.jar";
        CHECK(fs::write_file(installer, "addon"));
        CHECK(index.copy_mod(installer, installed));
        CHECK(!fs::same_file(installer, installed));
        CHECK(index.copy_mod(installer, stage));
        CHECK(index.copy_mod(stage, updated));
        CHECK(!fs::same_file(stage, updated));
        CHECK(fs::same_file(installed, updated) == links);
        CHECK(fs::write_file(stage, "changed"));
        CHECK(*fs::read_file(updated) == "addon");
        CHECK(manager.remove("linked"));
        CHECK(*fs::read_file(mod) == "mod");
        CHECK(*fs::read_file(added) == "unique");
        index.configure({}, false);
    }

    void test_pack(const fs::path& dir, bool links) {
        auto& index = install::resource_index::shared();
        auto root = dir / "game";
        auto original = root / "mods" / "example.jar";
        CHECK(fs::write_file(original, "data"));
        index.configure({root}, true);
        index.scan({}, false);

        auto archive = dir / "pack.zip";
        auto zip = zip_writer::create(archive);
        CHECK(zip);
        CHECK(zip->add_buffer("minecraft/mods/renamed.jar.disabled", "data"));
        CHECK(zip->add_buffer("minecraft/mods/unrelated.jar", "diff"));
        CHECK(zip->add_buffer("minecraft/config/file.jar", "data"));
        CHECK(zip->close());
        modpack::pack_manifest manifest;
        manifest.overrides = {"minecraft/"};
        meta::game_layout layout(root);
        auto install = [&](const std::string& id) {
            CHECK(modpack::detail::copy_multimc_game(archive, manifest, layout, id, nullptr, {}));
            auto dest = layout.version_dir(id);
            CHECK(!fs::same_file(original, dest / "config" / "file.jar"));
            CHECK(*fs::read_file(dest / "mods" / "unrelated.jar") == "diff");
            auto mod = dest / "mods" / "renamed.jar.disabled";
            CHECK(*fs::read_file(mod) == "data");
            return mod;
        };
        auto linked = install("linked");
        CHECK(fs::same_file(original, linked) == links);
        index.configure({root}, false);
        auto copied = install("copied");
        CHECK(!fs::same_file(original, copied));
        CHECK(!fs::same_file(linked, copied));
        index.configure({}, false);
    }

    void test_links(const fs::path& dir) {
        auto& index = install::resource_index::shared();
        auto a = dir / "from", b = dir / "to", outside = dir / "outside";
        index.configure({a, b}, true);
        auto mod = a / "mods" / "old.jar";
        auto other = b / "mods" / "new.jar";
        CHECK(fs::write_file(mod, "data"));
        CHECK(fs::write_file(other, "data"));
        auto plan = index.scan({}, true);
        CHECK(plan.duplicates.size() == 1);
        index.configure({a, b}, false);
        CHECK(index.optimize(plan) == 0);
        index.configure({a, b}, true);
        CHECK(fs::remove_all(b / "mods"));
        CHECK(fs::write_file(outside / "new.jar", "data"));
        std::error_code ec;
        std::filesystem::create_directory_symlink(outside, b / "mods", ec);
        if (!ec) {
            CHECK(index.optimize(plan) == 0);
            CHECK(!index.reuse_mod(b / "mods" / "link.jar", sha1::digest("data"), -1));
            CHECK(!fs::exists(outside / "link.jar"));
            CHECK(!fs::same_file(mod, outside / "new.jar"));
            CHECK(index.scan({}, true).duplicates.empty());
            install::planned_file asset;
            asset.kind = install::file_kind::asset;
            asset.sha1 = sha1::digest("data");
            asset.relative = "assets/objects/" + meta::asset_object_path(*asset.sha1);
            asset.target = b / asset.relative;
            CHECK(fs::write_file(outside / asset.relative, "data"));
            std::filesystem::create_directory_symlink(outside / "assets", a / "assets", ec);
            CHECK(!ec);
            std::array<std::size_t, 1> missing{0};
            CHECK(install::import_local_objects({&asset, 1}, missing, {}).remaining.size() == 1);
            CHECK(!fs::exists(asset.target));
        }
        index.configure({}, false);
    }

    void test_actions(const fs::path& dir, bool links) {
        auto a = dir / "a" / "mods" / "a.jar", b = dir / "b" / "mods" / "b.jar";
        CHECK(fs::write_file(a, "same"));
        CHECK(fs::write_file(b, "same"));
        cache = dir / "cache";
        auto wait = [] {
            auto timeout = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            do {
                ResourceReuse::poll();
                CHECK(std::chrono::steady_clock::now() < timeout);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            } while (ResourceReuse::busy());
        };
        ResourceReuse::folders({dir / "a", dir / "b"});
        wait();
        CHECK(!ResourceReuse::linkMods());
        writable = false;
        ResourceReuse::setLinkMods(true);
        CHECK(!ResourceReuse::linkMods());
        CHECK(ResourceReuse::status() == I18n::tr("reuse.save_failed"));
        writable = true;
        ResourceReuse::setLinkMods(true);
        wait();
        CHECK(ResourceReuse::linkMods());
        ResourceReuse::act();
        CHECK(ResourceReuse::canCancel());
        ResourceReuse::cancel();
        wait();
        CHECK(!ResourceReuse::awaitingConfirmation());
        ResourceReuse::act();
        wait();
        CHECK(ResourceReuse::awaitingConfirmation());
        CHECK(ResourceReuse::status() == I18n::trf("reuse.preview", 1, "4 B"));
        ResourceReuse::modsChanged();
        ResourceReuse::act();
        CHECK(!ResourceReuse::awaitingConfirmation());
        CHECK(!fs::same_file(a, b));
        CHECK(ResourceReuse::status() == I18n::tr("reuse.changed"));
        ResourceReuse::act();
        ResourceReuse::assetsChanged();
        wait();
        CHECK(!ResourceReuse::awaitingConfirmation());
        ResourceReuse::act();
        wait();
        CHECK(ResourceReuse::awaitingConfirmation());
        ResourceReuse::act();
        wait();
        CHECK(!ResourceReuse::awaitingConfirmation());
        CHECK(fs::same_file(a, b) == links);
        CHECK(ResourceReuse::status() == I18n::trf("reuse.done", links ? 1 : 0, links ? 0 : 1));
        ResourceReuse::shutdown();
    }

}

int main() {
    try {
        sandbox temp;
        bool links = can_link(temp.dir);
        test_mods(temp.dir, links);
        test_assets(temp.dir, links);
        test_downloads(temp.dir);
        test_instances(temp.dir / "instances", links);
        test_pack(temp.dir / "packs", links);
        test_links(temp.dir / "links");
        test_actions(temp.dir / "actions", links);
        std::cout << "Resource reuse tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Resource reuse check failed: " << e.what() << '\n';
        return 1;
    }
}
