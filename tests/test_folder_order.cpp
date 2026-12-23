#include "app/instances/FolderOrder.h"

#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>

namespace {

    int failures = 0;

    struct Folder {
        std::string key;
        bool hidden = false;
    };

    // "a,x*,b": a hidden folder carries a star so a test also sees which ones the sidebar leaves out.
    std::string text(const std::vector<Folder>& folders) {
        std::string out;
        for (const Folder& folder : folders) {
            if (!out.empty()) {
                out += ",";
            }
            out += folder.key;
            if (folder.hidden) {
                out += "*";
            }
        }
        return out;
    }

    void checkEq(const std::string& got, const std::string& want, const char* label) {
        if (got != want) {
            std::fprintf(stderr, "FAIL [%s]: got='%s', want='%s'\n", label, got.c_str(), want.c_str());
            ++failures;
        }
    }

    std::vector<Folder> shown(std::initializer_list<const char*> keys) {
        std::vector<Folder> folders;
        for (const char* key : keys) {
            folders.push_back(Folder{key, false});
        }
        return folders;
    }

    // The shown folders keep their place around a hidden one, which stays in its slot.
    void testDroppingKeepsHiddenInPlace() {
        std::vector<Folder> folders = {{"a"}, {"x", true}, {"b"}, {"c"}, {"d"}};
        checkEq(text(Instances::droppedFolderOrder(folders, 0, 2)), "b,x*,c,a,d", "down past a hidden folder");
        checkEq(text(Instances::droppedFolderOrder(folders, 3, 0)), "d,x*,a,b,c", "up past a hidden folder");
    }

    // Hidden folders at either end stay there too.
    void testDroppingKeepsHiddenAtEnds() {
        std::vector<Folder> folders = {{"x", true}, {"a"}, {"b"}, {"c"}, {"y", true}};
        checkEq(text(Instances::droppedFolderOrder(folders, 2, 0)), "x*,c,a,b,y*", "hidden at both ends");
        checkEq(text(Instances::droppedFolderOrder(folders, 0, 2)), "x*,b,c,a,y*", "down between hidden ends");
    }

    // The order the dropped keys ask for moves the shown folders and nothing else.
    void testDroppedOrderMovesShownFolders() {
        checkEq(text(Instances::droppedFolderOrder(shown({"a", "b", "c", "d", "e"}), 0, 2)), "b,c,a,d,e",
                "drag 0 -> 2");
        checkEq(text(Instances::droppedFolderOrder(shown({"a", "b", "c", "d", "e"}), 4, 1)), "a,e,b,c,d",
                "drag 4 -> 1");
    }

    // A drop on its own slot, an index out of range, or no shown folder at all leaves everything as it was.
    void testDroppingLeavesOrderWhenNothingMoves() {
        checkEq(text(Instances::droppedFolderOrder(shown({"a", "b", "c"}), 1, 1)), "a,b,c", "own slot");
        checkEq(text(Instances::droppedFolderOrder(shown({"a", "b", "c"}), -1, 0)), "a,b,c", "from below range");
        checkEq(text(Instances::droppedFolderOrder(shown({"a", "b", "c"}), 0, 3)), "a,b,c", "to above range");
        std::vector<Folder> hidden = {{"x", true}, {"y", true}};
        checkEq(text(Instances::droppedFolderOrder(hidden, 0, 1)), "x*,y*", "nothing shown");
    }

    // Dragging there and back restores the order the sidebar started with.
    void testRoundTrip() {
        std::vector<Folder> folders = shown({"a", "b", "c", "d"});
        std::vector<Folder> there = Instances::droppedFolderOrder(folders, 1, 3);
        checkEq(text(there), "a,c,d,b", "there");
        checkEq(text(Instances::droppedFolderOrder(there, 3, 1)), "a,b,c,d", "and back");
    }

    // The order a drop produces, applied to the folders, gives exactly the dropped folders.
    void testDroppedOrderAppliedToFolders() {
        std::vector<Folder> folders = {{"a"}, {"x", true}, {"b"}, {"c"}, {"d"}};
        for (int from = 0; from < 4; from++) {
            for (int to = 0; to < 4; to++) {
                std::vector<Folder> dropped = Instances::droppedFolderOrder(folders, from, to);
                std::vector<std::string> keys;
                for (const Folder& folder : dropped) {
                    keys.push_back(folder.key);
                }
                checkEq(text(Instances::applyFolderOrder(folders, keys)), text(dropped), "drop then apply");
            }
        }
    }

    // A full key order moves the folders; every key appears once and hidden folders stay hidden.
    void testApplyingAFullOrder() {
        std::vector<Folder> folders = {{"a"}, {"x", true}, {"b"}, {"c"}};
        checkEq(text(Instances::applyFolderOrder(folders, {"c", "a", "x", "b"})), "c,a,x*,b", "full order");
    }

    // An order that leaves folders out keeps them, in their old order, after the ones it names.
    void testPartialOrderKeepsTheRest() {
        std::vector<Folder> folders = shown({"a", "b", "c"});
        checkEq(text(Instances::applyFolderOrder(folders, {"c"})), "c,a,b", "only c named");
        checkEq(text(Instances::applyFolderOrder(folders, {})), "a,b,c", "nothing named");
        std::vector<Folder> hidden = {{"a"}, {"x", true}, {"b"}};
        checkEq(text(Instances::applyFolderOrder(hidden, {"b"})), "b,a,x*", "hidden folder left out");
    }

    // Keys no folder has are ignored and a key named twice only counts once.
    void testUnknownAndDuplicateKeys() {
        std::vector<Folder> folders = shown({"a", "b", "c"});
        checkEq(text(Instances::applyFolderOrder(folders, {"b", "gone", "a"})), "b,a,c", "unknown key ignored");
        checkEq(text(Instances::applyFolderOrder(folders, {"b", "b", "a"})), "b,a,c", "duplicate key ignored");
        checkEq(text(Instances::applyFolderOrder(folders, {"gone", "b"})), "b,a,c", "only an unknown and one key");
    }

}

int main() {
    testDroppingKeepsHiddenInPlace();
    testDroppingKeepsHiddenAtEnds();
    testDroppedOrderMovesShownFolders();
    testDroppingLeavesOrderWhenNothingMoves();
    testRoundTrip();
    testDroppedOrderAppliedToFolders();
    testApplyingAFullOrder();
    testPartialOrderKeepsTheRest();
    testUnknownAndDuplicateKeys();
    if (failures > 0) {
        std::fprintf(stderr, "%d test failure(s)\n", failures);
        return 1;
    }
    std::printf("test_folder_order: all checks passed\n");
    return 0;
}
