#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace ResourceReuse {
    void folders(std::vector<std::filesystem::path> roots);
    // May be called by a folder watcher.
    void modsChanged();
    void assetsChanged();
    void poll();
    void shutdown();

    bool linkMods();
    void setLinkMods(bool enabled);
    bool busy();
    bool awaitingConfirmation();
    bool canCancel();
    std::string status();
    std::string actionLabel();
    void act();
    void cancel();
}
