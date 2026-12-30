#pragma once

// MergeShip2: mods in the mods folder that replace the same model (user 2026-12-29, after "blackface link is back in
// mergeship w/ mods": "yes plz" to a warning in the Mod Finder).
//
// A model mod brings its own skeleton (objects/<object>/<name>Skel) with its own limbs, display lists and materials, and
// leans on the game's other files of that object (eye and mouth textures, palettes). Two mods for the same model mix:
// the files both have come from the one mounted last, and the files only one of them has stay as well. The user had an
// old copy of an adult Link mod loose in mods/ and installed its newer version from the Mod Finder: the old copy's eye
// and mouth textures (made for its own palette) under the new one's face material (the game's palette) drew a black
// face. The Mod Finder (ModFinder.hpp) lists every model that more than one mod replaces and offers to keep one.

#include "ModRouting.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace MergeShip {

struct ModelConflict {
    std::string model;             // game:path of its skeleton, "oot:objects/object_link_boy/gLinkAdultSkel"
    std::string label;             // "adult Link's model"
    std::vector<std::string> mods; // the mods replacing it, as the caller named them (UTF-8 paths)
};

namespace ModConflictsDetail {

inline std::filesystem::path PathFromUtf8(const std::string& text) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

// The skeletons the mod `file` replaces, each as game:path ("oot:objects/object_link_boy/gLinkAdultSkel", "mm:objects/
// object_link_nuts/gLinkDekuSkel"), placed in the game ModRouting.hpp mounts the mod for. Cached per file, size and
// modification time.
inline std::vector<std::string> SkeletonsOf(const std::filesystem::path& modsRoot, const std::filesystem::path& file) {
    struct Entry {
        std::filesystem::file_time_type time;
        uintmax_t size;
        std::vector<std::string> skeletons;
    };
    static std::unordered_map<std::string, Entry> sCache;

    std::error_code error;
    const auto time = std::filesystem::last_write_time(file, error);
    const uintmax_t size = error ? 0 : std::filesystem::file_size(file, error);
    const std::u8string key8 = file.lexically_normal().generic_u8string();
    const std::string key(reinterpret_cast<const char*>(key8.data()), key8.size());
    const auto found = sCache.find(key);
    if ((found != sCache.end()) && (found->second.time == time) && (found->second.size == size)) {
        return found->second.skeletons;
    }
    std::set<std::string> skeletons;
    try {
        const ModGame game = ModGameOf(modsRoot, file);
        auto archive = ModRoutingDetail::OpenArchive(file);
        if (archive->IsLoaded()) {
            for (const auto& [hash, rawPath] : *archive->ListFiles()) {
                const std::string path = rawPath.starts_with("alt/") ? rawPath.substr(4) : rawPath;
                const size_t slash = path.rfind('/');
                if ((slash == std::string::npos) || !path.ends_with("Skel") ||
                    (path.find("objects/") == std::string::npos)) {
                    continue; // (limbs are ...SkelLimb_000, its display lists ...Skel_layer_Opaque)
                }
                if (path.starts_with("oot/")) {
                    skeletons.insert("oot:" + path.substr(4)); // (already in MergeShip's namespaces)
                } else if (path.starts_with("mm/")) {
                    skeletons.insert("mm:" + path.substr(3));
                } else {
                    if (game != ModGame::MM) {
                        skeletons.insert("oot:" + path);
                    }
                    if (game != ModGame::OoT) {
                        skeletons.insert("mm:" + path);
                    }
                }
            }
            archive->Unload();
        }
    } catch (...) {
        skeletons.clear(); // (a name the archive code can't spell, an archive it can't read: nothing to compare)
    }
    std::vector<std::string> list(skeletons.begin(), skeletons.end());
    sCache[key] = { time, size, list };
    return list;
}

// "adult Link's model"; for a skeleton without a name here, "the model gEponaSkel (object_horse)"
inline std::string Label(const std::string& model) {
    static const std::map<std::string, std::string> kNames = {
        { "oot:objects/object_link_boy/gLinkAdultSkel", "adult Link's model" },
        { "oot:objects/object_link_child/gLinkChildSkel", "child Link's model" },
        { "mm:objects/object_link_child/gLinkHumanSkel", "young Link's model (Majora's Mask)" },
        { "mm:objects/object_link_nuts/gLinkDekuSkel", "Deku Link's model" },
        { "mm:objects/object_link_goron/gLinkGoronSkel", "Goron Link's model" },
        { "mm:objects/object_link_goron/gLinkGoronShieldingSkel", "curled-up Goron Link's model" },
        { "mm:objects/object_link_zora/gLinkZoraSkel", "Zora Link's model" },
        { "mm:objects/object_link_boy/gLinkFierceDeitySkel", "Fierce Deity Link's model" },
    };
    const auto found = kNames.find(model);
    if (found != kNames.end()) {
        return found->second;
    }
    const std::string path = model.substr(model.find(':') + 1);
    const size_t slash = path.rfind('/');
    const std::string folder = path.substr(0, slash);
    return "the model " + path.substr(slash + 1) + " (" + folder.substr(folder.rfind('/') + 1) + ")";
}

} // namespace ModConflictsDetail

// The models that more than one of `files` (mod archives in the mods folder `modsRoot`, UTF-8 paths) replaces.
inline std::vector<ModelConflict> FindModelConflicts(const std::filesystem::path& modsRoot,
                                                     const std::vector<std::string>& files) {
    std::map<std::string, std::vector<std::string>> byModel;
    for (const std::string& file : files) {
        for (const std::string& skeleton :
             ModConflictsDetail::SkeletonsOf(modsRoot, ModConflictsDetail::PathFromUtf8(file))) {
            byModel[skeleton].push_back(file);
        }
    }
    std::vector<ModelConflict> conflicts;
    for (const auto& [model, mods] : byModel) {
        if (mods.size() < 2) {
            continue;
        }
        ModelConflict conflict{ model, ModConflictsDetail::Label(model), mods };
        // (mods for both games name a new skeleton under oot: and mm: alike: one entry)
        const bool same = std::any_of(conflicts.begin(), conflicts.end(), [&](const ModelConflict& other) {
            return (other.label == conflict.label) && (other.mods == conflict.mods);
        });
        if (!same) {
            conflicts.push_back(conflict);
        }
    }
    return conflicts;
}

} // namespace MergeShip
