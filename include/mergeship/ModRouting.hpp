#pragma once

// MergeShip2: one mods folder, two games (GitHub sonsegajp/mergeship#3).
//
// mergeship.exe hosts Ship of Harkinian and 2 Ship 2 Harkinian side by side, and both read the same mods folder. Each
// game used to mount every archive in it at its own root, so an Ocarina of Time mod also replaced the Majora's Mask
// resources that happen to share its paths (2,560 of them: gameplay_keep, the player's animation headers
// gPlayerAnim_*, many objects), and a 2Ship mod did the same to Hyrule. OoT3D player animation mods turned Termina's
// animations into Ocarina of Time data; nocking an arrow in the Town Shooting Gallery then gave the player NaN
// coordinates and Math_Atan2S read out of its table.
//
// Each mod archive is now made for one game, decided once per file, identically in both runtimes:
//  1. a folder of its path named after a game ("oot", "soh", "mm", "2ship", ...): that game;
//  2. its paths against the two ROM archives (oot.o2r / oot-mq.o2r, mm.o2r): the game that holds more of them alone;
//  3. a tie: a game named anywhere in its path ("SharedModsOOT", "OoT3D Player Anims", "MM Mods"): that game;
//  4. still a tie: paths both games have -> Ocarina of Time (the mods folder is Ship of Harkinian's); paths neither
//     game has (new resources, MergeShip's own oot/ and mm/ namespaces) -> both games, where they collide with nothing.
// and both games mount it (MountMod), each where it finds that game's resources (GitHub #2: no limits):
//  - an Ocarina of Time mod: Hyrule at its root, as Ship of Harkinian does; Termina under oot/, where it draws Hyrule's
//    equipment, the adult, the items (AssetArchiveMode::ForeignOverlay);
//  - a Majora's Mask mod: Termina at its root and under mm/ (AssetArchiveMode::Overlay); Hyrule under mm/, where it
//    draws the masks, young Link's body, the forms (ForeignOverlay);
//  - a mod for both: each game's root (Termina's also under mm/).

#include "AssetArchive.h"

#include <ship/Context.h>
#include <ship/resource/ResourceManager.h>
#include <ship/resource/archive/Archive.h>
#include <ship/resource/archive/ArchiveManager.h>
#include <ship/resource/archive/O2rArchive.h>
#ifdef INCLUDE_MPQ_SUPPORT
#include <ship/resource/archive/OtrArchive.h>
#endif
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace MergeShip {

enum class ModGame { Both, OoT, MM };

namespace ModRoutingDetail {

inline std::string Lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return text;
}

inline bool IsOoTWord(const std::string& word) {
    return (word == "oot") || (word == "soh") || (word == "ocarina") || (word == "ocarinaoftime") ||
           (word == "shipwright") || (word == "hyrule");
}

inline bool IsMMWord(const std::string& word) {
    return (word == "mm") || (word == "2ship") || (word == "2s2h") || (word == "2ship2harkinian") ||
           (word == "majora") || (word == "majoras") || (word == "majorasmask") || (word == "termina");
}

// The words of a name: its runs of letters and digits, each also split where a lower-case letter meets an upper-case
// one ("SharedModsOOT" -> shared, mods, oot); a trailing "3d" goes ("OoT3D" -> oot).
inline std::vector<std::string> Words(const std::string& name) {
    std::vector<std::string> words;
    auto add = [&](std::string word) {
        word = Lower(word);
        if ((word.size() > 2) && word.ends_with("3d")) {
            word.resize(word.size() - 2);
        }
        if (!word.empty()) {
            words.push_back(word);
        }
    };
    std::string run;
    auto flush = [&]() {
        if (run.empty()) {
            return;
        }
        add(run);
        std::string part;
        for (size_t i = 0; i < run.size(); i++) {
            if ((i > 0) && std::islower((unsigned char)run[i - 1]) && std::isupper((unsigned char)run[i])) {
                add(part);
                part.clear();
            }
            part += run[i];
        }
        if (part != run) {
            add(part);
        }
        run.clear();
    };
    for (char c : name) {
        if (std::isalnum((unsigned char)c) || (c == '\'')) {
            if (c != '\'') { // "Majora's" -> majoras
                run += c;
            }
        } else {
            flush();
        }
    }
    flush();
    return words;
}

inline bool IsMetadata(const std::string& path) {
    return (path == "version") || (path == "portVersion") || (path == "manifest.json") || (path == "(listfile)") ||
           (path == "(attributes)") || (path == "(signature)");
}

inline std::shared_ptr<Ship::Archive> OpenArchive(const std::filesystem::path& file) {
    const std::string extension = Lower(file.extension().string());
    std::shared_ptr<Ship::Archive> archive;
#ifdef INCLUDE_MPQ_SUPPORT
    if ((extension == ".otr") || (extension == ".mpq")) {
        archive = std::make_shared<Ship::OtrArchive>(file.string());
    }
#endif
    if (archive == nullptr) {
        archive = std::make_shared<Ship::O2rArchive>(file.string());
    }
    archive->Load();
    return archive;
}

struct RomArchives {
    std::vector<std::shared_ptr<Ship::Archive>> oot;
    std::shared_ptr<Ship::Archive> mm;
};

// The ROM archives as either game mounts them: Ship of Harkinian holds oot.o2r at its root and MergeShip's mm.o2r
// under mm/; 2Ship holds mm.o2r at both and oot.o2r under oot/ (MergeShip::AssetArchive).
inline RomArchives FindRomArchives() {
    RomArchives roms;
    auto context = Ship::Context::GetRawInstance();
    if ((context == nullptr) || (context->GetResourceManager() == nullptr)) {
        return roms;
    }
    auto archives = context->GetResourceManager()->GetArchiveManager()->GetArchives();
    if (archives == nullptr) {
        return roms;
    }
    for (const auto& archive : *archives) {
        const std::string name = Lower(std::filesystem::path(archive->GetPath()).filename().string());
        if ((name == "oot.o2r") || (name == "oot-mq.o2r") || (name == "oot-assets.o2r")) {
            roms.oot.push_back(archive);
        } else if (name == "mm.o2r") {
            roms.mm = archive;
        }
    }
    return roms;
}

inline ModGame Classify(const std::filesystem::path& modsRoot, const std::filesystem::path& file, std::string& why) {
    std::error_code error;
    std::filesystem::path relative = std::filesystem::relative(file, modsRoot, error);
    if (error || relative.empty()) {
        relative = file.filename();
    }

    // 1. A folder named after a game.
    for (auto it = relative.begin(); it != relative.end(); ++it) {
        if (std::next(it) == relative.end()) {
            break; // (the file itself is step 3's)
        }
        std::string folder = Lower(it->string());
        folder.erase(std::remove_if(folder.begin(), folder.end(), [](char c) { return (c == ' ') || (c == '\''); }),
                     folder.end());
        if (IsOoTWord(folder) || IsMMWord(folder)) {
            why = "folder \"" + it->string() + "\"";
            return IsOoTWord(folder) ? ModGame::OoT : ModGame::MM;
        }
    }

    // 2. Its paths against the ROM archives.
    size_t ootOnly = 0, mmOnly = 0, shared = 0;
    const RomArchives roms = FindRomArchives();
    auto archive = OpenArchive(file);
    if (archive->IsLoaded()) {
        for (const auto& [hash, rawPath] : *archive->ListFiles()) {
            if (IsMetadata(rawPath)) {
                continue;
            }
            std::string path = rawPath.starts_with("alt/") ? rawPath.substr(4) : rawPath; // (SoH's alternate assets)
            if (path.starts_with("oot/") || path.starts_with("mm/")) {
                continue; // MergeShip's own namespaces: no game's root
            }
            bool inOoT = false;
            for (const auto& rom : roms.oot) {
                inOoT = inOoT || rom->HasFile(path) || rom->HasFile("oot/" + path);
            }
            const bool inMM = (roms.mm != nullptr) && (roms.mm->HasFile("mm/" + path) || roms.mm->HasFile(path));
            if (inOoT && inMM) {
                shared++;
            } else if (inOoT) {
                ootOnly++;
            } else if (inMM) {
                mmOnly++;
            }
        }
        archive->Unload();
    }
    const std::string counts = std::to_string(ootOnly) + " Ocarina-only, " + std::to_string(mmOnly) +
                               " Majora-only, " + std::to_string(shared) + " shared paths";
    if (ootOnly != mmOnly) {
        why = counts;
        return (ootOnly > mmOnly) ? ModGame::OoT : ModGame::MM;
    }

    // 3. A game named in its path.
    bool namesOoT = false, namesMM = false;
    for (const auto& part : relative) {
        const std::string name =
            (part == relative.filename()) ? std::filesystem::path(part).stem().string() : part.string();
        for (const auto& word : Words(name)) {
            namesOoT = namesOoT || IsOoTWord(word);
            namesMM = namesMM || IsMMWord(word);
        }
    }
    if (namesOoT != namesMM) {
        why = counts + "; named \"" + relative.generic_string() + "\"";
        return namesOoT ? ModGame::OoT : ModGame::MM;
    }

    // 4. Still a tie.
    why = counts;
    return (shared > 0) ? ModGame::OoT : ModGame::Both;
}

} // namespace ModRoutingDetail

// The game `file` (an archive in the mods folder `modsRoot`) was made for. Decided once per file and modification
// time; logged once.
inline ModGame ModGameOf(const std::filesystem::path& modsRoot, const std::filesystem::path& file) {
    struct Entry {
        std::filesystem::file_time_type time;
        uintmax_t size;
        ModGame game;
    };
    static std::unordered_map<std::string, Entry> sRoutes;

    std::error_code error;
    const auto time = std::filesystem::last_write_time(file, error);
    const uintmax_t size = error ? 0 : std::filesystem::file_size(file, error);
    const std::string key = file.lexically_normal().generic_string();
    auto found = sRoutes.find(key);
    if ((found != sRoutes.end()) && (found->second.time == time) && (found->second.size == size)) {
        return found->second.game;
    }
    std::string why;
    const ModGame game = ModRoutingDetail::Classify(modsRoot, file, why);
    sRoutes[key] = { time, size, game };
    SPDLOG_INFO("MergeShip mods: {} is {} ({})", key,
                (game == ModGame::OoT)  ? "an Ocarina of Time mod"
                : (game == ModGame::MM) ? "a Majora's Mask mod"
                                        : "for both games",
                why);
    return game;
}

// Mounts the mod `file` in this game (`hyrule`: Ship of Harkinian; otherwise 2Ship), where this game finds the
// resources of the game it was made for (see the top of this file).
inline std::shared_ptr<Ship::Archive> MountMod(const std::shared_ptr<Ship::ArchiveManager>& archives,
                                               const std::filesystem::path& modsRoot,
                                               const std::filesystem::path& file, bool hyrule) {
    const ModGame game = ModGameOf(modsRoot, file);
    const std::string path = file.generic_string();
    std::shared_ptr<AssetArchive> archive;
    if (hyrule) {
        if (game != ModGame::MM) {
            return archives->AddArchive(path); // Ship of Harkinian's own way
        }
        archive = std::make_shared<AssetArchive>(path, "mm", AssetArchiveMode::ForeignOverlay);
    } else if (game == ModGame::OoT) {
        archive = std::make_shared<AssetArchive>(path, "oot", AssetArchiveMode::ForeignOverlay);
    } else {
        archive = std::make_shared<AssetArchive>(path, "mm", AssetArchiveMode::Overlay);
    }
    const char* where = hyrule ? "under mm/" : (game == ModGame::OoT) ? "under oot/" : "at the root and under mm/";
    SPDLOG_INFO("Reading archive: {} ({})", path, where);
    archive->Load();
    return archives->AddArchive(archive);
}

} // namespace MergeShip
