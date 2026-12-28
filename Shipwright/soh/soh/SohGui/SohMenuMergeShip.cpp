#include "SohMenu.h"
#include <libultraship/bridge/consolevariablebridge.h>
#include "soh/MergeShip/MergeShipPort3ds.h" // MergeShip2: MERGESHIP_PORT3DS (the 3DS port, off for now)
#include <mergeship/AnchorNet.h> // MergeShip2: the Anchor options both games share
#include <mergeship/EngineApi.h> // MergeShip2: MS_CVAR_SHARE_FIRST_CYCLE
#ifdef MERGESHIP_HOSTED
#include <mergeship/MenuMirror.hpp> // MergeShip2 (BUG-0096): Termina's settings in this menu
// soh/MergeShip/EngineExport.cpp: 2Ship's menu as plain data and its CVars (NULL before 2Ship has started).
const MsMenuMirror* MergeShip_OtherMenuMirror();
Ship::ConsoleVariable* MergeShip_OtherConsoleVariables();
#endif

extern "C" {
#include "variables.h" // MergeShip2: IS_RANDO (the singleplayer options are locked on randomizer files)
}

// MergeShip2: the Skull Kid seed loader (SkullKid_* below)
#include <filesystem>
#include <fstream>
#include <mutex>
#include <regex>
#include <thread>
#include <nlohmann/json.hpp>
#include <ship/Context.h>
#include "soh/ShipInit.hpp"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/Network/Anchor/Anchor.h"
#include "soh/MergeShip/MergeShipTerminaRando.h" // MergeShip_Termina_UnwrapSeed
#include "soh/Enhancements/randomizer/settings.h"   // (browser: the settings sent with a seed request)
#ifdef __EMSCRIPTEN__
#include <cstring>
#include <emscripten/fetch.h> // (browser: the seed download)
#include <emscripten.h>
#endif
bool MergeShip_HttpGet(const std::string& url, std::string& out, std::string& err, size_t maxBytes); // MergeShipMMExtract.cpp
bool Rando_HandleSpoilerDrop(char* filePath);                                                          // randomizer.cpp

// MergeShip2 -- the "Mergeship" menu: every Majora's Mask feature MergeShip adds is an optional
// enhancement toggled here. Each option is the CVar its feature already reads; defaults match.

namespace SohGui {

extern std::shared_ptr<SohMenu> mSohMenu;
using namespace UIWidgets;

// MergeShip2 (soh_fd): the dropdowns of the "Forms & Fierce Deity" page. The values are the ones MergeShipSohFd.h
// names (MERGESHIP_FLIPS_*, MERGESHIP_MOMENTUM_*, MERGESHIP_DOGS_*); keep them in sync.
static const std::map<int32_t, const char*> sMMFlipsValues = {
    { 0, "Off" },
    { 1, "Majora's Mask" },
    { 2, "Cosmetic" },
};
static const std::map<int32_t, const char*> sMMLedgeMomentumValues = {
    { 0, "Off" },
    { 1, "All" },
    { 2, "Forms Only" },
};
static const std::map<int32_t, const char*> sMMRollDamageValues = {
    { 0, "Off" },
    { 1, "Human" },
    { 2, "Forms" },
    { 3, "All" },
};
static const std::map<int32_t, const char*> sBunnyHoodFitValues = {
    { 0, "Off" },
    { 1, "Adult" },
    { 2, "Fierce Deity" },
    { 3, "Both" },
};
static const std::map<int32_t, const char*> sDogReactionValues = {
    { 0, "None" },
    { 1, "All" },
    { 2, "All But Richard" },
    { 3, "Only Richard" },
};
// MergeShip2: the renderer's styles (libultraship fast/interpreter.h RenderStyle, in that order).
static const std::map<int32_t, const char*> sRenderStyleValues = {
    { 0, "Off" },      { 1, "Toon" },   { 2, "Flat Colour" }, { 3, "Toon + Flat Colour" },
    { 4, "Low Poly" }, { 5, "16-bit" }, { 6, "8-bit" },
};
// MergeShip2 (soh_fd): MergeShipFormColors.cpp's CVAR_FORM_COLORS_* values.
static const std::map<int32_t, const char*> sFormTunicColorsValues = {
    { 0, "Off" },
    { 1, "Deku, Goron, Zora" },
    { 2, "All" },
};
static const std::map<int32_t, const char*> sFdUnrestrictItemsValues = {
    { 0, "Off" },
    { 1, "Deku Nuts, Bombs & Spells" },
    { 2, "All (Except Swords + Shields)" },
};

// MergeShip2 (user 2026-12-14: "find a way to load randomizer jsons thru discord"): Skull Kid, the seed bot in
// Discord, posts every seed as a .json with a code (SK-XXXXXX), also kept at odysseyapp.fun/skullkid/seeds/. A code or
// the .json's Discord link typed here is downloaded (MergeShip_HttpGet, a worker thread), saved in Randomizer/ and
// loaded like a spoiler file dropped on the window (the next new save file plays it). With "Join the Seed's Anchor
// Room" the Anchor room becomes skullkid-<code>, so everyone on one seed meets in one room (Anchor reconnects if on).
namespace {
struct SkullKidState {
    std::mutex lock;
    bool busy = false, ready = false;
    std::string code, data, status;
};
SkullKidState* sSkullKid = new SkullKidState(); // (never freed: a download may outlive the menu)
char sSkullKidInput[512] = "";

std::string SkullKid_Case(std::string s, bool upper) {
    for (char& c : s) {
        c = (char)(upper ? toupper((unsigned char)c) : tolower((unsigned char)c));
    }
    return s;
}

// a code ("SK-4F7Q2D", "sk4f7q2d", "4F7Q2D") or a link to the .json -> the URL, and the code when there is one
bool SkullKid_Resolve(std::string in, std::string& url, std::string& code, std::string& err) {
    in = std::regex_replace(in, std::regex("^\\s+|\\s+$"), "");
    std::smatch m;
    if (std::regex_match(in, m, std::regex("^(?:[Ss][Kk]-?)?([A-Za-z0-9]{6})$"))) {
        code = "SK-" + SkullKid_Case(m[1].str(), true);
        url = "https://odysseyapp.fun/skullkid/seeds/" + code + ".json";
#ifdef __EMSCRIPTEN__
        // Inside Discord's Activity the page may only reach its own origin: the Skull Kid app's URL mapping
        // "/" -> odysseyapp.fun/skullkid serves the same file at /seeds/<code>.json there.
        if (emscripten_run_script_int("location.hostname.endsWith('.discordsays.com') ? 1 : 0") != 0) {
            url = "/seeds/" + code + ".json";
        }
#endif
        return true;
    }
    if (std::regex_match(in, std::regex("^https://(cdn\\.discordapp\\.com|media\\.discordapp\\.net|odysseyapp\\.fun)/\\S+$"))) {
        url = in;
        code = std::regex_search(in, m, std::regex("(SK-[A-Za-z0-9]{6})\\.json")) ? SkullKid_Case(m[1].str(), true) : "";
        return true;
    }
    err = "Type a seed code like SK-4F7Q2D, or paste the .json's Discord link.";
    return false;
}

// a finished download (any thread, or the Fetch API's callback): handed to the menu, which loads it
void SkullKid_Done(const std::string& code, bool ok, std::string data, const std::string& err) {
    std::lock_guard<std::mutex> g(sSkullKid->lock);
    sSkullKid->busy = false;
    sSkullKid->ready = ok;
    sSkullKid->code = code;
    sSkullKid->data = std::move(data);
    if (!ok) {
        sSkullKid->status = "Couldn't get the seed: " + err + ".";
    }
}

void SkullKid_Start() {
    std::string url, code, err;
    if (!SkullKid_Resolve(sSkullKidInput, url, code, err)) {
        std::lock_guard<std::mutex> g(sSkullKid->lock);
        sSkullKid->status = err;
        return;
    }
    {
        std::lock_guard<std::mutex> g(sSkullKid->lock);
        if (sSkullKid->busy) {
            return;
        }
        sSkullKid->busy = true;
        sSkullKid->ready = false;
        sSkullKid->status = "Fetching " + (code.empty() ? std::string("the seed") : code) + "...";
    }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    // (browser, single-threaded: the Fetch API's callbacks instead of a worker thread)
    emscripten_fetch_attr_t attr;
    emscripten_fetch_attr_init(&attr);
    strcpy(attr.requestMethod, "GET");
    attr.attributes = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY | EMSCRIPTEN_FETCH_REPLACE;
    attr.userData = new std::string(code);
    attr.onsuccess = [](emscripten_fetch_t* fetch) {
        std::string* code = static_cast<std::string*>(fetch->userData);
        SkullKid_Done(*code, fetch->status == 200, std::string(fetch->data, (size_t)fetch->numBytes),
                      fetch->status == 404 ? "no seed with that code" : "the server answered " + std::to_string(fetch->status));
        delete code;
        emscripten_fetch_close(fetch);
    };
    attr.onerror = [](emscripten_fetch_t* fetch) {
        std::string* code = static_cast<std::string*>(fetch->userData);
        SkullKid_Done(*code, false, std::string(),
                      fetch->status == 404 ? "no seed with that code"
                      : fetch->status == 0 ? "could not reach the server"
                                           : "the server answered " + std::to_string(fetch->status));
        delete code;
        emscripten_fetch_close(fetch);
    };
    emscripten_fetch(&attr, url.c_str());
#else
    std::thread([url, code]() {
        std::string data, err;
        const bool ok = MergeShip_HttpGet(url, data, err, 32u << 20);
        SkullKid_Done(code, ok, std::move(data), err);
    }).detach();
#endif
}

// (main thread, from the menu) a downloaded seed -> Randomizer/<code>.json, loaded like a dropped spoiler file
void SkullKid_Finish() {
    std::string code, data;
    {
        std::lock_guard<std::mutex> g(sSkullKid->lock);
        if (!sSkullKid->ready) {
            return;
        }
        sSkullKid->ready = false;
        code = sSkullKid->code;
        data = std::move(sSkullKid->data);
    }
    std::string status;
    try {
        const nlohmann::json file = nlohmann::json::parse(data);
        const nlohmann::json& seed = MergeShip_Termina_UnwrapSeed(file);
        if (!seed.contains("version") || !seed.contains("finalSeed")) {
            throw std::runtime_error("it has no randomizer seed in it");
        }
        const std::string name =
            code.empty() ? "discord-" + std::to_string(std::hash<std::string>{}(data) % 1000000000ull) : code;
        const std::filesystem::path dir = Ship::Context::GetPathRelativeToAppDirectory("Randomizer");
        std::filesystem::create_directories(dir);
        std::string path = (dir / (name + ".json")).string();
        {
            std::ofstream out(path, std::ios::binary);
            out.write(data.data(), (std::streamsize)data.size());
        }
        if (!Rando_HandleSpoilerDrop(path.data())) {
            throw std::runtime_error("the randomizer didn't accept it");
        }
        status = "Loaded " + (code.empty() ? std::string("the seed") : code) + ". Make a new save file to play it.";
        if (!code.empty() && CVarGetInteger(CVAR_ENHANCEMENT("MergeShip.SkullKidJoinRoom"), 1)) {
            const std::string room = "skullkid-" + SkullKid_Case(code, false);
            // (already in it -- the Discord page sets the seed's room before the game starts -- no reconnect)
            const bool moved = room != CVarGetString(CVAR_REMOTE_ANCHOR("RoomId"), "");
            CVarSetString(CVAR_REMOTE_ANCHOR("RoomId"), room.c_str());
            if (moved && (Anchor::Instance != nullptr) && Anchor::Instance->isEnabled) {
                Anchor::Instance->Disable();
                Anchor::Instance->Enable();
            }
            status += " Anchor room: " + room + ".";
        }
        Ship::Context::GetRawInstance()->GetWindow()->GetGui()->SaveConsoleVariablesNextFrame();
    } catch (const std::exception& e) {
        status = std::string("That isn't a seed this game can load: ") + e.what() + ".";
    }
    std::lock_guard<std::mutex> g(sSkullKid->lock);
    sSkullKid->status = status;
}

void SkullKid_Draw() {
    SkullKid_Finish();
    bool busy;
    std::string status;
    {
        std::lock_guard<std::mutex> g(sSkullKid->lock);
        busy = sSkullKid->busy;
        status = sSkullKid->status;
    }
    ImGui::TextWrapped("Skull Kid, the seed bot on Discord, posts every seed as a .json with a code. Type the code "
                       "(or paste the .json's link) and load it, then make a new save file.");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
    const bool enter = ImGui::InputTextWithHint("##SkullKidCode", "SK-XXXXXX or a link to the .json", sSkullKidInput,
                                                sizeof(sSkullKidInput), ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::BeginDisabled(busy);
    if (ImGui::Button(busy ? "Fetching...##SkullKidLoad" : "Load Seed##SkullKidLoad",
                      ImVec2(ImGui::GetContentRegionAvail().x, 0)) ||
        (enter && !busy)) {
        SkullKid_Start();
    }
    ImGui::EndDisabled();
    if (!status.empty()) {
        ImGui::TextWrapped("%s", status.c_str());
    }
}

#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
// The randomizer's Generate in the browser (randomizer.cpp GenerateRandomizer). The browser build runs on one thread,
// and generating there froze the page for minutes (the PC takes ~30 s with Termina in the shuffle). Instead Skull Kid
// makes it: this game's Randomizer settings (every setting of its menu and the starting inventory, the enabled tricks
// and excluded locations) go to his request service (SkullKid/vps/skullkid_api.py, the options page's), the bot makes
// the seed with MergeShip on PC, and the finished seed is downloaded and loaded like a typed code (SkullKid_Start).
// The game keeps running meanwhile; the Skull Kid Seeds page shows the progress.
struct SkullKidGen {
    bool active = false, inFlight = false;
    std::string id;
    double nextPoll = 0.0;
    int polls = 0;
    void (*done)(bool) = nullptr;
};
SkullKidGen sGen;

std::string SkullKid_ApiBase() {
    // (inside Discord's Activity only the page's own origin: the app's mapping "/" -> odysseyapp.fun/skullkid)
    return emscripten_run_script_int("location.hostname.endsWith('.discordsays.com') ? 1 : 0") != 0
               ? "/api/"
               : "https://odysseyapp.fun/skullkid/api/";
}

void SkullKid_SetStatus(const std::string& status) {
    std::lock_guard<std::mutex> g(sSkullKid->lock);
    sSkullKid->status = status;
}

void SkullKid_GenEnd(bool ok, const std::string& status) {
    sGen.active = false;
    sGen.inFlight = false;
    if (!status.empty()) {
        SkullKid_SetStatus(status);
    }
    if (sGen.done != nullptr) {
        auto done = sGen.done;
        sGen.done = nullptr;
        done(ok);
    }
}

struct SkullKidFetch {
    std::string body;
    void (*callback)(int status, const std::string& data);
};

void SkullKid_Fetch(const char* method, const std::string& url, std::string body,
                    void (*callback)(int status, const std::string& data)) {
    emscripten_fetch_attr_t attr;
    emscripten_fetch_attr_init(&attr);
    strcpy(attr.requestMethod, method);
    attr.attributes = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY | EMSCRIPTEN_FETCH_REPLACE;
    auto* request = new SkullKidFetch{ std::move(body), callback };
    attr.userData = request;
    static const char* sJsonHeaders[] = { "Content-Type", "application/json", nullptr };
    if (!request->body.empty()) {
        attr.requestHeaders = sJsonHeaders;
        attr.requestData = request->body.data();
        attr.requestDataSize = request->body.size();
    }
    auto finished = [](emscripten_fetch_t* fetch) {
        auto* request = static_cast<SkullKidFetch*>(fetch->userData);
        const std::string data = (fetch->data != nullptr) ? std::string(fetch->data, (size_t)fetch->numBytes) : "";
        const int status = fetch->status;
        auto callback = request->callback;
        delete request;
        emscripten_fetch_close(fetch);
        callback(status, data);
    };
    attr.onsuccess = finished;
    attr.onerror = finished;
    emscripten_fetch(&attr, url.c_str());
}

void SkullKid_CollectSettings(const Rando::OptionGroup& group, nlohmann::json& out) {
    if (group.GetContainsType() == Rando::OptionGroupType::SUBGROUP) {
        for (const Rando::OptionGroup* sub : group.GetSubGroups()) {
            if (sub != nullptr) {
                SkullKid_CollectSettings(*sub, out);
            }
        }
        return;
    }
    for (Rando::Option* option : group.GetOptions()) {
        if (option == nullptr || option->GetCVarName().empty()) {
            continue;
        }
        out[option->GetCVarName()] =
            CVarGetInteger(option->GetCVarName().c_str(), (int32_t)option->GetMenuOptionDefault());
    }
}

std::string SkullKid_Error(int status, const std::string& data) {
    try {
        const nlohmann::json j = nlohmann::json::parse(data);
        if (j.contains("error") && j["error"].is_string()) {
            return j["error"].get<std::string>();
        }
    } catch (...) {
    }
    return status == 0 ? std::string("could not reach Skull Kid") : "Skull Kid answered " + std::to_string(status);
}

// (every frame, from the frame hook) the request's state, every 3 s
void SkullKid_GenPoll() {
    if (!sGen.active || sGen.inFlight || sGen.id.empty() || emscripten_get_now() < sGen.nextPoll) {
        return;
    }
    if (++sGen.polls > 300) { // 15 minutes
        SkullKid_GenEnd(false, "Skull Kid never finished the seed. Try again later.");
        return;
    }
    sGen.inFlight = true;
    SkullKid_Fetch("GET", SkullKid_ApiBase() + "status/" + sGen.id, "", [](int status, const std::string& data) {
        sGen.inFlight = false;
        sGen.nextPoll = emscripten_get_now() + 3000.0;
        if (status != 200) {
            if (status == 0) {
                return; // (the network blinked: ask again)
            }
            SkullKid_GenEnd(false, "Couldn't make the seed: " + SkullKid_Error(status, data) + ".");
            return;
        }
        try {
            const nlohmann::json j = nlohmann::json::parse(data);
            const std::string state = j.value("state", "");
            if (state == "queued") {
                const int position = j.value("position", 1);
                SkullKid_SetStatus(position > 1 ? "Skull Kid has " + std::to_string(position - 1) +
                                                      " seed(s) to make before yours..."
                                                : "Skull Kid is about to make your seed...");
            } else if (state == "working") {
                SkullKid_SetStatus("Skull Kid is making your seed (about half a minute)... Hee hee!");
            } else if (state == "done") {
                const std::string code = j.value("code", "");
                SkullKid_GenEnd(true, "");
                snprintf(sSkullKidInput, sizeof(sSkullKidInput), "%s", code.c_str());
                SkullKid_Start(); // download and load it, like a typed code
            } else {
                SkullKid_GenEnd(false, "Couldn't make the seed: " + j.value("error", std::string("it failed")) + ".");
            }
        } catch (const std::exception& e) {
            SkullKid_GenEnd(false, std::string("Couldn't read Skull Kid's answer: ") + e.what() + ".");
        }
    });
}
#endif

// At start: a code the page handed over (odysseyapp.fun/mergeship/play/?seed=SK-XXXXXX puts it in the
// MergeShip.SkullKidAutoLoad setting) is fetched and loaded; every frame, a finished download is loaded even with the
// menu closed (the frame hook runs on the title and file select screens too).
void SkullKid_Init() {
    static bool sRegistered = false;
    if (sRegistered) {
        return;
    }
    sRegistered = true;
    const char* pending = CVarGetString(CVAR_ENHANCEMENT("MergeShip.SkullKidAutoLoad"), "");
    if ((pending != nullptr) && (pending[0] != '\0')) {
        snprintf(sSkullKidInput, sizeof(sSkullKidInput), "%s", pending);
        CVarClear(CVAR_ENHANCEMENT("MergeShip.SkullKidAutoLoad"));
        SkullKid_Start();
    }
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnGameFrameUpdate>([]() {
        SkullKid_Finish();
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
        SkullKid_GenPoll();
#endif
    });
}
RegisterShipInitFunc sSkullKidInit(SkullKid_Init, {});
} // namespace

#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
// randomizer.cpp GenerateRandomizer (browser): Skull Kid makes the seed. -> false when a request is already on its way.
// `done` runs when it's made (true; the download and load follow at once) or failed (false).
bool SkullKid_GenerateSeed(const std::string& seed, void (*done)(bool)) {
    if (sGen.active) {
        return false;
    }
    nlohmann::json settings = nlohmann::json::object();
    auto randoSettings = Rando::Settings::GetInstance();
    for (RandomizerSettingGroupKey key : { RSG_MENU_SIDEBAR_LOGIC_ACCESS, RSG_MENU_SIDEBAR_DUNGEONS,
                                           RSG_MENU_SIDEBAR_SHUFFLES, RSG_MENU_SIDEBAR_HINTS_TRAPS,
                                           RSG_MENU_SIDEBAR_MERGESHIP, RSG_STARTING_INVENTORY }) {
        SkullKid_CollectSettings(randoSettings->GetOptionGroup(key), settings);
    }
    nlohmann::json strings = nlohmann::json::object();
    for (const char* name : { CVAR_RANDOMIZER_SETTING("EnabledTricks"), CVAR_RANDOMIZER_SETTING("ExcludedLocations") }) {
        strings[name] = CVarGetString(name, "");
    }
    static const std::string sInstance =
        "game-" + std::to_string((uint64_t)(emscripten_get_now() * 1000.0) ^ (uint64_t)(uintptr_t)&sGen);
    const nlohmann::json body = { { "settings", settings }, { "strings", strings }, { "seed", seed },
                                  { "instance", sInstance } };
    sGen = SkullKidGen{};
    sGen.active = true;
    sGen.inFlight = true;
    sGen.done = done;
    SkullKid_SetStatus("Asking Skull Kid for a seed with your settings...");
    SkullKid_Fetch("POST", SkullKid_ApiBase() + "request", body.dump(), [](int status, const std::string& data) {
        sGen.inFlight = false;
        if (status != 200) {
            SkullKid_GenEnd(false, "Couldn't ask Skull Kid for a seed: " + SkullKid_Error(status, data) + ".");
            return;
        }
        try {
            sGen.id = nlohmann::json::parse(data).value("id", "");
        } catch (...) {
        }
        if (sGen.id.empty()) {
            SkullKid_GenEnd(false, "Skull Kid didn't take the request.");
            return;
        }
        sGen.nextPoll = emscripten_get_now() + 2000.0;
        SkullKid_SetStatus("Skull Kid got your settings...");
    });
    return true;
}
#endif

void SohMenu::AddMenuMergeShip() {
    AddMenuEntry("Mergeship", CVAR_SETTING("Menu.MergeShipSidebarSection"));

    WidgetPath path = { "Mergeship", "Majora's Mask", SECTION_COLUMN_1 };
    AddSidebarEntry("Mergeship", path.sidebarName, 2);

    // Transformation masks
    AddWidget(path, "Transformation Masks", WIDGET_SEPARATOR_TEXT);
    AddWidget(path, "Transformation Masks", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.TransformationMasks"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Lets the Deku, Goron, Zora and Fierce Deity masks transform Link, with Majora's Mask's cutscene, "
            "abilities, sounds and HUD. When off, a mask can still be taken off but none can be put on."));
    AddWidget(path, "Masks on D-pad", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_GENERAL("MergeShipDpadMasks"))
        .Options(CheckboxOptions().Tooltip(
            "On loading a file, and at once when turned on with a file loaded, grants the four transformation "
            "masks and puts them on the D-pad: Up Deku, Down Goron, Left Zora, Right Fierce Deity. In a randomizer "
            "file nothing is granted: masks already found go onto empty D-pad buttons."));
    AddWidget(path, "Adult Mask", WIDGET_CVAR_CHECKBOX)
        .CVar("gEnhancements.MergeShip.AdultMask")
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Every file starts with the Adult Mask, on the Fierce Deity's Mask's cell of the Masks page. Put on by "
            "young Link it transforms him, with Majora's Mask's transformation cutscene, into adult Link, where he "
            "stands (the world keeps its era). While he is the adult it is the Child Mask -- the Skull Kid's Link "
            "mask -- and putting it on plays the same cutscene and turns him into young Link. Once you have the "
            "Fierce Deity's Mask too, press A then Right on that cell to swap which mask it holds. Termina has the "
            "same mask."));
    AddWidget(path, "Hyrule's Goron and Zora Masks Transform", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MergeOoTMasks"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Ocarina of Time's Goron Mask and Zora Mask are Majora's Mask's transformation masks: borrowing one at "
            "the Happy Mask Shop also gives the transformation mask for good, and wearing it transforms. Turned on "
            "while holding one, its transformation mask is given at once. The shop still lends and swaps its masks "
            "as before. In a randomizer seed with Shuffle Transformation Masks on, "
            "the shop's masks stay cosmetic."));
    AddWidget(path, "Fierce Deity Anywhere", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_GENERAL("MergeShipFierceDeityAnywhere"))
        .Options(CheckboxOptions().Tooltip(
            "Lets you use the Fierce Deity's Mask anywhere. When off, it only works in boss rooms and the fishing "
            "hole (as Majora's Mask 3D lets the Fierce Deity fish), and you turn back when you leave, matching "
            "Majora's Mask."));
    AddWidget(path, "Majora's Mask Camera for Forms", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMFormCamera"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Transformed, the normal camera follows the direction of travel as in Majora's Mask (no swing "
            "during the Deku spin, no idle swing behind the player)."));
    AddWidget(path, "Deku Beans", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.DekuBeans"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "With the Magic Beans and the Deku Mask, press A on the Magic Beans in the pause menu to switch them to "
            "Deku Beans. Deku Link plants a Deku Bean anywhere in front of him and a Majora's Mask Deku Flower "
            "sprouts at once. Deku Beans do not use up Magic Beans; up to three flowers stand at a time."));
    AddWidget(path, "MM Button Textures", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMHud.Buttons"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "The B and C buttons are drawn with Majora's Mask's button texture."));
    AddWidget(path, "MM Heart Textures", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMHud.Hearts"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "The life meter's hearts (and Double Defense's) are Majora's Mask's."));
    AddWidget(path, "MM Rupee Icon", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMHud.Rupees"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip("The rupee counter's icon is Majora's Mask's."));
    AddWidget(path, "MM Link Icon On The Dungeon Map", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMHud.MapLink"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "The pause screen's dungeon map marks Link with Majora's Mask's head icon."));
    AddWidget(path, "Deku Beans Are Ammo", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.DekuBeanAmmo"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Deku Beans and Gold Deku Beans hold up to 10 each (full when first obtained) and planting uses one. "
            "Once you have them, cut grass sometimes hides more. Off: unlimited."));
    AddWidget(path, "Zora Waterfall Gate", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.ZoraWaterfallGate"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "The Zora cannot swim or breach up a waterfall into the higher water above it (Hyrule's rivers and "
            "falls are steps of water). Off, the Zora swims up any water as in Majora's Mask."));
    AddWidget(path, "Goron Breaks Bomb Walls", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.GoronBreaksBombWalls"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "The Goron's punch and its spiked roll break walls and boulders that bombs break. Dodongo's "
            "Cavern's entrance boulder still needs a bomb or a bomb flower."));
    AddWidget(path, "Goron Breaks Megaton Hammer Objects", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.GoronHammerObjects"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "The Goron's punch and its ground pound work what the Megaton Hammer works: rusted floor switches, the "
            "Fire Temple's hammer steps, sinking pillars and totems, and bronze boulders. Boulders, crates and "
            "hidden grottos that a bomb also opens stay breakable while this or Goron Breaks Bomb Walls is on."));

    // Majora's Mask's other masks
    AddWidget(path, "Majora's Mask's Masks", WIDGET_SEPARATOR_TEXT);
    AddWidget(path, "Majora's Mask's Masks", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMMasks"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Majora's Mask's twenty other masks can be worn from the Masks page, by young and adult Link, and do "
            "what they do in Majora's Mask. When off, a mask can still be taken off but none can be put on."));
    AddWidget(path, "All Majora's Mask Masks", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_GENERAL("MergeShipAllMMMasks"))
        .Options(CheckboxOptions().Tooltip(
            "On loading a file (not a randomizer file), and at once when turned on with one loaded, grants Majora's "
            "Mask's twenty other masks, to try them from the Masks page."));
    AddWidget(path, "Giant's Mask in Boss Lairs", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.GiantsMaskInLairs"))
        .Options(CheckboxOptions().Tooltip(
            "Majora's Mask only allows the Giant's Mask in Twinmold's lair, which Hyrule does not have. This allows "
            "it in Hyrule's boss lairs."));
    AddWidget(path, "Stone Mask", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.StoneMask"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Wearing the Stone Mask, the enemies that ignore it in Majora's Mask ignore Link (Bubbles, Guays, Keese, "
            "Mad Scrubs, Dodongos, Leevers, Like Likes, Skulltulas, Tektites, Beamos), and Gerudo guards cannot see "
            "him (they still hear him running)."));
    AddWidget(path, "Bremen Mask Followers", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.BremenFollowers"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Marching with the Bremen Mask, a dog and nearby cuccos fall in behind Link, as Majora's Mask's dogs and "
            "chicks do."));
    AddWidget(path, "Captain's Hat", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.CaptainsHat"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Wearing the Captain's Hat, Stalchildren take Link for their captain: they stop attacking and can be "
            "talked to."));
    AddWidget(path, "Captain's Hat Hints", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.CaptainsHatHints"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Randomizer: a Stalchild spoken to under the Captain's Hat gives a hint."));
    AddWidget(path, "Gibdo Mask", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.GibdoMask"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Wearing the Gibdo Mask, Gibdos and ReDeads take Link for one of their own and leave him alone."));
    AddWidget(path, "Majora's Mask Equipment", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMEquipment"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "The Razor and Gilded Swords, Great Fairy's Sword, Hero's Shield, Mirror Shield, Hero's Bow and "
            "Hookshot from Majora's Mask; young Link can use them all. Swords and shields: press C-Up on the pause "
            "menu's Equipment page for the Termina Equipment view and A to equip one (A on a Hyrule sword or shield "
            "switches back). Bow and Hookshot: press A on them in Select Item to switch between the variants you "
            "own."));
    AddWidget(path, "Timeless Equipment for Variants", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.TimelessMMGear"))
        .Options(CheckboxOptions().Tooltip(
            "Hyrule's own swords and shields (Kokiri, Master, Biggoron, Hylian, Mirror) can be used at either age "
            "too, so young Link can switch to them as well."));
    AddWidget(path, "Unbreakable Razor Sword", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.UnbreakableRazorSword"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "The Razor Sword never wears out (it does after 100 hits in Majora's Mask; always unbreakable in the "
            "randomizer). On by default."));
    AddWidget(path, "Don't Auto-Equip New Swords and Shields", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.NoAutoEquipGear"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "A sword or shield you get (either game's, here or brought from Termina) is added to your equipment but "
            "not put on: equip it from the pause menu. Off: the games' own way (the Master Sword and Majora's Mask's "
            "swords and shields go on when you get them). On by default."));
    AddWidget(path, "All Majora's Mask Equipment", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_GENERAL("MergeShipAllMMEquipment"))
        .Options(CheckboxOptions().Tooltip(
            "On loading a file (not a randomizer file), and at once when turned on with one loaded, grants Majora's "
            "Mask's swords, shields, bow and hookshot."));
    AddWidget(path, "Majora's Mask Items", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMItems"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Majora's Mask's items (Powder Keg, Pictograph Box, bottle contents, deeds, letters, Moon's Tear...) "
            "work in Hyrule, on an \"Items (Termina)\" pause page laid out as in Majora's Mask."));
    AddWidget(path, "Hot Spring Water Cools", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMItems.HotWaterCools"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Hot Spring Water turns into Spring Water after Majora's Mask's 60 seconds."));
    AddWidget(path, "Powder Keg Carries Over", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMItems.KegCarriesOver"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "A Powder Keg the Goron is carrying comes along through loading zones, as in Majora's Mask."));
    AddWidget(path, "Pictograph Box", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMItems.Pictograph"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "The Pictograph Box takes and keeps a picture, as in Majora's Mask."));
    AddWidget(path, "Majora's Mask Songs", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMSongs"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Majora's Mask's songs can be learned and played in Hyrule with their Majora's Mask effects and "
            "fanfares; the Song of Soaring opens Termina's owl map."));
    AddWidget(path, "All Owl Statues Active", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMSongs.AllOwls"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "The Song of Soaring can soar to every owl statue. Off, only statues Link has struck or whose owl statue "
            "item he has found, as in Majora's Mask."));
    AddWidget(path, "Termina Quest Page", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMSongs.QuestPage"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "C-Down on the Quest Status page shows Majora's Mask's remains, songs and Bomber's Notebook."));
    AddWidget(path, "Elegy of Emptiness Anywhere", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.ElegyAnywhere"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "The Elegy of Emptiness leaves the shell of Link's form wherever it is played, in Hyrule and in "
            "Termina, instead of only in Ikana (Majora's Mask: \"Your notes echoed far... but nothing happened.\"). "
            "The shells stand on switches and can be hookshotted, as in Majora's Mask."));
    AddWidget(path, "Stray Fairies", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.StrayFairies"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Majora's Mask's stray fairies can appear in Hyrule (free, in bubbles, held by enemies, in pots, crates "
            "and chests), are collected as in Majora's Mask and counted per temple on the Masks page. The Great "
            "Fairy's Mask senses them and draws free ones to Link. Turned off, fairies already out stop and vanish "
            "until it is on again. Turned on in a room, the pots, crates, chests and enemies already there get "
            "their fairies the next time the room is loaded."));
    AddWidget(path, "Chateau Romani from Cows", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.RomaniChateau"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Playing Epona's Song to a cow while wearing Romani's Mask, with an empty bottle, fills it with "
            "Chateau Romani instead of milk."));
    AddWidget(path, "Chateau Romani Magic", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.ChateauMagic"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Drinking Chateau Romani makes magic free, as in Majora's Mask, until Link dies or the file is loaded "
            "again. Off, it only refills health and magic."));
    AddWidget(path, "ReDeads Dance", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.RedeadDance"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Wearing the Gibdo Mask, Captain's Hat or Garo's Mask, ReDeads dance instead of attacking, as Majora's "
            "Mask's ReDeads do."));
    AddWidget(path, "Bunny Hood Keeps Stalchildren Away", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.BunnyHoodStalchildren"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Majora's Mask's Bunny Hood keeps Hyrule Field's Stalchildren away at night, as Hyrule's Bunny Hood does."));
    AddWidget(path, "Mask of Truth Reads Gossip Stones", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.TruthGossipStones"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Majora's Mask's Mask of Truth reads Gossip Stones like Hyrule's."));
    AddWidget(path, "Mask of Truth Extra Hint", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.TruthExtraHint"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Randomizer: Majora's Mask's Mask of Truth reads Gossip Stones like Hyrule's, and each stone gives one "
            "extra hint."));
    // MergeShip2: the unified randomizer's hints and trackers over both worlds (MergeShipUnifiedHints.h,
    // MergeShipUnifiedTracker.h)
    AddWidget(path, "Mask of Truth Hints Point into Termina", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.TruthTerminaHint"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Unified randomizer (Hyrule and Termina in one seed): half of the Gossip Stones give, as the Mask of "
            "Truth's extra hint, where one of Termina's major items is (\"... can be found at Clock Town\")."));
    AddWidget(path, "Check Tracker Shows Termina", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.TrackTermina"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Unified randomizer: the Check Tracker lists Termina's checks after Hyrule's, by Termina's regions (Clock "
            "Town, Woodfall Temple ...). A check found in Termina shows as found here, with the item it held."));
    AddWidget(path, "Item Tracker: Both Worlds' Items", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.ItemTrackerBothWorlds"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "The Item Tracker's main window has two columns: Hyrule's items and, beside them, Termina's -- Majora's "
            "Mask's swords, shields and items, the remains, its songs and every mask (the transformation masks move "
            "there from Hyrule's column). Termina's own tracker shows Hyrule's items the same way."));
    AddWidget(path, "Termina Items Tracker", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.ItemTrackerTermina"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Unified randomizer: with the Item Tracker open, a \"Termina Items Tracker\" window shows Termina's "
            "remains, masks, songs, each temple's keys, maps and stray fairies, and the rest of Termina's items, "
            "found in either world."));

    // Young Link
    path.column = SECTION_COLUMN_2;
    AddWidget(path, "Young Link", WIDGET_SEPARATOR_TEXT);
    AddWidget(path, "Majora's Mask Young Link", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMChildLink"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Young Link uses Majora's Mask's model, animations and voice, with Ocarina of Time's equipment."));
    AddWidget(path, "Young Link Wears Adult Gear", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMChildAdultGear"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "When Majora's Mask Young Link may use adult equipment (Timeless Equipment, Timeless Equipment for "
            "Variants), he holds the Master Sword or Biggoron's Sword he really has, in his bare fist and "
            "two-handed as in Ocarina of Time, carries the Master Sword's scabbard, and wears the Silver or Golden "
            "Gauntlets' plates, as in 2 Ship 2 Harkinian. Off, he shows Ocarina of Time's child models (the "
            "Kokiri Sword) as before."));
    AddWidget(path, "Young Link Uses the Mirror Shield", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.ChildMirrorShield"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Young Link can equip Ocarina of Time's Mirror Shield on the equipment screen and use it as adult Link "
            "does, held in his hand and carried on his back (with Young Link Wears Adult Gear)."));
    AddWidget(path, "Young Link Wears Every Tunic", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.ChildTunics"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Young Link can equip the Goron and Zora Tunics in Hyrule, as he does in Termina, with their protection "
            "from heat and water."));
    AddWidget(path, "Sprint (Hold A Out of a Roll)", WIDGET_CVAR_CHECKBOX)
        .CVar("gEnhancements.MergeShip.Sprint")
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Young Link and adult Link sprint when A is still held as a roll ends, for as long as A and the stick "
            "stay held: faster, leaning forward, arms pumping. Jumps keep the sprint's speed and it goes on after "
            "landing; a Bunny Hood adds its 1.5x on top. Hyrule and Termina share it."));
    AddWidget(path, "Sprint Speed", WIDGET_CVAR_SLIDER_FLOAT)
        .CVar("gEnhancements.MergeShip.SprintSpeed")
        .Options(FloatSliderOptions().Min(1.1f).Max(2.0f).DefaultValue(1.5f).Format("%.2fx").Tooltip(
            "The sprint's speed, as a multiple of the run's."));
    AddWidget(path, "Young Link Rides Young Epona", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.YoungEpona"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Once young Link knows Epona's Song he can call Epona in Hyrule Field, Lake Hylia, Gerudo Valley and the "
            "Fortress, and ride her as Majora's Mask's young Epona (her model, size, sounds and mount). One Epona: "
            "she is young for young Link and Ocarina of Time's adult Epona for adult Link. In randomizer seeds he also needs an "
            "ocarina and the song's notes, as the adult does."));

    // Colours and online play
    AddWidget(path, "Colours & Anchor", WIDGET_SEPARATOR_TEXT);
    AddWidget(path, "Form Tunic Colours", WIDGET_CVAR_COMBOBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.FormTunicColors"))
        .Options(ComboboxOptions()
                     .ComboMap(sFormTunicColorsValues)
                     .DefaultIndex(2)
                     .Tooltip("Every green the Deku, Goron and Zora wear takes the Kokiri Tunic colour (Cosmetics "
                              "Editor, Link), and with \"All\" the Fierce Deity's tunic takes the Fierce Deity Tunic "
                              "colour. In Anchor, other players' forms wear their player colour. At the default "
                              "colours the forms look exactly as in Majora's Mask."));
    AddWidget(path, "Transformation Forms in Anchor", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.AnchorForms"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Anchor (Network menu) sends which form you are in, and shows other players transformed: their form's "
            "model, size and animations, the Goron ball, the Deku flower and the Zora barrier."));
    AddWidget(path, "Receive Items From the Other World", WIDGET_CVAR_CHECKBOX)
        .CVar(MS_CVAR_ANCHOR_CROSS_WORLD_ITEMS)
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Anchor: an item a teammate finds in Termina reaches you in Hyrule (and the other way round), through "
            "the shared inventory both worlds keep. Items only one world can hold wait for you there."));
    AddWidget(path, "Anchor Text Chat", WIDGET_CVAR_CHECKBOX)
        .CVar(MS_CVAR_ANCHOR_CHAT)
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "While connected to Anchor, press T to chat: a chat box opens in the bottom left and the game ignores "
            "your input until you press Enter to send (Enter on an empty line just closes it). Messages show in the "
            "chat box with each player's name in their Anchor colour, and above the sender's head for a few "
            "seconds. Hyrule and Termina share one conversation."));

    // Randomizer
    AddWidget(path, "Randomizer", WIDGET_SEPARATOR_TEXT);
    AddWidget(path, "Masks Get Their Own Container Style", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MaskContainerStyle"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "With Containers Match Contents (Enhancements menu) on, a chest, pot, crate, bush or grass holding a "
            "mask takes 2 Ship 2 Harkinian's mask style (white, with a mask's face), and rocks, signs, icicles, red "
            "ice and wonder spots holding one sparkle maroon and white. An ice trap disguised as a mask looks the "
            "same. Off, masks look like any other major item."));
    AddWidget(path, "Stray Fairies Get Their Own Container Style", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.StrayFairyContainerStyle"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "With Containers Match Contents (Enhancements menu) on, a chest, pot, crate, tree, bush or grass holding "
            "one of Majora's Mask's stray fairies takes 2 Ship 2 Harkinian's stray fairy style, and rocks, signs, "
            "icicles, red ice and wonder spots holding one sparkle pink. An ice trap disguised as a stray fairy looks "
            "the same. Off, stray fairies look like lesser items."));

    // Termina: the door between the two engines (mergeship.exe only; MergeShipHost.h)
    AddWidget(path, "Termina", WIDGET_SEPARATOR_TEXT);
    AddWidget(path, "Lost Woods Lead to Termina", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.TerminaDoor"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "In MergeShip2 (mergeship.exe, with Majora's Mask loaded), taking a wrong turn in the Lost Woods leads "
            "to Termina instead of back to Kokiri Forest, as Link got lost there in Majora's Mask. Each file has "
            "its own Majora's Mask file: the first visit plays Majora's Mask's opening, later ones arrive in South "
            "Clock Town from the Clock Tower. The way back is the passage behind the Clock Tower's stone doors. "
            "What Link carries goes with him. Has no effect in soh.exe."));
    AddWidget(path, "Share Items During Termina's First Cycle", WIDGET_CVAR_CHECKBOX)
        .CVar(MS_CVAR_SHARE_FIRST_CYCLE)
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Link arrives in Termina with everything he has in Hyrule, even during Majora's Mask's first cycle "
            "(before its first Song of Time), and what he gets there comes back with him: every item, song and mask. "
            "Majora's Mask's opening still plays. Off, nothing is shared until the first cycle is over. Termina's Mergeship menu has the same option; either one "
            "turns it off. Has no effect in soh.exe."));
    // Settings sharing (include/mergeship/SettingsSync.h MS_CVAR_SHARE_SETTINGS; soh/MergeShip/MergeShipSettingsSync.h)
    AddWidget(path, "Share Settings with Termina", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.ShareSettings"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "In MergeShip2 (mergeship.exe), the options set here apply in Majora's Mask too, each time Link goes to "
            "Termina: frame rate, V-Sync, anti-aliasing, resolution and aspect ratio, volumes, D-pad items, "
            "assignable boots (as D-pad boots), D-pad and right-stick ocarina, aiming and camera options, the "
            "cutscene skips and other time savers, difficulty options, cheats, Link's and the HUD's colours, and "
            "these Mergeship options. One changed in Termina's menu changes here too. Options Majora's Mask has no "
            "counterpart for stay its own. Has no effect in soh.exe."));
    // MergeShip2 (soh_fd): the forms' rules, the Fierce Deity's options and Majora's Mask's moves, carried over from
    // the soh_fd fork. MergeShipSohFd.c reads each CVar with the default given here.
    path.sidebarName = "Forms & Fierce Deity";
    AddSidebarEntry("Mergeship", path.sidebarName, 2);
    path.column = SECTION_COLUMN_1;

    AddWidget(path, "Form Rules", WIDGET_SEPARATOR_TEXT);
    AddWidget(path, "Forms Wear Trade Masks", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.FormsWearTradeMasks"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Lets your transformed forms wear the child trade masks (Bunny Hood, Mask of Truth, and so on) and "
            "Majora's Mask's other masks (all but the Giant's Mask) without turning back or having them "
            "unequipped."));
    AddWidget(path, "Stuck Safeguards (Navi turn-back prompt)", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.StuckSafeguards"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Has Navi offer to turn the Fierce Deity back into Link wherever he could get stuck in the water, like "
            "the Water Temple, so you can't soft-lock."));
    AddWidget(path, "Scene-Start Safeguards", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.SceneStartSafeguards"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "A Deku or Goron that would start in (or be handed control back by a cutscene in) water it can only "
            "sink in, or the Deku on a burning floor, turns back into Link on the spot -- for example in Zora's "
            "Fountain after Barinade's blue warp."));
    AddWidget(path, "Prevent Restricted Actions (\"current form!\")", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.PreventRestrictedActions"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Stops forms from pulling the Master Sword or riding Epona. Navi says you can't do that in your "
            "current form."));
    AddWidget(path, "Dogs React to Deku Link", WIDGET_CVAR_COMBOBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.DogsReactDeku"))
        .Options(ComboboxOptions()
                     .ComboMap(sDogReactionValues)
                     .DefaultIndex(2)
                     .Tooltip("Majora's Mask behaviour: dogs dislike the Deku Scrub. Once you move, they chase "
                              "you down barking and lunge to knock you over, backing off to line up first if you "
                              "face them.\n\n"
                              "All But Richard exempts the lost white dog in the night-time Market, so returning "
                              "him to his owner still works while you are wearing the mask.\n\n"
                              "Only Richard flips it around: every other dog ignores you, and that one dog "
                              "holds a personal grudge."));
    AddWidget(path, "Dogs React to Goron Link", WIDGET_CVAR_COMBOBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.DogsReactGoron"))
        .Options(ComboboxOptions()
                     .ComboMap(sDogReactionValues)
                     .DefaultIndex(1)
                     .Tooltip("Majora's Mask behaviour: dogs are afraid of the Goron. They back away groaning, "
                              "then turn and run whimpering, barking at you from a distance."));
    AddWidget(path, "Dogs React to Zora Link", WIDGET_CVAR_COMBOBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.DogsReactZora"))
        .Options(ComboboxOptions()
                     .ComboMap(sDogReactionValues)
                     .DefaultIndex(1)
                     .Tooltip("Majora's Mask behaviour: dogs love the Zora. They run up to you with a bark and "
                              "sit beside you, whining affectionately."));

    AddWidget(path, "Fierce Deity", WIDGET_SEPARATOR_TEXT);
    AddWidget(path, "FD Can Play Ocarina", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.FdCanPlayOcarina"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Lets Fierce Deity play the ocarina instead of graying it out."));
    AddWidget(path, "FD Can Use Transformation Masks", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.FdCanUseMasks"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Lets Fierce Deity put on the Deku, Goron and Zora masks directly, as soh_fd does. Off, he takes his own "
            "mask off first, as in Majora's Mask."));
    AddWidget(path, "FD Can Sheathe Sword", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.FdCanSheathe"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Lets Fierce Deity put his sword away, which he normally keeps drawn."));
    AddWidget(path, "FD Beams Break Rocks", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.FdBeamsBreakRocks"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Lets Fierce Deity's sword beams shatter bomb-breakable rocks."));
    AddWidget(path, "FD Beams Light Fire", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.FdBeamsLightFire"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Lets Fierce Deity's sword beams light torches and burn webs. Also makes the beams hit as hard "
            "as fire arrows."));
    AddWidget(path, "FD Magic Spin", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.FdMagicSpin"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Gives Fierce Deity's spin attack its glowing energy disk. When off, his spin is a plain "
            "magicless sweep, matching Majora's Mask."));
    AddWidget(path, "FD Increased Strength", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.FdIncreasedStrength"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Gives Fierce Deity the lifting strength of the Gold Gauntlets, so he can pick up the heaviest "
            "objects."));
    AddWidget(path, "Unrestrict Items for FD", WIDGET_CVAR_COMBOBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.FdUnrestrictItems"))
        .Options(ComboboxOptions()
                     .ComboMap(sFdUnrestrictItemsValues)
                     .DefaultIndex(0)
                     .Tooltip("Lets Fierce Deity use items he'd normally have grayed out. \"Deku Nuts, Bombs & "
                              "Spells\" allows just those. \"All\" un-grays every Ocarina of Time item except swords "
                              "and shields, like Timeless Equipment for the deity form; Majora's Mask's masks and "
                              "items keep their own rules. Off keeps his normal item restrictions."));

    path.column = SECTION_COLUMN_2;
    AddWidget(path, "Majora's Mask Moves", WIDGET_SEPARATOR_TEXT);
    AddWidget(path, "MM Jump Flips", WIDGET_CVAR_COMBOBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMFlips"))
        .Options(ComboboxOptions()
                     .ComboMap(sMMFlipsValues)
                     .DefaultIndex(0)
                     .Tooltip("Running off a ledge, Young Link, Adult Link and the Fierce Deity randomly do one of "
                              "Majora's Mask's three jumps: the front flip, the side flip or the running jump. The "
                              "Deku, Goron and Zora never flip.\n\n"
                              "Majora's Mask: the jump is Majora's Mask's, and as there no jump attack or ledge "
                              "grab can come out of a flip.\n\n"
                              "Cosmetic: only the animation changes; the jump, its jump attack and its ledge grab "
                              "stay Ocarina of Time's."));
    AddWidget(path, "MM Ledge Momentum", WIDGET_CVAR_COMBOBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMLedgeMomentum"))
        .Options(ComboboxOptions()
                     .ComboMap(sMMLedgeMomentumValues)
                     .DefaultIndex(2)
                     .Tooltip("Gives Majora's Mask's airborne feel: instead of instantly capping your horizontal "
                              "speed the moment you leave the ground, above-cap momentum from running off a ledge "
                              "or a running jump is carried and bled off gradually.\n\n"
                              "All: Young Link, Adult Link and every form. Forms Only: the Deku, Goron, Zora and "
                              "Fierce Deity. Off keeps Ocarina of Time's hard speed cap in the air."));
    AddWidget(path, "MM Roll Attack Damage", WIDGET_CVAR_COMBOBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.MMRollDamage"))
        .Options(ComboboxOptions()
                     .ComboMap(sMMRollDamageValues)
                     .DefaultIndex(2)
                     .Tooltip("Lets the chosen player(s) deal light contact damage while rolling, like in "
                              "Majora's Mask (the roll's body-check hits for a small amount mid-roll). Off keeps "
                              "Ocarina of Time's damage-less roll."));

    AddWidget(path, "Masks, Sounds & Icons", WIDGET_SEPARATOR_TEXT);
    AddWidget(path, "Forms on the Equipment Screen", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.FormPauseModel"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "The pause menu's equipment screen shows the form you are in -- the Deku, Goron, Zora or Fierce Deity -- "
            "instead of Link."));
    AddWidget(path, "Bunny Hood Fit", WIDGET_CVAR_COMBOBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.BunnyHoodFit"))
        .Options(ComboboxOptions()
                     .ComboMap(sBunnyHoodFitValues)
                     .DefaultIndex(3)
                     .Tooltip("The Bunny Hood is made for Young Link's head, so on the taller Adult and Fierce "
                              "Deity heads it sinks down into the head. This lifts it back up for the chosen "
                              "form(s). Only the Bunny Hood is affected -- the other trade masks already sit "
                              "correctly on every form and are left untouched, and Young Link is never changed. "
                              "Off = vanilla placement."));
    AddWidget(path, "Get-a-Mask Fanfare", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.GetMaskFanfare"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Getting a transformation mask plays Majora's Mask's \"Get a Mask\" fanfare."));
    AddWidget(path, "Adult Link Transformation Scream", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.AdultTransformScream"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Adult Link screams with his own voice when a mask transforms him, instead of Majora's Mask's young "
            "Link. Needs mergeship2.o2r."));
    AddWidget(path, "Form Instrument Icons", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.FormInstrumentIcons"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "While a Deku, Goron or Zora, the ocarina's item icon shows the instrument that form plays instead: "
            "the Deku Pipes, the Goron Drums or the Zora Guitar. Needs mergeship2.o2r."));

    // MergeShip2: singleplayer mode (docs/SINGLEPLAYER.md, soh/MergeShip/MergeShipSingleplayer.h). Never on a
    // randomizer file: locked while one is loaded, and every part of it checks for a non-randomizer file too.
    path.sidebarName = "Singleplayer";
    AddSidebarEntry("Mergeship", path.sidebarName, 2);
    path.column = SECTION_COLUMN_1;
    static auto lockedInRando = [](WidgetInfo& info) {
        if (IS_RANDO) {
            info.options->disabled = true;
            info.options->disabledTooltip = "Singleplayer mode is not available on randomizer files.";
        }
    };
    AddWidget(path, "Singleplayer", WIDGET_SEPARATOR_TEXT);
    AddWidget(path, "Singleplayer Mode", WIDGET_CVAR_CHECKBOX)
        .CVar("gEnhancements.MergeShip.SPMode")
        .PreFunc(lockedInRando)
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "MergeShip's singleplayer story (normal files only, never randomizer files). The Happy Mask Salesman "
            "travels Hyrule -- Castle Town, Kakariko, Death Mountain, Zora's River, Zora's Domain, Hyrule Field -- "
            "selling Majora's Mask's masks, three at a time; his shop is closed while he is out. More of the mode "
            "(the post-game road to Termina) comes in later updates."));
    AddWidget(path, "Fierce Deity's Mask Also From the Moon", WIDGET_CVAR_CHECKBOX)
        .CVar("gEnhancements.MergeShip.SPFierceDeityFromMoon")
        .PreFunc(lockedInRando)
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Off: the Fierce Deity's Mask comes only from the Happy Mask Salesman, once every mask he sells is "
            "bought. On: Majora's Mask's moon child gives it too."));

#if MERGESHIP_PORT3DS // (the 3DS port is switched off for now: MergeShipPort3ds.h)
    // MergeShip2: Ocarina of Time 3D assets (soh/MergeShip/MergeShipPort3ds.h; tools/port3ds makes the pack).
    path.sidebarName = "3DS Assets";
    AddSidebarEntry("Mergeship", path.sidebarName, 1);
    path.column = SECTION_COLUMN_1;
    AddWidget(path, "Ocarina of Time 3D", WIDGET_SEPARATOR_TEXT);
    AddWidget(path, "3DS Rooms", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.Port3ds.Rooms"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Draws Hyrule's rooms with Ocarina of Time 3D's models and textures. Needs mods/port3ds.o2r, made from "
            "your own copy of the game by tools/port3ds; rooms the pack does not hold draw as always. Collision, "
            "actors and cameras stay Ocarina of Time's."));

    AddWidget(path, "3DS Characters", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.Port3ds.Models"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Draws the characters the pack holds with Ocarina of Time 3D's models. With \"3DS Animations\" on they "
            "move by the 3DS game's own animations, on their own skeletons; without it the game's animations move "
            "them. Needs mods/port3ds.o2r; a character the pack does not hold draws as always."));

    AddWidget(path, "3DS Objects", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.Port3ds.Objects"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Draws pots, crates, signs, boulders, item models and the other things the game draws without a "
            "skeleton from Ocarina of Time 3D's models, where the pack holds one. Needs mods/port3ds.o2r; anything "
            "the pack does not hold draws as always."));

    AddWidget(path, "3DS Animations", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.Port3ds.Animations"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Link, and with \"3DS Characters\" every person, enemy and boss, moves with Ocarina of Time 3D's own "
            "animations (they were made for the 3DS models: hands and feet land where they were meant to, and "
            "people who stand stock-still in the original breathe). Needs mods/port3ds.o2r; an animation the pack "
            "does not hold plays as always. Link's work with either model; transformations keep their own."));

    AddWidget(path, "3DS Icons", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.Port3ds.Interface"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Shows Ocarina of Time 3D's item and quest icons in the menus and on the buttons (they are the same "
            "pictures, drawn larger). Needs mods/port3ds.o2r."));

    AddWidget(path, "3DS Sharper Textures", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.Port3ds.HdTextures"))
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "The 3DS textures were made for a small screen and look soft on a large one. With this on, every 3DS "
            "texture the pack holds an upscaled make of (two to four times the size, same picture) is drawn from "
            "that one. Needs a mods/port3ds.o2r made with tools/port3ds/hdtex.py; a texture without one draws as "
            "always."));
#endif // MERGESHIP_PORT3DS

    // MergeShip2: render styles (libultraship reads the CVar itself, so Termina is drawn in the same style).
    path.sidebarName = "Render Styles";
    AddSidebarEntry("Mergeship", path.sidebarName, 1);
    path.column = SECTION_COLUMN_1;
    AddWidget(path, "Render Styles", WIDGET_SEPARATOR_TEXT);
    // MergeShip2 remaster: every effect below at once (the user, 2026-12-14: "think of it as we're remastering the
    // game"), or none; each stays its own switch after.
    {
        static const char* sRemaster[] = {
            "gMergeShip.Shadows",        "gMergeShip.SunWarmth",     "gMergeShip.RealLights",
            "gMergeShip.AmbientShading", "gMergeShip.CloudShadows",  "gMergeShip.Relief",
            "gMergeShip.GrassWind",      "gMergeShip.PlantsGiveWay", "gMergeShip.DistanceHaze",
            "gMergeShip.LowMist",        "gMergeShip.SunShafts",     "gMergeShip.DriftingClouds",
            "gMergeShip.SmoothEdges",    "gMergeShip.Glow",          "gMergeShip.FilmLook",
            "gMergeShip.FocusBlur",      "gMergeShip.Water",         "gMergeShip.FloorReflections",
            "gMergeShip.Particles",
        };
        AddWidget(path, "Remastered Look: All On", WIDGET_BUTTON)
            .Options(ButtonOptions().Tooltip(
                "Turns on every effect of this page (the plain picture's style stays as it is): shadows, light, "
                "relief, wind, atmosphere, smooth edges, glow, water, reflections and particles."))
            .Callback([](WidgetInfo& info) {
                for (const char* name : sRemaster) {
                    CVarSetInteger(name, 1);
                }
                CVarSetInteger("gMergeShip.RenderStyle", 0);
                CVarSave();
            });
        AddWidget(path, "Remastered Look: All Off", WIDGET_BUTTON)
            .Options(ButtonOptions().Tooltip("Turns every effect of this page off: the game as it was."))
            .Callback([](WidgetInfo& info) {
                for (const char* name : sRemaster) {
                    CVarSetInteger(name, 0);
                }
                CVarSave();
            });
    }
    AddWidget(path, "Render Style", WIDGET_CVAR_COMBOBOX)
        .CVar("gMergeShip.RenderStyle")
        .Options(ComboboxOptions()
                     .ComboMap(sRenderStyleValues)
                     .DefaultIndex(0)
                     .Tooltip("How both worlds are drawn.\n\n"
                              "Toon: light and shadow in flat bands, with ink outlines around characters and "
                              "objects.\n"
                              "Flat Colour: every texture becomes its average colour.\n"
                              "Toon + Flat Colour: both, like a cel-shaded cartoon.\n"
                              "Low Poly: one flat shade per polygon.\n"
                              "These four reshade the 3D world only; text, the HUD and menus stay as they are.\n\n"
                              "16-bit: the whole game at about 240 lines with hard pixels, unfiltered textures and "
                              "15-bit colour with a dither pattern.\n"
                              "8-bit: about 180 lines and 256 colours."));

    // MergeShip2: real-time shadows (z_play.c Play_MergeShipShadows; libultraship draws them).
    AddWidget(path, "Lighting", WIDGET_SEPARATOR_TEXT);
    AddWidget(path, "Real-Time Shadows", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.Shadows")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Everything in Hyrule casts a shadow on everything else: Link, people, enemies, trees, walls and "
            "cliffs, from the sun by day and the moon by night, and from above indoors. The round shadows under "
            "characters are left out while this is on. Direct3D 11 only; it draws the world a second time from "
            "the light, so it costs some speed."));
    AddWidget(path, "Shadow Strength: %d%%", WIDGET_CVAR_SLIDER_INT)
        .CVar("gMergeShip.ShadowStrength")
        .Options(IntSliderOptions().Min(10).Max(80).DefaultValue(45).Tooltip(
            "How dark a shadow is. Moonlight and indoor light throw weaker ones."));
    static const std::map<int32_t, const char*> sShadowDetailValues = {
        { 0, "Low" },
        { 1, "Medium" },
        { 2, "High" },
    };
    AddWidget(path, "Warm Sunlight", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.SunWarmth")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "With Real-Time Shadows: what the sun reaches is drawn a little brighter and warmer, against the "
            "cooler shade, as on a sunny day."));
    AddWidget(path, "Real Light Sources", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.RealLights")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Torches, fires, fairies, explosions and spells light the walls, floors and things around them, with "
            "their own colour and flicker (the game itself lights only characters by them). Direct3D 11 only."));
    AddWidget(path, "Light Source Strength: %d%%", WIDGET_CVAR_SLIDER_INT)
        .CVar("gMergeShip.RealLightsStrength")
        .Options(IntSliderOptions().Min(20).Max(200).DefaultValue(100).Tooltip(
            "How bright the light of torches and other light sources is drawn."));
    AddWidget(path, "Ambient Shading", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.AmbientShading")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Corners, the foot of a wall, the ground under a bush or a ledge: wherever other surfaces stand close "
            "over a place, less light reaches it, and it is drawn a little darker. It gives rooms and landscapes "
            "depth, indoors and out. Direct3D 11 only."));
    AddWidget(path, "Ambient Shading Strength: %d%%", WIDGET_CVAR_SLIDER_INT)
        .CVar("gMergeShip.AmbientShadingStrength")
        .Options(IntSliderOptions().Min(20).Max(100).DefaultValue(60).Tooltip("How dark the ambient shading goes."));
    AddWidget(path, "Cloud Shadows", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.CloudShadows")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "The shadows of clouds drift over open country with the wind, by day and faintly under the moon. "
            "Direct3D 11 only."));
    AddWidget(path, "Shadow Detail", WIDGET_CVAR_COMBOBOX)
        .CVar("gMergeShip.ShadowDetail")
        .Options(ComboboxOptions().ComboMap(sShadowDetailValues).DefaultIndex(2).Tooltip(
            "How fine the shadows' edges are. Lower is lighter on the graphics card (the shadow picture is 2, 8 "
            "or 32 MB of its memory)."));
    // MergeShip2 surface relief from the world's own textures.
    AddWidget(path, "Surface Relief", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.Relief")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Bring out the grain in Hyrule's walls and ground under the sun, moon or indoor light. "
            "Requires Direct3D 11 and Render Style set to Off."));
    AddWidget(path, "Relief Strength: %d%%", WIDGET_CVAR_SLIDER_INT)
        .CVar("gMergeShip.ReliefStrength")
        .Options(IntSliderOptions().Min(0).Max(100).DefaultValue(60).Tooltip("How strongly the grain catches the light."));

    // MergeShip2: more grass, and the wind in it (MergeShipPort3ds.cpp MergeShipPort3ds_DrawGrass; z_en_kusa.c;
    // libultraship moves it).
    AddWidget(path, "Grass", WIDGET_SEPARATOR_TEXT);
#if MERGESHIP_PORT3DS // (the added grass is the 3DS pack's; the wind below moves the game's own grass too)
    AddWidget(path, "More Grass", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.Grass")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Grass grows on every floor that is grass in the game (where footsteps sound of it): tufts of Ocarina "
            "of Time 3D's own grass around you, in Hyrule Field, the forest, the ranch and wherever else. They are "
            "lit and shadowed like the rest of the world. Needs mods/port3ds.o2r with its grass texture."));
    AddWidget(path, "Grass Density: %d", WIDGET_CVAR_SLIDER_INT)
        .CVar("gMergeShip.GrassDensity")
        .Options(IntSliderOptions().Min(1).Max(6).DefaultValue(4).Tooltip("How thick the added grass grows."));
#endif // MERGESHIP_PORT3DS
    AddWidget(path, "Grass Moves in the Wind", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.GrassWind")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "The added grass, and the game's own grass and bushes, sway in a wind that crosses the land in waves. "
            "It moves on every drawn frame, as smoothly as the picture itself."));
    AddWidget(path, "Plants Give Way", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.PlantsGiveWay")
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "With the wind on: grass, bushes and trees bend away from Link as he walks, runs or rolls through them, "
            "from Epona's legs, and from his blade as he swings it."));

    // MergeShip2: Hyrule's air and edges, drawn before its fades, text and HUD (Direct3D 11).
    AddWidget(path, "Atmosphere", WIDGET_SEPARATOR_TEXT);
    AddWidget(path, "Distance Haze", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.DistanceHaze")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Distant hills and trees take on the colour of the air in Hyrule."));
    AddWidget(path, "Distance Haze Strength: %d%%", WIDGET_CVAR_SLIDER_INT)
        .CVar("gMergeShip.DistanceHazeStrength")
        .Options(IntSliderOptions().Min(0).Max(100).DefaultValue(45));
    AddWidget(path, "Low Mist", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.LowMist")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "A low bank of mist follows the ground and lake in Hyrule's open country. It thins in daylight."));
    AddWidget(path, "Low Mist Strength: %d%%", WIDGET_CVAR_SLIDER_INT)
        .CVar("gMergeShip.LowMistStrength")
        .Options(IntSliderOptions().Min(0).Max(100).DefaultValue(40));
    AddWidget(path, "Sun Shafts", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.SunShafts")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Sunlight filters through gaps in the skyline when the sun is in view."));
    AddWidget(path, "Sun Shafts Strength: %d%%", WIDGET_CVAR_SLIDER_INT)
        .CVar("gMergeShip.SunShaftsStrength")
        .Options(IntSliderOptions().Min(0).Max(100).DefaultValue(35));
    AddWidget(path, "Drifting Clouds", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.DriftingClouds")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Thin clouds move with the wind across Hyrule's sky and catch the evening light."));
    AddWidget(path, "Drifting Clouds Strength: %d%%", WIDGET_CVAR_SLIDER_INT)
        .CVar("gMergeShip.DriftingCloudsStrength")
        .Options(IntSliderOptions().Min(0).Max(100).DefaultValue(35));
    AddWidget(path, "Smooth Edges", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.SmoothEdges")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Smooths high-contrast world edges. With MSAA, fences and leaves also get finer cutout edges."));

    // MergeShip2: the finished picture's glow and look (z_play.c Play_MergeShipPost; libultraship draws it).
    AddWidget(path, "Picture", WIDGET_SEPARATOR_TEXT);
    AddWidget(path, "Glow", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.Glow")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Bright things glow over what is around them: flames, fairies, lava, magic, the sun and a bright sky "
            "behind trees. The HUD, text and menus stay as they are. Direct3D 11 only."));
    AddWidget(path, "Glow Strength: %d%%", WIDGET_CVAR_SLIDER_INT)
        .CVar("gMergeShip.GlowStrength")
        .Options(IntSliderOptions().Min(10).Max(200).DefaultValue(100).Tooltip("How strong the glow is."));
    AddWidget(path, "Film Look", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.FilmLook")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "The world's picture is given a film's curve and grade: deeper darks, bright parts that run out softly, "
            "fuller colours, slightly cool shadows and warm lights. The HUD, text and menus stay as they are. "
            "Direct3D 11 only."));
    AddWidget(path, "Film Look Strength: %d%%", WIDGET_CVAR_SLIDER_INT)
        .CVar("gMergeShip.FilmLookStrength")
        .Options(IntSliderOptions().Min(0).Max(100).DefaultValue(50).Tooltip("How much of the film look."));
    AddWidget(path, "Darker Corners", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.Vignette")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "The picture's corners are a little darker, as through a lens. Direct3D 11 only."));
    AddWidget(path, "Background Blur", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.FocusBlur")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "In a conversation, and while you are locked on to something, the two of you are sharp and what lies "
            "well behind or in front is blurred, as a camera focused on you would have it. Direct3D 11 only."));
    AddWidget(path, "Background Blur Strength: %d%%", WIDGET_CVAR_SLIDER_INT)
        .CVar("gMergeShip.FocusBlurStrength")
        .Options(IntSliderOptions().Min(20).Max(100).DefaultValue(70).Tooltip("How strongly it is blurred."));
    // MergeShip2 water (z_play.c Play_MergeShipWater; libultraship gfx_direct3d11.cpp ApplyWater)
    AddWidget(path, "Water", WIDGET_SEPARATOR_TEXT);
    AddWidget(path, "Real Water", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.Water")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Lakes, rivers, pools and moats look like water: the world and the sky are reflected in them (more the "
            "flatter you look across), the bottom shows through, bent by moving ripples, the colour deepens with "
            "the depth, the shores get foam and the sun and moon glint on the surface. Direct3D 11 only."));
    AddWidget(path, "Water Strength: %d%%", WIDGET_CVAR_SLIDER_INT)
        .CVar("gMergeShip.WaterStrength")
        .Options(IntSliderOptions().Min(0).Max(100).DefaultValue(100).Tooltip(
            "How much of it is laid over the game's own water."));
    AddWidget(path, "Ripples: %d%%", WIDGET_CVAR_SLIDER_INT)
        .CVar("gMergeShip.WaterRipples")
        .Options(IntSliderOptions().Min(0).Max(200).DefaultValue(100).Tooltip("How rough the water's surface is."));
    AddWidget(path, "Shore Foam", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.WaterFoam")
        .Options(CheckboxOptions().DefaultValue(true).Tooltip("Foam where the water is shallow along its shores."));
    AddWidget(path, "Reflective Floors", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.FloorReflections")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Polished and frozen floors reflect what stands on them: the Temple of Time's marble, the Ice Cavern, "
            "and Zora's Domain and Fountain frozen over; open ground shines a little while it rains. Direct3D 11 "
            "only."));
    // MergeShip2 weather and particles (z_play.c Play_MergeShipParticles; gfx_direct3d11.cpp ApplyParticles)
    AddWidget(path, "Weather & Particles", WIDGET_SEPARATOR_TEXT);
    AddWidget(path, "Life in the Air", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.Particles")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "The air has life in it: heavier rain whenever it rains, leaves falling in the forests and Kakariko, "
            "pollen drifting in the sun over open country, fireflies over fields and water at night, embers rising "
            "around Death Mountain's crater, the Fire Temple and Goron City, dust in the Temple of Time's light. "
            "Direct3D 11 only."));
    AddWidget(path, "Particle Amount: %d%%", WIDGET_CVAR_SLIDER_INT)
        .CVar("gMergeShip.ParticleAmount")
        .Options(IntSliderOptions().Min(10).Max(200).DefaultValue(100).Tooltip("How many there are."));

    // The Zelda Engine mod's settings (soh/MergeShip/Engine): its HUD modes, after the 2026 remake's
    path.sidebarName = "Zelda Engine";
    AddSidebarEntry("Mergeship", path.sidebarName, 1);
    path.column = SECTION_COLUMN_1;
    AddWidget(path, "Zelda Engine", WIDGET_SEPARATOR_TEXT);
    static const std::map<int32_t, const char*> sZeHudModes = {
        { 0, "Normal" },
        { 1, "Pro (minimal)" },
        { 2, "Master (none)" },
    };
    AddWidget(path, "HUD", WIDGET_CVAR_COMBOBOX)
        .CVar("gZeldaEngine.HudMode")
        .Options(ComboboxOptions().ComboMap(sZeHudModes).DefaultIndex(0).Tooltip(
            "Normal: everything on screen.\nPro: hearts, magic, rupees and the item buttons show for a few seconds when "
            "they change or when health is low; action prompts and Navi stay.\nMaster: nothing on screen.\n"
            "(The Zelda Engine mod only.)"));
    AddWidget(path, "Eye Switches Take the Hookshot", WIDGET_CVAR_CHECKBOX)
        .CVar("gMergeShip.EyeSwitchHookshot")
        .Options(CheckboxOptions().DefaultValue(false).Tooltip(
            "Eye switches are hit by the hookshot (and longshot) as well as arrows and slingshot seeds. On in the "
            "Zelda Engine mod."));

    // MergeShip2: seeds from Skull Kid, the Discord seed bot (SkullKid_Draw above)
    path.sidebarName = "Skull Kid Seeds";
    AddSidebarEntry("Mergeship", path.sidebarName, 1);
    path.column = SECTION_COLUMN_1;
    AddWidget(path, "Load a Seed from Discord", WIDGET_SEPARATOR_TEXT);
    AddWidget(path, "Skull Kid Seed Loader##MergeShipSkullKid", WIDGET_CUSTOM).CustomFunction([](WidgetInfo& info) {
        SkullKid_Draw();
    });
    AddWidget(path, "Join the Seed's Anchor Room", WIDGET_CVAR_CHECKBOX)
        .CVar(CVAR_ENHANCEMENT("MergeShip.SkullKidJoinRoom"))
        .Options(CheckboxOptions().DefaultValue(true).Tooltip(
            "Loading a Skull Kid seed also sets the Anchor room to skullkid-<code> (Network menu), so everyone who "
            "loads the same seed plays together. If Anchor is on, it reconnects to that room."));

#ifdef MERGESHIP_HOSTED
    // MergeShip2 (BUG-0096): Termina's own settings, set from here (include/mergeship/MenuMirror.hpp). The ones both
    // worlds share are not repeated: they are this menu's own.
    path.sidebarName = "Termina Settings";
    AddSidebarEntry("Mergeship", path.sidebarName, 1);
    path.column = SECTION_COLUMN_1;
    AddWidget(path, "Termina Settings##MergeShipMirror", WIDGET_CUSTOM).CustomFunction([](WidgetInfo& info) {
        MsMenuMirror_Draw(MergeShip_OtherMenuMirror(), MergeShip_OtherConsoleVariables(), true, "Termina");
    });
#endif
}

#ifdef MERGESHIP_HOSTED
// MergeShip2 (BUG-0096): this menu as plain data for Termina's menu ("Hyrule Settings"): every CVar checkbox, slider
// and list, with the separators' titles; buttons, windows and custom widgets are left out (they act in Hyrule).
const MsMenuMirror* MergeShip_BuildMenuMirror() {
    static MsMenuMirrorBuilder sMirror;
    static const MsMenuMirror* sBuilt = nullptr;

    if ((sBuilt != nullptr) || (mSohMenu == nullptr)) {
        return sBuilt;
    }
    const auto& entries = mSohMenu->GetMenuEntries();
    for (const std::string& menuName : mSohMenu->GetMenuOrder()) {
        auto menuIt = entries.find(menuName);
        if ((menuIt == entries.end()) || (menuName == "Dev Tools")) {
            continue;
        }
        const MainMenuEntry& menu = menuIt->second;
        for (const std::string& sidebarName : menu.sidebarOrder) {
            auto sidebarIt = menu.sidebars.find(sidebarName);
            if (sidebarIt == menu.sidebars.end()) {
                continue;
            }
            for (const auto& column : sidebarIt->second.columnWidgets) {
                for (const WidgetInfo& widget : column) {
                    const std::string tooltip = (widget.options != nullptr) ? widget.options->tooltip : "";
                    if (widget.type == WIDGET_SEPARATOR_TEXT) {
                        sMirror.Add(menu.label, sidebarName, widget.name, nullptr, "", MS_MIRROR_HEADER);
                        continue;
                    }
                    if ((widget.cVar == nullptr) || (widget.options == nullptr)) {
                        continue;
                    }
                    switch (widget.type) {
                        case WIDGET_CVAR_CHECKBOX: {
                            auto* options = static_cast<CheckboxOptions*>(widget.options.get());
                            MsMenuMirrorItem& item =
                                sMirror.Add(menu.label, sidebarName, widget.name, widget.cVar, tooltip, MS_MIRROR_CHECKBOX);
                            item.def = options->defaultValue ? 1.0f : 0.0f;
                            break;
                        }
                        case WIDGET_CVAR_SLIDER_INT: {
                            auto* options = static_cast<IntSliderOptions*>(widget.options.get());
                            MsMenuMirrorItem& item =
                                sMirror.Add(menu.label, sidebarName, widget.name, widget.cVar, tooltip, MS_MIRROR_INT);
                            item.min = (float)options->min;
                            item.max = (float)options->max;
                            item.def = (float)options->defaultValue;
                            item.format = sMirror.Keep(options->format);
                            break;
                        }
                        case WIDGET_CVAR_SLIDER_FLOAT: {
                            auto* options = static_cast<FloatSliderOptions*>(widget.options.get());
                            MsMenuMirrorItem& item =
                                sMirror.Add(menu.label, sidebarName, widget.name, widget.cVar, tooltip, MS_MIRROR_FLOAT);
                            item.min = options->min;
                            item.max = options->max;
                            item.def = options->defaultValue;
                            item.percent = options->isPercentage;
                            item.format = sMirror.Keep(options->format);
                            break;
                        }
                        case WIDGET_CVAR_COMBOBOX: {
                            auto* options = static_cast<ComboboxOptions*>(widget.options.get());
                            std::vector<std::pair<int32_t, std::string>> list;
                            for (const auto& [value, label] : options->comboMap) {
                                list.emplace_back(value, (label != nullptr) ? label : "");
                            }
                            MsMenuMirrorItem& item =
                                sMirror.Add(menu.label, sidebarName, widget.name, widget.cVar, tooltip, MS_MIRROR_COMBO);
                            item.def = (float)options->defaultIndex;
                            sMirror.SetOptions(item, list);
                            break;
                        }
                        default:
                            break;
                    }
                }
            }
        }
    }
    sBuilt = sMirror.Finish();
    return sBuilt;
}
#endif

} // namespace SohGui
