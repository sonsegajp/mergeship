// MergeShip2 in the browser (user 2026-12-14: "Make a browser port of Mergeship"): mergeship.js/.wasm, the main
// module, made from main_android.cpp. It does what mergeship.exe does (main.cpp) -- runs Ship of Harkinian (soh.wasm)
// and 2 Ship 2 Harkinian (2ship.wasm), side modules dlopen'ed RTLD_LOCAL as Android dlopens libsoh.so/lib2ship.so,
// in one page and one canvas, on the libultraship linked into this module.
//
// (The side modules sit in the page's file system as soh.so / 2ship.so: the page creates them with
// FS.createPreloadedFile, whose .so plugin compiles them off the main thread first; a module this big may not be
// compiled synchronously on the main thread, which a plain dlopen of an uncompiled file would do.)
//
// The browser owns the loop: one MsEngine_RunFrame per animation frame (emscripten_set_main_loop). Everything
// (configs, logs, saves, the archives) lives in /mergeship, an IndexedDB-backed folder the page (web/shell.html)
// mounts and fills before main runs: the port archives from the server, oot.o2r / mm.o2r from the player's own ROMs.
// The page writes it back to IndexedDB every few seconds and when the tab hides; Module.msSync() asks for it now.
#include "EngineModule.h"
#include "NetService.h"

#include <functional>

#include <mergeship/AnchorNet.h>
#include <mergeship/SharedSave.h>
#include <ship/SharedAbi.h>

#include <SDL2/SDL.h>
#include <dirent.h>
#include <dlfcn.h>
#include <emscripten.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <atomic>
#include <map>
#include <thread>
#include <memory>
#include <string>
#include <vector>

#include <libultraship/bridge/consolevariablebridge.h>

extern "C" int LUS_WebTargetFps(void);         // libultraship gfx_sdl2.cpp: the rate the game wants frames at
extern "C" void LUS_WebSetRefreshRate(int hz); // libultraship gfx_sdl2.cpp: the display's measured refresh rate
extern "C" void PrewarmWorkers(int count);     // EM_JS at the end: the game threads' workers (threaded build)
static bool sEngineFileLoaded[2] = { false, false }; // index in kEngineFiles: emscripten_dlopen loaded it

using namespace MergeShipHost;
using Clock = std::chrono::steady_clock;

namespace {

FILE* sLog = nullptr;

void Logf(const char* format, ...) {
    char buffer[2048];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    printf("[host] %s\n", buffer);
    if (sLog != nullptr) {
        const time_t now = time(nullptr);
        struct tm local = {};
        localtime_r(&now, &local);
        fprintf(sLog, "[%02d:%02d:%02d] [host] %s\n", local.tm_hour, local.tm_min, local.tm_sec, buffer);
        fflush(sLog);
    }
}

void HostLog(void*, int32_t level, const char* message) {
    Logf("%s%s", level >= 2 ? "ERROR: " : level == 1 ? "warning: " : "", message);
}

const char* EngineKey(int32_t id) {
    return id == MS_ENGINE_SOH ? "soh" : id == MS_ENGINE_2SHIP ? "2ship" : "none";
}

// The shared saves (include/mergeship/SharedSave.h), one per Ocarina of Time file slot, as on Windows:
// Save/mergeship_shared_N.bin next to SoH's own saves.
class SharedSaveStore {
  public:
    MsSharedSave* Get(int32_t slot) {
        auto it = mSaves.find(slot);
        if (it != mSaves.end()) {
            return it->second.get();
        }
        auto save = std::make_unique<MsSharedSave>();
        Reset(*save, slot);
        if (slot >= 0) {
            if (FILE* file = fopen(Path(slot).c_str(), "rb")) {
                auto loadedBuffer = std::make_unique<MsSharedSave>();
                MsSharedSave& loaded = *loadedBuffer;
                memset(&loaded, 0, sizeof(loaded));
                const size_t read = fread(&loaded, 1, sizeof(loaded), file);
                fclose(file);
                const bool v1 = (read == MS_SHARED_SAVE_V1_SIZE) && (loaded.version == 1u) &&
                                (loaded.size == MS_SHARED_SAVE_V1_SIZE);
                // Version 2 is version 3's prefix: it loads with no team checks yet (SharedSave.h).
                const bool v2 = (read == MS_SHARED_SAVE_V2_SIZE) && (loaded.version == 2u) &&
                                (loaded.size == MS_SHARED_SAVE_V2_SIZE);
                // Version 3 is version 4's prefix: it loads with no buttons to carry (BUG-0101).
                const bool v3 = (read == MS_SHARED_SAVE_V3_SIZE) && (loaded.version == 3u) &&
                                (loaded.size == MS_SHARED_SAVE_V3_SIZE);
                // Version 4 is version 5's prefix: no B sword to carry, no mask given away (BUG-0120, BUG-0127).
                const bool v4 = (read == MS_SHARED_SAVE_V4_SIZE) && (loaded.version == 4u) &&
                                (loaded.size == MS_SHARED_SAVE_V4_SIZE);
                if (loaded.magic == MS_SHARED_SAVE_MAGIC &&
                    (v1 || v2 || v3 || v4 || (read == sizeof(loaded) && loaded.version == MS_SHARED_SAVE_VERSION &&
                                  loaded.size == sizeof(MsSharedSave)))) {
                    *save = loaded;
                    save->version = MS_SHARED_SAVE_VERSION;
                    save->size = sizeof(MsSharedSave);
                    save->saveSlot = slot;
                    Logf("shared save %d loaded (generation %u, last written by %s)", slot, save->generation,
                         EngineKey(save->lastWriter));
                } else {
                    Logf("warning: shared save %d on disk is not version %u (%zu bytes); starting a new one", slot,
                         MS_SHARED_SAVE_VERSION, read);
                }
            }
        }
        MsSharedSave* result = save.get();
        mSaves[slot] = std::move(save);
        return result;
    }

    void Commit(int32_t slot) {
        if (slot < 0) {
            return;
        }
        MsSharedSave* save = Get(slot);
        mkdir("Save", 0755);
        const std::string path = Path(slot);
        const std::string temp = path + ".tmp";
        FILE* file = fopen(temp.c_str(), "wb");
        if (file == nullptr) {
            Logf("ERROR: cannot write %s", temp.c_str());
            return;
        }
        const bool ok = fwrite(save, 1, sizeof(*save), file) == sizeof(*save);
        fclose(file);
        if (!ok || rename(temp.c_str(), path.c_str()) != 0) {
            Logf("ERROR: cannot write %s", path.c_str());
            return;
        }
        Logf("shared save %d written (generation %u, by %s)", slot, save->generation, EngineKey(save->lastWriter));
        MAIN_THREAD_ASYNC_EM_ASM({ if (Module.msSync) Module.msSync(); });
    }

  private:
    static std::string Path(int32_t slot) {
        return "Save/mergeship_shared_" + std::to_string(slot + 1) + ".bin";
    }
    static void Reset(MsSharedSave& save, int32_t slot) {
        memset(&save, 0, sizeof(save));
        save.magic = MS_SHARED_SAVE_MAGIC;
        save.version = MS_SHARED_SAVE_VERSION;
        save.size = sizeof(MsSharedSave);
        save.saveSlot = slot;
    }

    std::map<int32_t, std::unique_ptr<MsSharedSave>> mSaves;
};

struct Engine {
    std::string key; // "soh" / "2ship"
    EngineModule module;
    int32_t (*drawInterpolated)(void) = nullptr; // MsEngine_DrawInterpolated (browser builds of the engines)
};

class Host {
  public:
    bool Start();
    void Frame();
    int32_t ExtractRom(int32_t engineId, const char* romPath, const char* destDir,
                       void (*progress)(void* user, uint64_t done, uint64_t total), void* user) {
        for (auto& engine : mEngines) {
            if (engine->module.Id() == engineId) {
                if (romPath == nullptr) {
                    return engine->module.ExtractRom(nullptr, nullptr, nullptr, nullptr);
                }
                Logf("extracting %s with %s's extractor into %s", romPath, EngineKey(engineId), destDir);
                const int32_t result = engine->module.ExtractRom(romPath, destDir, progress, user);
                Logf("%s extraction %s (%d)", EngineKey(engineId), result == 0 ? "done" : "FAILED", result);
                return result;
            }
        }
        return -1;
    }

    void RequestTransfer(const MsTransfer& transfer);
    MsSharedSave* SharedSave(int32_t slot) {
        return mSharedSaves.Get(slot);
    }
    void CommitSharedSave(int32_t slot) {
        mSharedSaves.Commit(slot);
    }
    void* EngineContext(int32_t engineId) {
        for (auto& engine : mEngines) {
            if (engine->module.Id() == engineId) {
                return engine->module.Context();
            }
        }
        return nullptr;
    }

  private:
    bool LoadEngines();
    bool StartExtraction();
    void ExtractionFrame();
    bool RunGame();
    bool InitEngines();
    void Transfer();
    [[noreturn]] void Exit(int code);

    std::vector<std::unique_ptr<Engine>> mEngines;
    size_t mActive = 0;
    Clock::time_point mBegin;
    double mNextFrameAt = 0.0; // emscripten_get_now() ms when the next frame slot is due
    // ROM extraction before the engines start (the page's ROMs in /mergeship/roms -> oot.o2r / mm.o2r)
    bool mExtracting = false;
    std::thread mExtractThread;
    std::function<void()> mExtractWork;
    std::atomic<bool> mExtractDone{ false };
    std::atomic<uint64_t> mExtractCount{ 0 }, mExtractTotal{ 0 };
    std::atomic<int> mExtractStage{ 0 }; // 1 = Ocarina of Time, 2 = Majora's Mask
    std::vector<std::string> mExtractedRoms;
    double mLastProgressShown = 0.0;

    MsHostServices mServices = {};
    uint64_t mFrames = 0;
    double mLastRateReport = 0.0;
    uint64_t mLastRateFrames = 0;
    bool mTransferPending = false;
    MsTransfer mTransfer = {};
    int mTransfers = 0;
    SharedSaveStore mSharedSaves;
    NetService mNet;
};

void HostRequestTransfer(void* host, const MsTransfer* transfer) {
    if (host != nullptr && transfer != nullptr) {
        static_cast<Host*>(host)->RequestTransfer(*transfer);
    }
}

void* HostGetSharedSave(void* host, int32_t slot) {
    return static_cast<Host*>(host)->SharedSave(slot);
}

void HostCommitSharedSave(void* host, int32_t slot) {
    static_cast<Host*>(host)->CommitSharedSave(slot);
}

void* HostGetEngineContext(void* host, int32_t engineId) {
    return static_cast<Host*>(host)->EngineContext(engineId);
}

// MsHostServices.SetMenuMirror / GetMenuMirror (BUG-0096): each engine's menu as plain data, for the other's menu.
static const struct MsMenuMirror* sMenuMirrors[4] = {};

void HostSetMenuMirror(void*, int32_t engineId, const struct MsMenuMirror* mirror) {
    if ((engineId >= 0) && (engineId < 4)) {
        sMenuMirrors[engineId] = mirror;
    }
}

const struct MsMenuMirror* HostGetMenuMirror(void*, int32_t engineId) {
    return ((engineId >= 0) && (engineId < 4)) ? sMenuMirrors[engineId] : nullptr;
}

// MsHostServices.ExtractRom: an engine's extractor (SoH's in-game MM extraction calls Termina's), as on Windows.
int32_t HostExtractRom(void* host, int32_t engineId, const char* romPath, const char* destDir,
                       void (*progress)(void* user, uint64_t done, uint64_t total), void* user) {
    return static_cast<Host*>(host)->ExtractRom(engineId, romPath, destDir, progress, user);
}

void Host::RequestTransfer(const MsTransfer& transfer) {
    if (mTransferPending) {
        Logf("warning: transfer %s -> %s ignored: one is already pending", EngineKey(transfer.from),
             EngineKey(transfer.to));
        return;
    }
    mTransfer = {};
    memcpy(&mTransfer, &transfer, transfer.size < sizeof(MsTransfer) ? transfer.size : sizeof(MsTransfer));
    if (!MS_TRANSFER_HAS(&transfer, saveSlot)) {
        mTransfer.saveSlot = -1;
    }
    if (!MS_TRANSFER_HAS(&transfer, playerForm)) {
        mTransfer.flags &= ~MS_TRANSFER_FLAG_PLAYER_BODY;
        mTransfer.playerAge = mTransfer.playerForm = -1;
    }
    mTransfer.size = sizeof(MsTransfer);
    mTransfer.playerName[sizeof(mTransfer.playerName) - 1] = '\0';
    mTransfer.unifiedSeedFile[sizeof(mTransfer.unifiedSeedFile) - 1] = '\0';
    mTransferPending = true;
    Logf("transfer requested: %s -> %s, entrance 0x%X, flags 0x%X, file slot %d", EngineKey(transfer.from),
         EngineKey(transfer.to), transfer.entrance, mTransfer.flags, mTransfer.saveSlot);
}

void Host::Transfer() {
    mTransferPending = false;
    size_t target = mEngines.size();
    for (size_t i = 0; i < mEngines.size(); i++) {
        if (mEngines[i]->module.Id() == mTransfer.to) {
            target = i;
        }
    }
    if (target == mEngines.size() || target == mActive) {
        Logf("ERROR: transfer to %s impossible (not loaded, or already active)", EngineKey(mTransfer.to));
        MsTransfer back = mTransfer;
        back.from = mTransfer.to;
        back.to = mTransfer.from;
        back.entrance = -1;
        mEngines[mActive]->module.Suspend();
        mEngines[mActive]->module.Resume(&back);
        return;
    }
    mTransfer.sharedSave = mSharedSaves.Get(mTransfer.saveSlot);
    mTransfer.sharedSaveSize = sizeof(MsSharedSave);
    const auto start = Clock::now();
    mEngines[mActive]->module.Suspend();
    mNet.SetActiveEngine(mEngines[target]->module.Id());
    mEngines[target]->module.Resume(&mTransfer);
    mActive = target;
    mTransfers++;
    Logf("transfer %d: now %s (entrance 0x%X), took %.1f ms", mTransfers, mEngines[mActive]->module.Name().c_str(),
         mTransfer.entrance, std::chrono::duration<double, std::milli>(Clock::now() - start).count());
}

bool Host::LoadEngines() {
    // SoH first: it owns the window, audio device and controllers; 2Ship borrows them.
    const std::pair<const char*, const char*> wanted[] = { { "soh", "/lib/soh.so" }, { "2ship", "/lib/2ship.so" } };
    const char* lusAbi = LUS_GetAbiId();
    Logf("libultraship ABI %s", lusAbi);
    for (size_t index = 0; index < 2; index++) {
        const auto& [key, library] = wanted[index];
        auto engine = std::make_unique<Engine>();
        engine->key = key;
        if (!sEngineFileLoaded[index]) {
            // (not on this site, or emscripten_dlopen failed: a second dlopen of a failed module asserts)
            if (!mEngines.empty()) {
                Logf("warning: %s is not loaded: running without it", key);
                continue;
            }
            Logf("ERROR: %s is not loaded", key);
            return false;
        }
        if (!engine->module.Load(library)) {
            if (!mEngines.empty()) {
                // A site without 2ship.wasm (Hyrule only): OoT runs, Termina's door stays shut
                // (RequestTransfer refuses a game that is not loaded).
                Logf("warning: cannot load %s (%s): running without it", key, engine->module.Error().c_str());
                continue;
            }
            Logf("ERROR: cannot load %s: %s", key, engine->module.Error().c_str());
            return false;
        }
        if (!engine->module.CheckAbi(lusAbi)) {
            Logf("ERROR: %s does not match this host: %s", key, engine->module.Error().c_str());
            return false;
        }
        // (the engine's library is loaded already: dlopen returns it, and dlsym finds the optional export)
        if (void* lib = dlopen(library, RTLD_NOW | RTLD_LOCAL)) {
            engine->drawInterpolated = reinterpret_cast<int32_t (*)(void)>(dlsym(lib, "MsEngine_DrawInterpolated"));
        }
        Logf("loaded %s (%s)%s", key, engine->module.Name().c_str(),
             engine->drawInterpolated != nullptr ? ", interpolated frames per animation frame" : "");
        mEngines.push_back(std::move(engine));
    }
    return true;
}

bool Host::InitEngines() {
    static char program[] = "mergeship";
    static char* argv[] = { program, nullptr };
    mServices.size = sizeof(MsHostServices);
    mServices.apiVersion = MS_ENGINE_API_VERSION;
    mServices.flags = MS_HOST_FLAG_NONE;
    mServices.host = this;
    mServices.RequestTransfer = HostRequestTransfer;
    mServices.Log = HostLog;
    mServices.GetSharedSave = HostGetSharedSave;
    mServices.CommitSharedSave = HostCommitSharedSave;
    mServices.GetEngineContext = HostGetEngineContext;
    mServices.ExtractRom = HostExtractRom;
    mServices.SetMenuMirror = HostSetMenuMirror; // BUG-0096: each menu shows the other game's settings
    mServices.GetMenuMirror = HostGetMenuMirror;
    std::vector<int32_t> engineIds;
    for (auto& engine : mEngines) {
        engineIds.push_back(engine->module.Id());
    }
    mNet.Init(engineIds, [](const char* message) { Logf("%s", message); });
    mServices.net = mNet.Api();

    for (size_t i = 0; i < mEngines.size(); i++) {
        auto& engine = *mEngines[i];
        if (i > 0) {
            mEngines[0]->module.Suspend();
            mServices.shareContext = mEngines[0]->module.Context();
        }
        const auto start = Clock::now();
        Logf("initializing %s", engine.module.Name().c_str());
        if (engine.module.Init(&mServices, 1, argv) != 0) {
            Logf("ERROR: %s failed to initialize", engine.module.Name().c_str());
            return false;
        }
        Logf("%s initialized in %.2f s", engine.module.Name().c_str(),
             std::chrono::duration<double>(Clock::now() - start).count());
        if (i > 0) {
            engine.module.Suspend();
            mEngines[0]->module.Resume(nullptr);
        }
    }
    mActive = 0;
    mNet.SetActiveEngine(mEngines[mActive]->module.Id());
    return true;
}

void Host::Exit(int code) {
    Logf("shutting down (exit code %d)", code);
    for (auto& engine : mEngines) {
        engine->module.Shutdown();
    }
    mNet.Shutdown();
    Logf("exit %d", code);
    if (sLog != nullptr) {
        fclose(sLog);
    }
    // As on Windows: the games share one window, GL context and audio device and cannot tear them down while the
    // other still points into them. Everything worth keeping was written by Shutdown above: into IndexedDB, then the
    // page shows that the game ended.
    emscripten_cancel_main_loop();
    MAIN_THREAD_EM_ASM({ if (Module.msSync) Module.msSync(); if (Module.onGameExit) Module.onGameExit($0); }, code);
    emscripten_force_exit(code);
    _exit(code);
}

bool Host::Start() {
    if (!LoadEngines()) {
        Exit(2);
    }
    if (StartExtraction()) {
        return true; // the game starts when the extraction is done (ExtractionFrame)
    }
    return RunGame();
}

bool Host::RunGame() {
    // the display's refresh rate, measured by the page on its idle start screen (median animation frame interval)
    const int hz = MAIN_THREAD_EM_ASM_INT({ return Module.msRefreshHz | 0; });
    if (hz > 0) {
        LUS_WebSetRefreshRate(hz);
        Logf("display refresh rate: %d Hz", hz);
    }
    if (!InitEngines()) {
        Exit(3);
    }
    mBegin = Clock::now();
    MAIN_THREAD_EM_ASM({ if (Module.msStarted) Module.msStarted(); });
    return true;
}

// The ROMs the player picked on the page (in /mergeship/roms): each archive that is missing is built from one, on a
// worker thread (the page stays responsive and shows the progress), with the engines' own extractors: SoH's (torch)
// for oot.o2r, Termina's (2Ship, ZAPD) for mm.o2r. Their files are in /assets (the page unpacks extract.tar.gz).
bool Host::StartExtraction() {
    std::vector<std::string> roms;
    if (DIR* dir = opendir("/mergeship/roms")) {
        while (dirent* entry = readdir(dir)) {
            const std::string name = entry->d_name;
            const auto dot = name.find_last_of('.');
            const std::string ext = dot == std::string::npos ? "" : name.substr(dot);
            if (ext == ".z64" || ext == ".n64" || ext == ".v64") {
                roms.push_back("/mergeship/roms/" + name);
            }
        }
        closedir(dir);
    }
    struct stat st;
    const bool needOot = stat("/mergeship/oot.o2r", &st) != 0;
    const bool needMm = stat("/mergeship/mm.o2r", &st) != 0;
    if (roms.empty() || (!needOot && !needMm)) {
        return false;
    }
    Engine* soh = nullptr;
    Engine* mm = nullptr;
    for (auto& engine : mEngines) {
        (engine->key == "soh" ? soh : mm) = engine.get();
    }
    Logf("building archives from %zu ROM(s)%s%s", roms.size(), needOot ? " (oot.o2r)" : "", needMm ? " (mm.o2r)" : "");
    mExtracting = true;
    mExtractDone = false;
    mExtractWork = [this, roms, soh, mm]() {
        auto progress = [](void* user, uint64_t done, uint64_t total) {
            Host* host = static_cast<Host*>(user);
            host->mExtractCount = done;
            host->mExtractTotal = total;
        };
        // (2Ship's extractor finds its files in "assets" beside the program: the root, where the page put them)
        chdir("/");
        for (const std::string& rom : roms) {
            struct stat st;
            int32_t result = -1;
            if (soh != nullptr && stat("/mergeship/oot.o2r", &st) != 0 && stat("/mergeship/oot-mq.o2r", &st) != 0) {
                mExtractStage = 1;
                mExtractCount = mExtractTotal = 0;
                result = soh->module.ExtractRom(rom.c_str(), "/mergeship", progress, this);
                Logf("%s: Ocarina of Time extraction %d", rom.c_str(), result);
            }
            if (result != 0 && mm != nullptr && stat("/mergeship/mm.o2r", &st) != 0) {
                mExtractStage = 2;
                mExtractCount = mExtractTotal = 0;
                result = mm->module.ExtractRom(rom.c_str(), "/mergeship", progress, this);
                Logf("%s: Majora's Mask extraction %d", rom.c_str(), result);
            }
            if (result == 0) {
                mExtractedRoms.push_back(rom);
            }
        }
        chdir("/mergeship");
        mExtractDone = true;
    };
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    // (single-threaded: ExtractionFrame runs it once the page has shown "building", and the page waits)
    // (which archives: 1 = oot.o2r, 2 = mm.o2r, 3 = both, for the page's line)
    MAIN_THREAD_EM_ASM({ if (Module.msProgress) Module.msProgress($0, 0); }, (needOot ? 1 : 0) | (needMm ? 2 : 0));
#else
    mExtractThread = std::thread(mExtractWork);
#endif
    return true;
}

void Host::ExtractionFrame() {
    const double now = emscripten_get_now();
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    if (!mExtractDone && mExtractWork) {
        // (the frame after StartExtraction: the page has drawn its "building" line)
        auto work = std::move(mExtractWork);
        mExtractWork = nullptr;
        work();
    }
#endif
    if (!mExtractDone) {
        if (now - mLastProgressShown > 250.0) {
            mLastProgressShown = now;
            const int stage = mExtractStage;
            const uint64_t total = mExtractTotal, done = mExtractCount;
            const int percent = total > 0 ? (int)(done * 100 / total) : 0;
            MAIN_THREAD_EM_ASM({ if (Module.msProgress) Module.msProgress($0, $1); }, stage, percent);
        }
        return;
    }
    if (mExtractThread.joinable()) {
        mExtractThread.join();
    }
    mExtracting = false;
    // the ROMs aren't needed any more (the archives are what the game reads): free the browser's storage
    for (const std::string& rom : mExtractedRoms) {
        remove(rom.c_str());
    }
    MAIN_THREAD_EM_ASM({ if (Module.msSync) Module.msSync(); });
    struct stat st;
    if (stat("/mergeship/oot.o2r", &st) != 0 && stat("/mergeship/oot-mq.o2r", &st) != 0) {
        Logf("ERROR: no oot.o2r could be built from the ROMs");
        MAIN_THREAD_EM_ASM({ if (Module.onGameExit) Module.onGameExit(5); });
        emscripten_cancel_main_loop();
        return;
    }
    RunGame();
}

// One animation frame. requestAnimationFrame calls this at the display's rate. A frame slot comes due at the rate
// the game asks for (LUS_WebTargetFps: its update rate, 20/30/60 Hz, or with interpolation the interpolated rate,
// e.g. the display's with Match Refresh Rate), which the other platforms get from the renderer waiting for the next
// frame time (gfx_sdl2.cpp SyncFramerateWithTime, a no-op here: it would freeze the page). A due slot draws the next
// interpolated frame of the last game frame if one is left (MsEngine_DrawInterpolated), else runs the next game
// frame, which draws its first. (The display's refresh rate comes from the page, measured while it was idle:
// RunGame hands it to libultraship for Match Refresh Rate and the interpolation cap. Measured during play it was
// the rate the browser managed, which sinks under load.)
void Host::Frame() {
    if (mExtracting) {
        ExtractionFrame();
        return;
    }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    mNet.Step(); // (no network thread: the Anchor socket is serviced here, every animation frame)
#endif
    const double now = emscripten_get_now();
    const int fps = LUS_WebTargetFps() > 0 ? LUS_WebTargetFps() : 20;
    const double interval = 1000.0 / fps;
    if (mNextFrameAt == 0.0 || now - mNextFrameAt > 250.0) {
        mNextFrameAt = now; // first frame, or the tab slept: start over instead of catching up
    }
    // (a quarter of a slot early still counts: animation frames jitter around the display's period)
    if (now + interval * 0.25 < mNextFrameAt) {
        return;
    }
    mNextFrameAt += interval;
    const auto drawInterpolated = mEngines[mActive]->drawInterpolated;
    if (drawInterpolated != nullptr && drawInterpolated() != 0) {
        return;
    }
    const int32_t result = mEngines[mActive]->module.RunFrame();
    mFrames++;
    if (result == MS_FRAME_EXITED) {
        Logf("%s exited after %llu frames", mEngines[mActive]->module.Name().c_str(), (unsigned long long)mFrames);
        Exit(0);
    }
    if (result == MS_FRAME_ERROR) {
        Logf("ERROR: %s reported an unrecoverable error", mEngines[mActive]->module.Name().c_str());
        Exit(4);
    }
    if (mTransferPending) {
        Transfer();
        return;
    }
    const double sinceStart = std::chrono::duration<double>(Clock::now() - mBegin).count();
    if (sinceStart - mLastRateReport >= 30.0) {
        Logf("%s: %.1f frames/s", mEngines[mActive]->module.Name().c_str(),
             (mFrames - mLastRateFrames) / (sinceStart - mLastRateReport));
        mLastRateReport = sinceStart;
        mLastRateFrames = mFrames;
    }
}

void HostFrame(void* host) {
    static_cast<Host*>(host)->Frame();
}

// The engines are loaded first with emscripten_dlopen (asynchronous: a module this big may not be compiled on the
// main thread synchronously; and unlike the file system's .so preload plugin it books the module, so every thread
// shares one copy of its data), one after the other; then the host starts (EngineModule's dlopen finds them loaded).
const char* const kEngineFiles[] = { "/lib/soh.so", "/lib/2ship.so" };

void StartHost();

void StartHost() {
    Host* host = new Host();
    if (!host->Start()) {
        return;
    }
    // 0 fps: requestAnimationFrame; no simulated infinite loop: this runs in a callback, the runtime stays alive
    emscripten_set_main_loop_arg(HostFrame, host, 0, false);
}

void LoadEngineFile(size_t index);
void EngineFileLoaded(void* user, void* handle) {
    (void)handle;
    const size_t index = (size_t)(uintptr_t)user;
    sEngineFileLoaded[index] = true;
    Logf("compiled %s", kEngineFiles[index]);
    LoadEngineFile(index + 1);
}
void EngineFileFailed(void* user) {
    const size_t index = (size_t)(uintptr_t)user;
    const char* why = dlerror();
    Logf("%s not loaded: %s", kEngineFiles[index], why != nullptr ? why : "?");
    LoadEngineFile(index + 1);
}
void LoadEngineFile(size_t index) {
    if (index >= sizeof(kEngineFiles) / sizeof(kEngineFiles[0])) {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
        StartHost(); // (single-threaded: no workers)
#else
        PrewarmWorkers(20);
#endif
        return;
    }
    struct stat st;
    if (stat(kEngineFiles[index], &st) != 0) {
        Logf("%s is not on this site", kEngineFiles[index]);
        LoadEngineFile(index + 1);
        return;
    }
    emscripten_dlopen(kEngineFiles[index], RTLD_NOW | RTLD_LOCAL, (void*)(uintptr_t)index, EngineFileLoaded,
                      EngineFileFailed);
}

} // namespace

// The workers the games' threads will run on, made now that the engines are loaded: a worker made after a dlopen gets
// the compiled module with its first message and only instantiates it, where the start-up pool's workers each read
// and compiled every module themselves (34 MB each: Firefox ran out of memory). Every thread the games start during
// their init has to find a worker ready (one made later only starts when the main thread yields, and a main thread
// waiting on it never does): two engines' resource loaders (2 each), audio, saves, logging, the network, with room.
#ifdef __EMSCRIPTEN_PTHREADS__
EM_JS(void, PrewarmWorkers, (int count), {
    for (let i = 0; i < count; i++) {
        PThread.allocateUnusedWorker();
    }
    Promise.all(PThread.unusedWorkers.map((w) => PThread.loadWasmModuleToWorker(w)))
        .then(() => _MergeShip_WorkersReady())
        .catch((e) => { err('worker start failed: ' + e); _MergeShip_WorkersReady(); });
});

extern "C" EMSCRIPTEN_KEEPALIVE void MergeShip_WorkersReady() {
    Logf("workers ready");
    StartHost();
}
#endif

// The games' static tables are built in functions with very large frames: the main thread's stack is 16 MB
// (-sSTACK_SIZE in host/CMakeLists.txt), as the Windows host reserves (/STACK) and Android's game thread gets.
int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    // The page mounted /mergeship (IndexedDB) and put the archives in it before calling main.
    mkdir("/mergeship", 0755);
    chdir("/mergeship");
    sLog = fopen("mergeship-host.log", "w");
    Logf("MergeShip2 (browser) starting");
    LoadEngineFile(0);
    return 0;
}
