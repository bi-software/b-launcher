#include <core/base/strings.hpp>
#include <core/modpack/modpack.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;
namespace blb = b_launcher_base;

namespace {

int failures = 0;

void check(bool condition, const char* label) {
    if (!condition) {
        std::fprintf(stderr, "FAIL [%s]\n", label);
        ++failures;
    }
}

bool has(const std::vector<std::string>& files, std::string_view path) {
    return std::find(files.begin(), files.end(), path) != files.end();
}

void writeFile(const fs::path& path, std::string_view body) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary);
    out.write(body.data(), static_cast<std::streamsize>(body.size()));
    check(static_cast<bool>(out), "fixture file written");
}

// Unprivileged Windows accounts cannot create symbolic links, but can create junctions.
bool makeDirLink(const fs::path& target, const fs::path& link) {
    std::error_code ec;
    fs::create_directory_symlink(target, link, ec);
    if (!ec)
        return true;
#ifdef _WIN32
    const std::wstring command = L"mklink /J \"" + link.wstring() + L"\" \"" + target.wstring() + L"\" >nul 2>nul";
    return _wsystem(command.c_str()) == 0;
#else
    return false;
#endif
}

}

int main() {
    std::error_code ec;
    const fs::path base = fs::temp_directory_path() / "blb-test-modpack-export-symlinks";
    fs::remove_all(base, ec);
    const fs::path game = base / "game";
    const fs::path outside = base / "outside";

    writeFile(game / "mods" / "real.jar", "real mod");
    writeFile(game / "config" / "real.toml", "real setting");
    writeFile(game / "options.txt", "fov:90");
    writeFile(outside / "payload.jar", "external mod payload");
    writeFile(outside / "payload.txt", "external config payload");
    writeFile(outside / "hotbar.nbt", "external hotbar");
    writeFile(outside / "servers.dat", "external servers");
    writeFile(outside / "conf" / "external.toml", "external default config");
    writeFile(outside / "packs" / "external.zip", "external resource pack");
    writeFile(outside / "saves" / "world" / "level.dat", "external world");

    if (failures != 0) {
        std::fprintf(stderr, "fixture setup failed\n");
        fs::remove_all(base, ec);
        return 1;
    }

    fs::create_symlink(outside / "payload.jar", game / "mods" / "linked.jar", ec);
    const bool fileLinks = !ec;
    if (!fileLinks) {
        std::fprintf(stderr, "NOTE: file symlinks unavailable (%s); testing directory links only\n", ec.message().c_str());
        ec.clear();
    }
    if (!makeDirLink(outside / "packs", game / "resourcepacks")) {
        std::fprintf(stderr, "SKIP: cannot create directory links\n");
        fs::remove_all(base, ec);
        return 0;
    }
    if (fileLinks) {
        fs::create_symlink(outside / "payload.txt", game / "config" / "linked.toml", ec);
        check(!ec, "config file symlink created");
        fs::create_symlink(outside / "hotbar.nbt", game / "hotbar.nbt", ec);
        check(!ec, "personal data symlink created");
        fs::create_symlink(outside / "servers.dat", game / "servers.dat", ec);
        check(!ec, "servers symlink created");
    }
    check(makeDirLink(outside / "conf", game / "config" / "linked_dir"), "nested directory link created");
    check(makeDirLink(outside / "conf", game / "defaultconfigs"), "top-level directory link created");
    check(makeDirLink(outside / "saves", game / "saves"), "saves directory link created");

    blb::modpack::export_options options;
    options.game_settings = true;
    options.personal_data = true;
    options.mods = true;
    options.mod_settings = true;
    options.saves = true;
    options.servers = true;
    options.resource_packs = true;
    const auto files = blb::modpack::collect_export_files(game, options);
    check(has(files, "options.txt"), "regular options included");
    check(has(files, "mods/real.jar"), "regular mod included");
    check(has(files, "config/real.toml"), "regular config included");
    if (fileLinks) {
        check(!has(files, "mods/linked.jar"), "symlinked mod excluded");
        check(!has(files, "config/linked.toml"), "symlinked config file excluded");
        check(!has(files, "hotbar.nbt"), "symlinked personal data excluded");
        check(!has(files, "servers.dat"), "symlinked servers file excluded");
    }
    check(!has(files, "config/linked_dir/external.toml"), "symlinked config directory excluded");
    check(!has(files, "defaultconfigs/external.toml"), "symlinked defaultconfigs root excluded");
    check(!has(files, "saves/world/level.dat"), "symlinked saves directory excluded");
    check(!has(files, "resourcepacks/external.zip"), "symlinked resourcepacks directory excluded");
    check(files.size() == 3, "only regular files exported");

    blb::modpack::export_options picked;
    picked.pick_files = true;
    picked.picks = {
        {"mods", true},
        {"config", true},
        {"defaultconfigs", true},
        {"saves", true},
        {"resourcepacks", true},
        {"hotbar.nbt", true},
        {"servers.dat", true},
    };
    const auto chosen = blb::modpack::collect_export_files(game, picked);
    check(has(chosen, "mods/real.jar"), "picked regular mod included");
    check(has(chosen, "config/real.toml"), "picked regular config included");
    check(chosen.size() == 2, "picked symlinks excluded");

    fs::remove_all(base, ec);
    if (failures != 0) {
        std::fprintf(stderr, "%d export symlink checks failed\n", failures);
        return 1;
    }
    std::puts("modpack export symlink tests passed");
    return 0;
}
