#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace Instances {

    // The order the game folders take when the sidebar asks for `keys`: the folders it names come first, in that
    // order, and the ones it leaves out follow in the order they already had. A key named twice only counts once and
    // a key no folder has is ignored, so no folder is ever lost. A folder is anything with a `key` and a `hidden`
    // flag, such as Instances::Source.
    template <typename Folder>
    std::vector<Folder> applyFolderOrder(const std::vector<Folder>& folders, const std::vector<std::string>& keys) {
        std::vector<Folder> sorted;
        sorted.reserve(folders.size());
        std::vector<bool> used(folders.size(), false);
        for (const std::string& key : keys) {
            for (size_t i = 0; i < folders.size(); i++) {
                if (!used[i] && folders[i].key == key) {
                    used[i] = true;
                    sorted.push_back(folders[i]);
                    break;
                }
            }
        }
        for (size_t i = 0; i < folders.size(); i++) {
            if (!used[i]) {
                sorted.push_back(folders[i]);
            }
        }
        return sorted;
    }

    // The order of the game folders once the sidebar's `from`-th shown folder is dropped on its `to`-th shown one;
    // both count the folders that are not hidden. A hidden folder keeps its slot. An index out of range, or a drop
    // on the folder's own slot, leaves the order as it is.
    template <typename Folder>
    std::vector<Folder> droppedFolderOrder(const std::vector<Folder>& folders, int from, int to) {
        std::vector<Folder> shown;
        shown.reserve(folders.size());
        for (const Folder& folder : folders) {
            if (!folder.hidden) {
                shown.push_back(folder);
            }
        }
        if (from == to || from < 0 || to < 0 || from >= (int) shown.size() || to >= (int) shown.size()) {
            return folders;
        }
        Folder moved = shown[(size_t) from];
        shown.erase(shown.begin() + from);
        shown.insert(shown.begin() + to, moved);
        std::vector<Folder> order;
        order.reserve(folders.size());
        size_t next = 0;
        for (const Folder& folder : folders) {
            order.push_back(folder.hidden ? folder : shown[next++]);
        }
        return order;
    }

}
