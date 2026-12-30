#pragma once

// MergeShip2: the Mod Finder, a page in each game's menu (Settings -> Mod Finder; SoH's SohMenuSettings.cpp, 2Ship's
// BenMenu.cpp). User 2026-12-15: "can we get a gamebanana mod browser and then have mods work on the discord version?
// Entirely clientside, and have all packages be unzipped until .otr files are found and put them in the correct
// folder" / "the mods must be in the bengui menu".
//
// GameBanana's Ship of Harkinian (16121) and 2Ship2Harkinian (20371) mods: browse (most liked, most downloaded,
// newest), search, a mod's pictures, description and files. Install hands the file to the page (web/mods.js), which
// downloads it, unpacks it (zip, 7z, rar, archives inside archives: libarchive in a worker) until it finds the .otr /
// .o2r files, and writes them into the mods folder: mods/oot/ for Ocarina of Time mods, mods/mm/ for Majora's Mask
// mods (a folder named after a game decides the game: ModRouting.hpp). Both games' mod menus find them there at the
// next start. Inside Discord's Activity the page reaches only its own origin: GameBanana's API, files and images come
// through /mergeship/gb/ on this site (web/vps/mergeship.conf, a pass-through; nothing is stored there).
//
// On PC (user 2026-12-23) the same page does the work itself: ModFinderPc.hpp talks to GameBanana directly, unpacks with
// archive.dll and writes into the game folder's mods/oot and mods/mm. Android has no installer yet: it says where mods go.

#include <imgui.h>

#if defined(__EMSCRIPTEN__) || defined(_WIN32)
#define MERGESHIP_MODFINDER
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/fetch.h>
#else
#include "ModFinderPc.hpp"
#endif
#include "ModConflicts.hpp" // mods that replace the same model
#include <nlohmann/json.hpp>
#include <stb_image.h>
#include <fast/Fast3dGui.h>
#include <ship/Context.h>
#include <ship/window/Window.h>
#include <ship/window/gui/resource/GuiTexture.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#endif

namespace MergeShip::ModFinder {

#ifndef MERGESHIP_MODFINDER

inline void Draw() {
    ImGui::TextWrapped("The Mod Finder (GameBanana's mods, downloaded and installed for you) is in the PC, Discord and "
                       "browser versions of MergeShip. Here, put .otr / .o2r files in the mods folder: mods/oot for "
                       "Ocarina of Time mods, mods/mm for Majora's Mask mods.");
}

#else

namespace Detail {

#ifdef __EMSCRIPTEN__
constexpr const char* kApi = "/mergeship/gb/api/";
constexpr const char* kImg = "/mergeship/gb/img/";
constexpr const char* kFiles = "/mergeship/gb/files/";
constexpr const char* kModsDir = "/mergeship/mods";
#else
constexpr const char* kApi = "https://gamebanana.com/apiv11/";
constexpr const char* kImg = "https://images.gamebanana.com/img/";
constexpr const char* kFiles = "https://gamebanana.com/dl/"; // + the file's id; sends on to a mirror
constexpr const char* kModsDir = ModFinderPc::kModsDir;
#endif
constexpr int kPerPage = 20;

struct Game {
    const char* key;
    int gamebanana;
    const char* label;
};
inline const Game kGames[2] = { { "oot", 16121, "Ocarina of Time" }, { "mm", 20371, "Majora's Mask" } };
inline const char* kSortNames[] = { "Most liked", "Most downloaded", "Newest" };
inline const char* kSortKeys[] = { "Generic_MostLiked", "Generic_MostDownloaded", "Generic_Newest" };

struct ModEntry {
    int id = 0;
    std::string name, author, category, thumb;
    int likes = 0, views = 0;
};

struct FileEntry {
    int id = 0;
    std::string name, description, analysis;
    double size = 0;
};

struct ModPage {
    int id = 0, game = 0;
    std::string name, author, text, image;
    int likes = 0, downloads = 0, views = 0;
    std::vector<FileEntry> files;
    bool loading = false, loaded = false;
    std::string error;
};

struct Image {
    enum { None, Loading, Ready, Failed } state = None;
    std::string textureName;
    int width = 0, height = 0;
    std::shared_ptr<Ship::GuiTexture> texture;
};

struct Installed {
    int modId = 0, fileId = 0;
    std::string name, fileName, game;
    std::vector<std::string> files;
};

struct State {
    int tab = 0; // 0, 1: kGames; 2: installed
    int sort = 0;
    char search[128] = "";
    std::string activeSearch;
    std::vector<ModEntry> mods;
    int page = 0, total = -1, generation = 0;
    bool loading = false, wantList = true;
    std::string error;
    bool showPage = false;
    ModPage modPage;
    std::map<std::string, Image> images;
    int imagesLoading = 0;
    // the install the page runs (web/mods.js)
    bool installing = false, needRestart = false;
    std::string installMessage;
    double installDone = 0, installTotal = 0, lastPoll = 0;
    bool installOk = false;
    int installsDone = 0;
    // models more than one mod in the folder replaces (ModConflicts.hpp), looked at again when the folder changes
    std::vector<ModelConflict> conflicts;
    std::string conflictsSignature;
    double conflictsChecked = -10.0;
    std::string conflictsMessage; // what the last Remove / Move out did
};

inline State& S() {
    static State state;
    return state;
}

#ifdef __EMSCRIPTEN__
struct Request {
    std::function<void(int, std::string)> done;
};

// GET (same origin; the Fetch API's callbacks run on this, the only, thread)
inline void Get(const std::string& url, std::function<void(int, std::string)> done) {
    emscripten_fetch_attr_t attr;
    emscripten_fetch_attr_init(&attr);
    strcpy(attr.requestMethod, "GET");
    attr.attributes = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY;
    attr.userData = new Request{ std::move(done) };
    auto finished = [](emscripten_fetch_t* fetch) {
        auto* request = static_cast<Request*>(fetch->userData);
        std::string data = (fetch->data != nullptr) ? std::string(fetch->data, (size_t)fetch->numBytes) : "";
        const int status = fetch->status;
        emscripten_fetch_close(fetch);
        request->done(status, std::move(data));
        delete request;
    };
    attr.onsuccess = finished;
    attr.onerror = finished;
    emscripten_fetch(&attr, url.c_str());
}
#else
// GET on a worker thread; the answer comes on this one, from Draw (ModFinderPc::Pump)
inline void Get(const std::string& url, std::function<void(int, std::string)> done) {
    ModFinderPc::Get(url, std::move(done));
}
#endif

inline std::string UrlEncode(const std::string& text) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : text) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += (char)c;
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

// GameBanana's image URL -> this site's pass-through (PC: itself)
inline std::string ImageUrl(const std::string& url) {
    const std::string prefix = "https://images.gamebanana.com/img/";
    return url.starts_with(prefix) ? kImg + url.substr(prefix.size()) : std::string();
}

inline std::string PreviewUrl(const nlohmann::json& record, bool large) {
    try {
        const auto& images = record.at("_aPreviewMedia").at("_aImages");
        if (!images.is_array() || images.empty()) {
            return "";
        }
        const auto& image = images[0];
        std::string file;
        for (const char* key : large ? std::initializer_list<const char*>{ "_sFile530", "_sFile800", "_sFile" }
                                     : std::initializer_list<const char*>{ "_sFile220", "_sFile100", "_sFile" }) {
            if (image.contains(key) && image[key].is_string()) {
                file = image[key].get<std::string>();
                break;
            }
        }
        return file.empty() ? "" : ImageUrl(image.value("_sBaseUrl", std::string()) + "/" + file);
    } catch (...) {
        return "";
    }
}

// a description's HTML as plain text
inline std::string HtmlToText(const std::string& html) {
    std::string out;
    out.reserve(html.size());
    for (size_t i = 0; i < html.size(); i++) {
        if (html[i] == '<') {
            const size_t end = html.find('>', i);
            if (end == std::string::npos) {
                break;
            }
            std::string tag = html.substr(i + 1, end - i - 1);
            std::transform(tag.begin(), tag.end(), tag.begin(), [](unsigned char c) { return (char)tolower(c); });
            if (tag.starts_with("br") || tag.starts_with("/p") || tag.starts_with("/li") || tag.starts_with("/h") ||
                tag.starts_with("/div")) {
                out += '\n';
            } else if (tag.starts_with("li")) {
                out += "- ";
            }
            i = end;
        } else if (html[i] == '&') {
            static const std::pair<const char*, const char*> entities[] = {
                { "&amp;", "&" }, { "&lt;", "<" }, { "&gt;", ">" }, { "&quot;", "\"" }, { "&#39;", "'" },
                { "&apos;", "'" }, { "&nbsp;", " " }
            };
            bool matched = false;
            for (const auto& [entity, text] : entities) {
                if (html.compare(i, strlen(entity), entity) == 0) {
                    out += text;
                    i += strlen(entity) - 1;
                    matched = true;
                    break;
                }
            }
            if (!matched) {
                out += '&';
            }
        } else {
            out += html[i];
        }
    }
    // (no runs of blank lines)
    std::string tidy;
    int newlines = 0;
    for (char c : out) {
        newlines = (c == '\n') ? newlines + 1 : 0;
        if (newlines <= 2) {
            tidy += c;
        }
    }
    return tidy;
}

inline std::shared_ptr<Fast::Fast3dGui> Gui() {
    auto window = Ship::Context::GetRawInstance()->GetWindow();
    return window ? std::dynamic_pointer_cast<Fast::Fast3dGui>(window->GetGui()) : nullptr;
}

// a picture (GameBanana's JPEG/PNG) as a menu texture, loaded once
inline Image& LoadImage(const std::string& url) {
    State& s = S();
    Image& image = s.images[url];
    if (image.state != Image::None || url.empty() || s.imagesLoading >= 6) {
        return image;
    }
    image.state = Image::Loading;
    s.imagesLoading++;
    Get(url, [url](int status, std::string data) {
        State& s = S();
        s.imagesLoading--;
        Image& image = s.images[url];
        image.state = Image::Failed;
        if (status != 200 || data.empty()) {
            return;
        }
        int width = 0, height = 0, channels = 0;
        stbi_uc* pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(data.data()), (int)data.size(), &width,
                                                &height, &channels, 4);
        auto gui = Gui();
        if (pixels == nullptr || gui == nullptr) {
            if (pixels != nullptr) {
                stbi_image_free(pixels);
            }
            return;
        }
        auto texture = std::make_shared<Ship::GuiTexture>();
        texture->Data = pixels; // (GuiTexture frees it with stbi_image_free)
        texture->DataSize = (size_t)width * height * 4;
        texture->Metadata.Width = width;
        texture->Metadata.Height = height;
        image.textureName = "MergeShipModFinder:" + url;
        gui->LoadTextureFromResource(image.textureName, texture);
        image.texture = texture;
        image.width = width;
        image.height = height;
        image.state = Image::Ready;
    });
    return image;
}

inline void DrawImage(const std::string& url, float maxWidth, float maxHeight) {
    Image& image = LoadImage(url);
    ImVec2 size(maxWidth, maxHeight);
    if (image.state == Image::Ready && image.width > 0 && image.height > 0) {
        const float scale = std::min(maxWidth / image.width, maxHeight / image.height);
        size = ImVec2(image.width * scale, image.height * scale);
        auto gui = Gui();
        if (gui != nullptr) {
            ImGui::Image(gui->GetTextureByName(image.textureName), size);
            return;
        }
    }
    // (a frame where the picture will be)
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRect(at, ImVec2(at.x + size.x, at.y + size.y), ImGui::GetColorU32(ImGuiCol_Border),
                                        4.0f);
    ImGui::Dummy(size);
}

inline ModEntry ParseMod(const nlohmann::json& r) {
    ModEntry mod;
    mod.id = r.value("_idRow", 0);
    mod.name = r.value("_sName", std::string("?"));
    if (r.contains("_aSubmitter") && r["_aSubmitter"].is_object()) {
        mod.author = r["_aSubmitter"].value("_sName", std::string());
    }
    if (r.contains("_aRootCategory") && r["_aRootCategory"].is_object()) {
        mod.category = r["_aRootCategory"].value("_sName", std::string());
    }
    mod.likes = r.value("_nLikeCount", 0);
    mod.views = r.value("_nViewCount", 0);
    mod.thumb = PreviewUrl(r, false);
    return mod;
}

inline void LoadList() {
    State& s = S();
    if (s.loading || s.tab > 1) {
        return;
    }
    s.loading = true;
    s.error.clear();
    const int generation = s.generation;
    const Game& game = kGames[s.tab];
    const int page = s.page + 1;
    std::string url;
    if (!s.activeSearch.empty()) {
        url = std::string(kApi) + "Util/Search/Results?_sModelName=Mod&_sOrder=best_match&_idGameRow=" +
              std::to_string(game.gamebanana) + "&_sSearchString=" + UrlEncode(s.activeSearch) +
              "&_nPage=" + std::to_string(page) + "&_nPerpage=" + std::to_string(kPerPage);
    } else {
        url = std::string(kApi) + "Mod/Index?_nPage=" + std::to_string(page) + "&_nPerpage=" + std::to_string(kPerPage) +
              "&_aFilters%5BGeneric_Game%5D=" + std::to_string(game.gamebanana) + "&_sSort=" + kSortKeys[s.sort];
    }
    Get(url, [generation, page](int status, std::string data) {
        State& s = S();
        if (generation != s.generation) {
            return; // (the tab, sort or search changed meanwhile)
        }
        s.loading = false;
        if (status != 200) {
            s.error = status == 0 ? "Couldn't reach GameBanana." : "GameBanana answered " + std::to_string(status) + ".";
            return;
        }
        try {
            const nlohmann::json j = nlohmann::json::parse(data);
            if (j.contains("_aMetadata")) {
                s.total = j["_aMetadata"].value("_nRecordCount", 0);
            }
            for (const auto& r : j.value("_aRecords", nlohmann::json::array())) {
                if (r.value("_sModelName", std::string("Mod")) == "Mod") {
                    s.mods.push_back(ParseMod(r));
                }
            }
            s.page = page;
        } catch (const std::exception& e) {
            s.error = std::string("Couldn't read GameBanana's answer: ") + e.what();
        }
    });
}

inline void Reset() {
    State& s = S();
    s.generation++;
    s.mods.clear();
    s.page = 0;
    s.total = -1;
    s.loading = false;
    s.wantList = true;
    s.showPage = false;
}

inline void OpenMod(int id) {
    State& s = S();
    s.modPage = ModPage{};
    s.modPage.id = id;
    s.modPage.game = s.tab;
    s.modPage.loading = true;
    s.showPage = true;
    Get(std::string(kApi) + "Mod/" + std::to_string(id) + "/ProfilePage", [id](int status, std::string data) {
        ModPage& page = S().modPage;
        if (page.id != id) {
            return;
        }
        page.loading = false;
        if (status != 200) {
            page.error = "Couldn't open the mod (" + std::to_string(status) + ").";
            return;
        }
        try {
            const nlohmann::json j = nlohmann::json::parse(data);
            page.name = j.value("_sName", std::string("?"));
            if (j.contains("_aSubmitter") && j["_aSubmitter"].is_object()) {
                page.author = j["_aSubmitter"].value("_sName", std::string());
            }
            page.likes = j.value("_nLikeCount", 0);
            page.downloads = j.value("_nDownloadCount", 0);
            page.views = j.value("_nViewCount", 0);
            page.image = PreviewUrl(j, true);
            std::string text = j.value("_sText", std::string());
            if (text.empty()) {
                text = j.value("_sDescription", std::string());
            }
            page.text = HtmlToText(text);
            if (page.text.size() > 6000) {
                page.text = page.text.substr(0, 6000) + "...";
            }
            for (const auto& f : j.value("_aFiles", nlohmann::json::array())) {
                FileEntry file;
                file.id = f.value("_idRow", 0);
                file.name = f.value("_sFile", std::string());
                file.description = f.value("_sDescription", std::string());
                file.analysis = f.value("_sAnalysisResult", std::string());
                file.size = f.value("_nFilesize", 0.0);
                if (!file.name.empty()) {
                    page.files.push_back(file);
                }
            }
            page.loaded = true;
        } catch (const std::exception& e) {
            page.error = std::string("Couldn't read the mod's page: ") + e.what();
        }
    });
}

inline std::string Size(double bytes) {
    char text[32];
    if (bytes >= 1024.0 * 1024.0) {
        snprintf(text, sizeof(text), "%.1f MB", bytes / (1024.0 * 1024.0));
    } else {
        snprintf(text, sizeof(text), "%.0f KB", bytes / 1024.0);
    }
    return text;
}

inline void Install(const ModPage& page, const FileEntry& file) {
    State& s = S();
#ifndef __EMSCRIPTEN__
    ModFinderPc::InstallRequest request;
    request.game = kGames[page.game].key;
    request.modId = page.id;
    request.modName = page.name;
    request.fileId = file.id;
    request.fileName = file.name;
    request.url = std::string(kFiles) + std::to_string(file.id);
    request.size = file.size;
    if (!ModFinderPc::Install(request)) {
        return;
    }
#else
    const nlohmann::json request = { { "game", kGames[page.game].key },
                                     { "modId", page.id },
                                     { "modName", page.name },
                                     { "fileId", file.id },
                                     { "fileName", file.name },
                                     { "url", std::string(kFiles) + "mods/" + UrlEncode(file.name) },
                                     { "size", file.size } };
    const std::string script =
        "(Module.msModInstall ? Module.msModInstall(" + request.dump(-1, ' ', true) + ") : 0)";
    if (emscripten_run_script_int(script.c_str()) == 0) {
        s.installMessage = "The page's installer isn't here (reload the page).";
        s.installOk = false;
        return;
    }
#endif
    s.installing = true;
    s.installOk = false;
    s.installMessage = "Starting the download...";
    s.installDone = s.installTotal = 0;
    s.conflictsMessage.clear();
}

// the page's installer, polled while it runs
inline void PollInstall() {
    State& s = S();
    if (!s.installing || ImGui::GetTime() - s.lastPoll < 0.25) {
        return;
    }
    s.lastPoll = ImGui::GetTime();
#ifndef __EMSCRIPTEN__
    const ModFinderPc::InstallStatus status = ModFinderPc::Status();
    s.installMessage = status.message;
    s.installDone = status.done;
    s.installTotal = status.total;
    if (!status.busy) {
        s.installing = false;
        s.installOk = status.ok;
        if (s.installOk) {
            s.needRestart = true;
            s.installsDone++;
        }
    }
#else
    const char* text = emscripten_run_script_string("Module.msModStatus ? Module.msModStatus() : ''");
    if (text == nullptr || text[0] == '\0') {
        return;
    }
    try {
        const nlohmann::json j = nlohmann::json::parse(text);
        s.installMessage = j.value("message", std::string());
        s.installDone = j.value("done", 0.0);
        s.installTotal = j.value("total", 0.0);
        if (!j.value("busy", false)) {
            s.installing = false;
            s.installOk = j.value("ok", false);
            if (s.installOk) {
                s.needRestart = true;
                s.installsDone++;
            }
        }
    } catch (...) {
    }
#endif
}

inline std::vector<Installed> ReadInstalled() {
    std::vector<Installed> list;
#ifndef __EMSCRIPTEN__
    std::lock_guard<std::mutex> guard(ModFinderPc::IndexLock());
#endif
    try {
        std::ifstream in(std::string(kModsDir) + "/mergeship-mods.json");
        if (!in) {
            return list;
        }
        const nlohmann::json j = nlohmann::json::parse(in);
        for (const auto& e : j) {
            Installed mod;
            mod.modId = e.value("modId", 0);
            mod.fileId = e.value("fileId", 0);
            mod.name = e.value("name", std::string("?"));
            mod.fileName = e.value("fileName", std::string());
            mod.game = e.value("game", std::string());
            for (const auto& f : e.value("files", nlohmann::json::array())) {
                mod.files.push_back(f.get<std::string>());
            }
            list.push_back(mod);
        }
    } catch (...) {
    }
    return list;
}

inline void WriteInstalled(const std::vector<Installed>& list) {
#ifndef __EMSCRIPTEN__
    std::lock_guard<std::mutex> guard(ModFinderPc::IndexLock());
#endif
    nlohmann::json j = nlohmann::json::array();
    for (const auto& mod : list) {
        j.push_back({ { "modId", mod.modId },
                      { "fileId", mod.fileId },
                      { "name", mod.name },
                      { "fileName", mod.fileName },
                      { "game", mod.game },
                      { "files", mod.files } });
    }
    std::filesystem::create_directories(kModsDir);
    std::ofstream out(std::string(kModsDir) + "/mergeship-mods.json", std::ios::binary);
    out << j.dump(1);
}

// The mod archives in the mods folder (UTF-8 paths, as the list of installs names them), without those leaving at the
// next start
inline std::vector<std::string> ModFiles() {
    std::vector<std::string> files;
#ifdef __EMSCRIPTEN__
    const std::vector<std::string> leaving;
#else
    const std::vector<std::string> leaving = ModFinderPc::PendingRemovals();
#endif
    std::error_code error;
    if (!std::filesystem::exists(kModsDir, error)) {
        return files;
    }
    for (const auto& entry : std::filesystem::recursive_directory_iterator(kModsDir, error)) {
        const std::u8string name = entry.path().generic_u8string(); // (generic_string throws on names it can't spell)
        const std::string path(reinterpret_cast<const char*>(name.data()), name.size());
        if (!entry.is_regular_file(error) ||
            (!path.ends_with(".otr") && !path.ends_with(".o2r") && !path.ends_with(".ootrs"))) {
            continue;
        }
        if (std::find(leaving.begin(), leaving.end(), path) == leaving.end()) {
            files.push_back(path);
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

// The models more than one mod replaces (ModConflicts.hpp), looked at again when the mods folder changed (checked at
// most once a second; never while an install writes into it).
inline void RefreshConflicts(bool now = false) {
    State& s = S();
    if (s.installing || (!now && (ImGui::GetTime() - s.conflictsChecked < 1.0))) {
        return;
    }
    s.conflictsChecked = ImGui::GetTime();
    std::vector<std::string> files;
    std::string signature;
    for (const std::string& file : ModFiles()) {
        if (file.ends_with(".ootrs")) {
            continue; // (randomizer model packs: a whole model of their own, loaded another way)
        }
        std::error_code error;
        const std::filesystem::path path = ModConflictsDetail::PathFromUtf8(file);
        const uintmax_t size = std::filesystem::file_size(path, error);
        const auto time = std::filesystem::last_write_time(path, error);
        signature += file + "|" + std::to_string(size) + "|" + std::to_string(time.time_since_epoch().count()) + "\n";
        files.push_back(file);
    }
    if (!now && (signature == s.conflictsSignature)) {
        return;
    }
    s.conflictsSignature = signature;
    s.conflicts = FindModelConflicts(ModConflictsDetail::PathFromUtf8(kModsDir), files);
}

// The Mod Finder install holding `file`, or -1 (a mod put in the mods folder some other way)
inline int InstallOf(const std::vector<Installed>& list, const std::string& file) {
    for (size_t i = 0; i < list.size(); i++) {
        if (std::find(list[i].files.begin(), list[i].files.end(), file) != list[i].files.end()) {
            return (int)i;
        }
    }
    return -1;
}

// An install's name; for another mod its path in the mods folder
inline std::string ModLabel(const std::vector<Installed>& list, const std::string& file) {
    const int index = InstallOf(list, file);
    if (index >= 0) {
        return list[(size_t)index].name;
    }
    const size_t skip = strlen(kModsDir) + 1;
    return (file.size() > skip) ? file.substr(skip) : file;
}

// Takes a Mod Finder install out: its files and its line in the list. -> its name
inline std::string RemoveInstalled(std::vector<Installed>& list, size_t index) {
    const Installed mod = list[index];
#ifdef __EMSCRIPTEN__
    for (const auto& file : mod.files) {
        std::error_code error;
        std::filesystem::remove(file, error);
    }
#else
    ModFinderPc::RemoveFiles(mod.files); // (a mod this session loaded goes at the next start)
#endif
    list.erase(list.begin() + (long)index);
    WriteInstalled(list);
#ifdef __EMSCRIPTEN__
    emscripten_run_script("Module.msModSync && Module.msModSync()");
#endif
    return mod.name;
}

// A mod put in the mods folder some other way, taken out of it: moved to mods-removed beside the mods folder, where
// neither game loads it and the player still has it. One the running games hold open moves when MergeShip next starts
// (ModFinderPc::MoveOutLater; host/main.cpp, ApplyModRemovals). -> what happened
inline std::string MoveOut(const std::string& file, const std::string& label) {
    namespace fs = std::filesystem;
    const fs::path from = ModConflictsDetail::PathFromUtf8(file);
    const fs::path dir = ModConflictsDetail::PathFromUtf8(kModsDir).parent_path() / "mods-removed";
    std::error_code error;
    fs::create_directories(dir, error);
    fs::path to = dir / from.filename();
    for (int n = 2; fs::exists(to, error) && (n < 1000); n++) {
        const std::string number = " (" + std::to_string(n) + ")";
        to = dir / (from.stem().u8string() + std::u8string(number.begin(), number.end()) + from.extension().u8string());
    }
    error.clear();
    fs::rename(from, to, error);
    if (!error) {
#ifdef __EMSCRIPTEN__
        emscripten_run_script("Module.msModSync && Module.msModSync()");
#endif
        return "Moved " + label + " to the mods-removed folder.";
    }
#ifndef __EMSCRIPTEN__
    if (ModFinderPc::MoveOutLater(file)) {
        return label + " is in use: it moves to the mods-removed folder when MergeShip starts again.";
    }
#endif
    return "Couldn't move " + label + " (" + error.message() + ").";
}

// "A, B and C"
inline std::string ModLabels(const std::vector<Installed>& list, const std::vector<std::string>& mods) {
    std::string text;
    for (size_t i = 0; i < mods.size(); i++) {
        text += (i == 0) ? "" : (i + 1 == mods.size()) ? " and " : ", ";
        text += ModLabel(list, mods[i]);
    }
    return text;
}

// Under the install status on the lists and a mod's page: a line for each model more than one mod replaces, and the
// way to the Installed tab, where the player keeps one
inline void DrawConflictNotice() {
    State& s = S();
    RefreshConflicts();
    if (s.conflicts.empty() || (s.tab == 2)) {
        return;
    }
    const std::vector<Installed> list = ReadInstalled();
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.35f, 1.0f));
    for (const ModelConflict& conflict : s.conflicts) {
        ImGui::TextWrapped("%zu mods replace %s: %s. Their parts mix and the model breaks (a black face, missing "
                           "hands): keep one.",
                           conflict.mods.size(), conflict.label.c_str(), ModLabels(list, conflict.mods).c_str());
    }
    ImGui::PopStyleColor();
    if (ImGui::Button("Choose which to keep##ModFinderConflicts")) {
        s.tab = 2;
        Reset();
    }
}

// At the top of the Installed tab: each model more than one mod replaces, its mods, and a button to take each one out
inline void DrawConflicts(std::vector<Installed>& list) {
    State& s = S();
    RefreshConflicts();
    if (!s.conflictsMessage.empty()) {
        ImGui::TextColored(ImVec4(0.5f, 0.9f, 0.5f, 1.0f), "%s", s.conflictsMessage.c_str());
    }
    if (s.conflicts.empty()) {
        return;
    }
    ImGui::SeparatorText("Mods that replace the same model");
    ImGui::TextWrapped("Two mods for one model mix: the files both have come from the one loaded last, the files only "
                       "one has stay too, and the model breaks (a black face, missing hands). Keep one of each:");
    bool changed = false;
    for (size_t c = 0; (c < s.conflicts.size()) && !changed; c++) {
        const ModelConflict conflict = s.conflicts[c]; // (a copy: a button below looks at the folder again)
        ImGui::PushID((int)c);
        std::string title = conflict.label;
        title[0] = (char)std::toupper((unsigned char)title[0]);
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.35f, 1.0f), "%s", title.c_str());
        for (size_t m = 0; (m < conflict.mods.size()) && !changed; m++) {
            const std::string& file = conflict.mods[m];
            ImGui::PushID((int)m);
            const int index = InstallOf(list, file);
            const std::string label = ModLabel(list, file);
            ImGui::BulletText("%s", label.c_str());
            ImGui::SameLine();
            ImGui::BeginDisabled(s.installing);
            if (index >= 0) {
                if (ImGui::SmallButton("Remove")) {
                    s.conflictsMessage = "Removed " + RemoveInstalled(list, (size_t)index) + ".";
                    changed = true;
                }
            } else if (ImGui::SmallButton("Move out of the mods folder")) {
                s.conflictsMessage = MoveOut(file, label);
                changed = true;
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::PopID();
    }
    ImGui::Separator();
    if (changed) {
        s.needRestart = true;
        RefreshConflicts(true);
    }
}

inline void DrawInstallStatus() {
    State& s = S();
    PollInstall();
    if (s.installing) {
        const float fraction = s.installTotal > 0 ? (float)(s.installDone / s.installTotal) : 0.0f;
        ImGui::ProgressBar(s.installTotal > 0 ? fraction : -1.0f * (float)ImGui::GetTime(), ImVec2(-1, 0),
                           s.installTotal > 0 ? (Size(s.installDone) + " / " + Size(s.installTotal)).c_str() : "");
        ImGui::TextWrapped("%s", s.installMessage.c_str());
    } else if (!s.installMessage.empty()) {
        if (s.installOk) {
            ImGui::TextColored(ImVec4(0.5f, 0.9f, 0.5f, 1.0f), "%s", s.installMessage.c_str());
        } else {
            ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.55f, 1.0f), "%s", s.installMessage.c_str());
        }
    }
    if (s.needRestart && !s.installing) {
#ifdef __EMSCRIPTEN__
        ImGui::TextWrapped("Mods load when the game starts. Save first: restarting reloads the page.");
        if (ImGui::Button("Restart the game to load the mods##ModFinderRestart", ImVec2(-1, 0))) {
            emscripten_run_script("Module.msModRestart && Module.msModRestart()");
        }
#else
        ImGui::TextWrapped("Mods load when the game starts: save, close MergeShip and open it again.");
#endif
    }
    DrawConflictNotice();
}

inline void DrawInstalledTab() {
    State& s = S();
    std::vector<Installed> list = ReadInstalled();
    DrawConflicts(list); // (models more than one mod replaces: keep one)
    if (list.empty()) {
        ImGui::TextWrapped("No mods installed from here yet. Pick a game above and install one.");
    }
    for (size_t i = 0; i < list.size(); i++) {
        const Installed& mod = list[i];
        ImGui::PushID((int)i);
        ImGui::TextWrapped("%s", mod.name.c_str());
        ImGui::TextDisabled("%s - %zu file(s) in mods/%s", mod.fileName.c_str(), mod.files.size(), mod.game.c_str());
        ImGui::BeginDisabled(s.installing);
        const bool remove = ImGui::Button("Remove");
        ImGui::EndDisabled();
        if (remove) {
            const std::string removedName = RemoveInstalled(list, i);
            // (the last install's line would still say this mod is installed)
            s.installOk = true;
            s.installMessage = "Removed " + removedName + ".";
            s.needRestart = true;
            s.conflictsMessage.clear();
            RefreshConflicts(true);
            ImGui::PopID();
            break;
        }
        ImGui::Separator();
        ImGui::PopID();
    }
    // mods put there some other way (copied from PC): listed, the game's Mod Menu manages them
    std::vector<std::string> others;
    for (const std::string& path : ModFiles()) {
        if (InstallOf(list, path) < 0) {
            others.push_back(path.substr(strlen(kModsDir) + 1));
        }
    }
    if (!others.empty()) {
        ImGui::SeparatorText("Other mods in the mods folder");
        for (const auto& name : others) {
            ImGui::BulletText("%s", name.c_str());
        }
    }
    ImGui::TextDisabled("Turn mods on and off, and order them, in Settings -> Mod Menu.");
}

inline void DrawModPage() {
    State& s = S();
    ModPage& page = s.modPage;
    if (ImGui::Button("< Back to the list##ModFinderBack")) {
        s.showPage = false;
        return;
    }
    if (page.loading) {
        ImGui::TextDisabled("Opening the mod...");
        return;
    }
    if (!page.error.empty()) {
        ImGui::TextWrapped("%s", page.error.c_str());
        return;
    }
    ImGui::SeparatorText(page.name.c_str());
    const float width = std::min(ImGui::GetContentRegionAvail().x, 530.0f);
    if (!page.image.empty()) {
        DrawImage(page.image, width, width * 0.6f);
    }
    ImGui::TextDisabled("by %s  |  %d likes  |  %d downloads  |  gamebanana.com/mods/%d", page.author.c_str(),
                        page.likes, page.downloads, page.id);
    DrawInstallStatus();
    ImGui::SeparatorText("Files");
    if (page.files.empty()) {
        ImGui::TextWrapped("This mod has no files to download here.");
    }
    for (size_t i = 0; i < page.files.size(); i++) {
        const FileEntry& file = page.files[i];
        ImGui::PushID((int)i);
        ImGui::TextWrapped("%s (%s)", file.name.c_str(), Size(file.size).c_str());
        if (!file.description.empty()) {
            ImGui::TextDisabled("%s", file.description.c_str());
        }
        if (!file.analysis.empty() && file.analysis != "ok") {
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.4f, 1.0f), "GameBanana's file check: %s", file.analysis.c_str());
        }
#ifdef __EMSCRIPTEN__
        if (file.size > 400.0 * 1024 * 1024) {
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.4f, 1.0f),
                               "A big download: unpacking it in the browser needs a lot of memory.");
        }
#endif
        ImGui::BeginDisabled(s.installing);
        if (ImGui::Button("Install", ImVec2(-1, 0))) {
            Install(page, file);
        }
        ImGui::EndDisabled();
        ImGui::Separator();
        ImGui::PopID();
    }
    if (!page.text.empty()) {
        ImGui::SeparatorText("About");
        ImGui::TextWrapped("%s", page.text.c_str());
    }
}

inline void DrawList() {
    State& s = S();
    const float searchWidth = std::max(120.0f, ImGui::GetContentRegionAvail().x - 260.0f);
    ImGui::SetNextItemWidth(searchWidth);
    const bool enter = ImGui::InputTextWithHint("##ModFinderSearch", "Search GameBanana...", s.search, sizeof(s.search),
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Search##ModFinderGo") || enter) {
        s.activeSearch = s.search;
        Reset();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(150.0f);
    ImGui::BeginDisabled(!s.activeSearch.empty());
    if (ImGui::Combo("##ModFinderSort", &s.sort, kSortNames, IM_ARRAYSIZE(kSortNames))) {
        Reset();
    }
    ImGui::EndDisabled();
    if (!s.activeSearch.empty()) {
        ImGui::TextDisabled("Results for \"%s\"", s.activeSearch.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Clear##ModFinderClear")) {
            s.search[0] = '\0';
            s.activeSearch.clear();
            Reset();
        }
    }
    DrawInstallStatus();
    if (s.wantList) {
        s.wantList = false;
        LoadList();
    }
    for (const ModEntry& mod : s.mods) {
        ImGui::PushID(mod.id);
        DrawImage(mod.thumb, 132.0f, 74.0f);
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextWrapped("%s", mod.name.c_str());
        ImGui::TextDisabled("by %s  |  %d likes%s%s", mod.author.c_str(), mod.likes, mod.category.empty() ? "" : "  |  ",
                            mod.category.c_str());
        if (ImGui::Button("Open")) {
            OpenMod(mod.id);
        }
        ImGui::EndGroup();
        ImGui::Separator();
        ImGui::PopID();
    }
    if (s.loading) {
        ImGui::TextDisabled("Loading GameBanana's mods...");
    } else if (!s.error.empty()) {
        ImGui::TextWrapped("%s", s.error.c_str());
        if (ImGui::Button("Try again##ModFinderRetry")) {
            LoadList();
        }
    } else if (s.mods.empty()) {
        ImGui::TextDisabled("No mods found.");
    } else if (s.total < 0 || (int)s.mods.size() < s.total) {
        if (ImGui::Button("Load more##ModFinderMore", ImVec2(-1, 0))) {
            LoadList();
        }
    }
}

} // namespace Detail

inline void Draw() {
    using namespace Detail;
    State& s = S();
#ifndef __EMSCRIPTEN__
    ModFinderPc::Pump();
#endif
    ImGui::TextWrapped("GameBanana's mods for both games, installed for you: pick one, press Install, and it lands in "
                       "the mods folder (mods/oot or mods/mm) for the next start.");
    const char* tabs[] = { kGames[0].label, kGames[1].label, "Installed" };
    for (int i = 0; i < 3; i++) {
        if (i > 0) {
            ImGui::SameLine();
        }
        const bool active = (s.tab == i);
        if (active) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        if (ImGui::Button(tabs[i]) && !active) {
            s.tab = i;
            Reset();
        }
        if (active) {
            ImGui::PopStyleColor();
        }
    }
    ImGui::Separator();
    if (s.tab == 2) {
        DrawInstallStatus();
        DrawInstalledTab();
    } else if (s.showPage) {
        DrawModPage();
    } else {
        DrawList();
    }
}

#endif

} // namespace MergeShip::ModFinder
