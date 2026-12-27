#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace ResourceReuse {
    void folders(std::vector<std::filesystem::path> roots);
    void changed(); // May be called by a folder watcher.
    void poll();
    void shutdown();

    bool linkMods();
    void setLinkMods(bool enabled);
    bool busy();
    bool awaitingConfirmation();
    std::string status();
    std::string actionLabel();
    void act();
    void cancel();
}
