#include "Prepare.h"

#include "EngineModule.h"

#include <ship/SharedAbi.h>

#include <windows.h>
#include <shellapi.h>

#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace MergeShipHost {
namespace {

constexpr const char* kStamp = "prepared.txt";     // written last: the archives beside it are complete
constexpr const char* kLock = "prepare.lock";      // held open while a --prepare runs
constexpr const char* kWorkDir = "prepare-work";   // unfinished archives and copies of the ROMs
constexpr const char* kOotArchive = "oot.o2r";
constexpr const char* kOotMqArchive = "oot-mq.o2r"; // from a Master Quest ROM, instead of oot.o2r
constexpr const char* kMmArchive = "mm.o2r";

struct Rom {
    const char* id;      // the input's name in wrong-input lines
    const char* title;   // the game, for messages
    const char* other;   // the other game
    const wchar_t* dll;
    char otherCode;      // the third letter of the other game's code (CZLE, NZSE) in a ROM header
    std::wstring path;
    std::string key;     // which copy this is; empty: no readable N64 ROM
    bool isOther = false;
};

bool Exists(const char* path) {
    std::error_code ec;
    return fs::is_regular_file(path, ec) && (fs::file_size(path, ec) > 0) && !ec;
}

void Progress(double fraction, const std::string& text) {
    printf("progress %.2f %s\n", fraction, text.c_str());
    fflush(stdout);
}

int Fail(const std::string& reason) {
    printf("%s\n", reason.c_str());
    fflush(stdout);
    return 1;
}

int WrongInput(const Rom& rom, const std::string& reason) {
    printf("wrong-input %s %s\n", rom.id, reason.c_str());
    fflush(stdout);
    return 3;
}

// Fills in which copy the player's ROM is, from its size and first bytes (its header, with the game's checksums).
void Identify(Rom& rom) {
    std::ifstream file(fs::path(rom.path), std::ios::binary);
    unsigned char head[4096];
    if (rom.path.empty() || !file.read(reinterpret_cast<char*>(head), sizeof(head))) {
        return;
    }
    size_t swap; // .z64, .v64 and .n64 differ in byte order only
    if ((head[0] == 0x80) && (head[1] == 0x37) && (head[2] == 0x12) && (head[3] == 0x40)) {
        swap = 0;
    } else if ((head[0] == 0x37) && (head[1] == 0x80) && (head[2] == 0x40) && (head[3] == 0x12)) {
        swap = 1;
    } else if ((head[0] == 0x40) && (head[1] == 0x12) && (head[2] == 0x37) && (head[3] == 0x80)) {
        swap = 3;
    } else {
        return;
    }
    uint64_t hash = 0xCBF29CE484222325ull; // FNV-1a
    for (size_t i = 0; i < sizeof(head); i++) {
        hash = (hash ^ head[i ^ swap]) * 0x100000001B3ull;
    }
    std::error_code ec;
    const uint64_t size = fs::file_size(fs::path(rom.path), ec);
    char key[48];
    snprintf(key, sizeof(key), "%llu-%016llx", (unsigned long long)size, (unsigned long long)hash);
    rom.key = key;
    rom.isOther = (head[0x3C ^ swap] == 'Z') && (head[0x3D ^ swap] == (unsigned char)rom.otherCode);
}

// The stamp's first line. The games throw away an archive made by another major version of theirs, so that is what
// makes one out of date here too.
std::string StampVersion() {
    return "archives soh-" MERGESHIP_SOH_MAJOR " 2ship-" MERGESHIP_2SHIP_MAJOR;
}

// True if the finished archives here are this version's and come from these ROMs. A ROM that is gone, or was not
// given, is no reason to build again.
bool AlreadyBuilt(const Rom& oot, const Rom& mm) {
    if (!Exists(kMmArchive) || (!Exists(kOotArchive) && !Exists(kOotMqArchive))) {
        return false;
    }
    std::ifstream stamp(kStamp);
    std::string version;
    std::string ootKey;
    std::string mmKey;
    if (!std::getline(stamp, version) || !std::getline(stamp, ootKey) || !std::getline(stamp, mmKey)) {
        return false;
    }
    std::error_code ec;
    const auto same = [&ec](const Rom& rom, const std::string& key) {
        return rom.path.empty() || !fs::exists(fs::path(rom.path), ec) || (rom.key == key);
    };
    return (version == StampVersion()) && same(oot, ootKey) && same(mm, mmKey);
}

struct Step {
    double from;
    double to;
    std::string text;
    int shown = -1;
};

void OnProgress(void* user, uint64_t done, uint64_t total) {
    Step& step = *static_cast<Step*>(user);
    const double part = total == 0 ? 0.0 : (done >= total ? 1.0 : (double)done / (double)total);
    const double fraction = step.from + (step.to - step.from) * part;
    const int percent = (int)(fraction * 100.0);
    if (percent != step.shown) {
        step.shown = percent;
        Progress(fraction, step.text);
    }
}

// Runs one game's extractor on its ROM, into the work folder. Returns the exit code.
int Extract(const Rom& rom, double from, double to) {
    EngineModule module; // stays loaded: the process ends without unloading the games
    if (!module.Load(rom.dll) || !module.CheckAbi(LUS_GetAbiId())) {
        return Fail("Can't load " + module.Name() + ": " + module.Error() + ". Install the game again.");
    }
    // The extractors take the path as plain text and want a lowercase extension; a copy has both.
    const fs::path copy = fs::path(kWorkDir) / (std::string(rom.id) + ".z64");
    std::error_code ec;
    fs::copy_file(fs::path(rom.path), copy, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        return Fail(std::string("Can't copy the ") + rom.title + " ROM. Check that the drive has free space.");
    }
    Step step{ from, to, std::string("Building from ") + rom.title };
    const int32_t result = module.ExtractRom(copy.string().c_str(), kWorkDir, OnProgress, &step);
    fs::remove(copy, ec);
    if (result == 2) { // both extractors: not a ROM they know
        return WrongInput(rom, std::string("This ") + rom.title + " version isn't supported, or the file is damaged.");
    }
    if (result != 0) {
        return Fail(std::string("Building from ") + rom.title + " failed (code " + std::to_string(result) +
                    "). Check that the drive has free space, then set up again.");
    }
    return 0;
}

int Prepare(Rom& oot, Rom& mm) {
    std::error_code ec;
    Identify(oot);
    Identify(mm);
    if (AlreadyBuilt(oot, mm)) {
        fs::remove_all(kWorkDir, ec);
        Progress(1.0, "Already built");
        return 0;
    }
    for (const Rom* rom : { &oot, &mm }) {
        if (rom->path.empty() || !fs::exists(fs::path(rom->path), ec)) {
            return WrongInput(*rom, std::string("Choose your ") + rom->title + " ROM.");
        }
        if (rom->isOther) {
            return WrongInput(*rom, std::string("This is ") + rom->other + ". Choose your " + rom->title + " ROM.");
        }
        if (rom->key.empty()) {
            return WrongInput(*rom, "This isn't an N64 ROM. Choose a .z64, .n64 or .v64 file; unpack a zipped one.");
        }
    }

    // Everything is made in the work folder (a run that was stopped leaves it), so what was built before stays good until
    // the new archives are complete.
    fs::remove_all(kWorkDir, ec);
    fs::create_directories(kWorkDir);
    Progress(0.0, "Checking your ROMs");
    // Majora's Mask first: fewer versions of it work, so a wrong one shows sooner.
    int result = Extract(mm, 0.02, 0.50);
    if (result == 0) {
        result = Extract(oot, 0.50, 0.98);
    }
    if (result == 0) {
        fs::remove(kStamp); // while the archives change places, nothing here counts as built
        for (const char* name : { kOotArchive, kOotMqArchive, kMmArchive }) {
            fs::remove(name, ec); // an oot.o2r left beside a new oot-mq.o2r would be a second game
            const fs::path made = fs::path(kWorkDir) / name;
            if (fs::exists(made)) {
                fs::rename(made, name);
            }
        }
        const fs::path stamp = fs::path(kWorkDir) / kStamp;
        std::ofstream out(stamp);
        out << StampVersion() << '\n' << oot.key << '\n' << mm.key << '\n';
        out.close();
        if (!out) {
            result = Fail("Can't write to the game's data folder. Check that the drive has free space.");
        } else {
            fs::rename(stamp, kStamp);
            Progress(1.0, "Ready to play");
        }
    }
    fs::remove_all(kWorkDir, ec);
    return result;
}

} // namespace

PrepareRequest ParsePrepare() {
    PrepareRequest request;
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc); // main's argv loses letters outside the codepage
    const auto value = [](const std::wstring& arg, const std::wstring& name, std::wstring& out) {
        if ((arg.compare(0, name.size(), name) == 0) && (arg.size() > name.size())) {
            std::error_code ec;
            out = fs::absolute(fs::path(arg.substr(name.size())), ec).wstring();
        }
    };
    for (int i = 1; (argv != nullptr) && (i < argc); i++) {
        const std::wstring arg = argv[i];
        request.wanted = request.wanted || (arg == L"--prepare");
        value(arg, L"--oot=", request.ootRom);
        value(arg, L"--mm=", request.mmRom);
    }
    LocalFree(argv);
    return request;
}

int RunPrepare(const PrepareRequest& request) {
    // A crash or a missing disk must end the run, not open a window.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    // Windows lets go of the lock however this process ends.
    const HANDLE lock = CreateFileA(kLock, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (lock == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_SHARING_VIOLATION
                   ? Fail("The game is already being set up. Wait for that to finish.")
                   : Fail("Can't write to the game's data folder.");
    }
    Rom oot{ "oot", "Ocarina of Time", "Majora's Mask", L"soh.dll", 'S', request.ootRom };
    Rom mm{ "mm", "Majora's Mask", "Ocarina of Time", L"2ship.dll", 'L', request.mmRom };
    int result;
    try {
        result = Prepare(oot, mm);
    } catch (const std::exception& e) {
        result = Fail(std::string("Setting up the game failed: ") + e.what());
    }
    CloseHandle(lock);
    return result;
}

} // namespace MergeShipHost
