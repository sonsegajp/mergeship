#pragma once

// MergeShip2: the Mod Finder's PC half (the menu page is ModFinder.hpp; in the browser web/mods.js does this work).
// User 2026-12-23: "ensure latest pc mergeship has skull kid seed support and mod manager/finder".
//
//   Get / Pump      HTTPS GETs on worker threads (WinHTTP); their answers are handed over by Pump(), on the menu's thread
//   Install         downloads one GameBanana file, unpacks it (zip, 7z, rar, archives inside archives: archive.dll,
//                   libarchive, loaded when first needed) until it finds the .o2r / .otr / .ootrs files, and puts them in
//                   mods/oot or mods/mm (a folder in the package named after a game decides; ModRouting.hpp reads them)
//   Remove          deletes an install's files. A mod the running game holds open can't be deleted: it is written to
//                   mods/mergeship-remove.txt, which mergeship.exe carries out at its next start (ApplyPendingRemovals)
//
// Every install is listed in mods/mergeship-mods.json, the same list the browser version keeps. Paths in it are relative
// to the game's folder, UTF-8 with forward slashes.
//
// Header-only: declarations for everyone; the code is compiled where MERGESHIP_MODFINDER_PC_IMPL is defined, one file per
// module that includes the Windows API anyway (soh: MergeShipMMExtract.cpp, 2ship: MergeShipHostTest.cpp).

#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace MergeShip::ModFinderPc {

struct InstallRequest {
    std::string game; // "oot" / "mm": where files go that no folder in the package places
    std::string modName, fileName, url;
    int modId = 0, fileId = 0;
    double size = 0;
};

struct InstallStatus {
    bool busy = false, ok = false;
    std::string message;
    double done = 0, total = 0;
};

inline constexpr const char* kModsDir = "mods";
inline constexpr const char* kIndex = "mods/mergeship-mods.json";
inline constexpr const char* kRemovals = "mods/mergeship-remove.txt";

void Get(const std::string& url, std::function<void(int, std::string)> done);
void Pump();
bool Install(const InstallRequest& request); // false: one is running already
InstallStatus Status();
// true: every file is gone; false: some go at the next start
bool RemoveFiles(const std::vector<std::string>& files);
// A mod the running games hold open, moved to mods-removed (beside mods) at the next start: a line "move <file>" in
// kRemovals (ModFinder.hpp's MoveOut, for a mod put in the mods folder some other way). false: not a mods/ path.
bool MoveOutLater(const std::string& file);
std::vector<std::string> PendingRemovals(); // the files leaving at the next start, removed or moved
std::mutex& IndexLock(); // held while kIndex is read or written

inline std::filesystem::path FromUtf8(const std::string& text) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

inline std::string ToUtf8(const std::filesystem::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

} // namespace MergeShip::ModFinderPc

#if defined(MERGESHIP_MODFINDER_PC_IMPL) && defined(_WIN32)

#include <windows.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <fstream>
#include <memory>
#include <set>
#include <stdexcept>
#include <system_error>
#include <thread>

namespace MergeShip::ModFinderPc {

namespace {

namespace fs = std::filesystem;

constexpr int kMaxDepth = 6;
constexpr uint64_t kMaxUnpacked = 16ull << 30; // an archive that grows past this is not a mod

struct Answer {
    std::function<void(int, std::string)> done;
    int status = 0;
    std::string data;
};

// (never freed: a worker thread may outlive the menu, and the game's static destructors)
struct Shared {
    std::mutex lock;
    std::deque<Answer> answers;
    InstallStatus status;
    std::mutex index;
};

Shared& Common() {
    static Shared* shared = new Shared();
    return *shared;
}

void SetStatus(const std::function<void(InstallStatus&)>& change) {
    Shared& shared = Common();
    std::lock_guard<std::mutex> guard(shared.lock);
    change(shared.status);
}

struct HttpHandle {
    HINTERNET handle = nullptr;
    explicit HttpHandle(HINTERNET h) : handle(h) {
    }
    ~HttpHandle() {
        if (handle != nullptr) {
            WinHttpCloseHandle(handle);
        }
    }
    HttpHandle(const HttpHandle&) = delete;
    HttpHandle& operator=(const HttpHandle&) = delete;
};

// One HTTPS GET (redirects followed, https only). `sink` gets the body in pieces and the announced length; false stops.
// Returns the HTTP status, 0 when the server wasn't reached or the download broke off.
int HttpGet(const std::string& url, const std::function<bool(const char*, size_t, uint64_t)>& sink) {
    const std::wstring wide(url.begin(), url.end()); // (every address here is ASCII: UrlEncode)
    URL_COMPONENTS parts = { sizeof(parts) };
    wchar_t host[256] = {};
    std::vector<wchar_t> path(4096, L'\0'), extra(4096, L'\0');
    parts.lpszHostName = host;
    parts.dwHostNameLength = 255;
    parts.lpszUrlPath = path.data();
    parts.dwUrlPathLength = (DWORD)path.size() - 1;
    parts.lpszExtraInfo = extra.data();
    parts.dwExtraInfoLength = (DWORD)extra.size() - 1;
    if (!WinHttpCrackUrl(wide.c_str(), 0, 0, &parts) || (parts.nScheme != INTERNET_SCHEME_HTTPS)) {
        return 0;
    }
    const std::wstring target = std::wstring(path.data()) + extra.data();
    HttpHandle session(WinHttpOpen(L"MergeShipModBrowser/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                   WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    HttpHandle connect(session.handle ? WinHttpConnect(session.handle, host, parts.nPort, 0) : nullptr);
    HttpHandle request(connect.handle ? WinHttpOpenRequest(connect.handle, L"GET", target.c_str(), nullptr,
                                                           WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                           WINHTTP_FLAG_SECURE)
                                      : nullptr);
    if (request.handle == nullptr) {
        return 0;
    }
    WinHttpSetTimeouts(request.handle, 10000, 10000, 20000, 60000);
    if (!WinHttpSendRequest(request.handle, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.handle, nullptr)) {
        return 0;
    }
    DWORD status = 0, size = sizeof(status);
    WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
    uint64_t total = 0;
    wchar_t length[32] = {};
    size = sizeof(length) - sizeof(wchar_t);
    if (WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, length, &size,
                            WINHTTP_NO_HEADER_INDEX)) {
        total = _wcstoui64(length, nullptr, 10);
    }
    std::vector<char> buffer(256 * 1024);
    uint64_t got = 0;
    for (;;) {
        DWORD read = 0;
        if (!WinHttpReadData(request.handle, buffer.data(), (DWORD)buffer.size(), &read)) {
            return 0;
        }
        if (read == 0) {
            break;
        }
        got += read;
        if (!sink(buffer.data(), read, total)) {
            return 0;
        }
    }
    return ((total != 0) && (got < total)) ? 0 : (int)status;
}

// ------------------------------------------------------------------ archive.dll (libarchive)

struct archive;
struct archive_entry;

struct LibArchive {
    archive* (*read_new)() = nullptr;
    int (*support_filter_all)(archive*) = nullptr;
    int (*support_format_all)(archive*) = nullptr;
    int (*open_filename_w)(archive*, const wchar_t*, size_t) = nullptr;
    int (*next_header)(archive*, archive_entry**) = nullptr;
    int64_t (*read_data)(archive*, void*, size_t) = nullptr;
    int (*read_free)(archive*) = nullptr;
    const char* (*error_string)(archive*) = nullptr;
    const wchar_t* (*pathname_w)(archive_entry*) = nullptr;
    const char* (*pathname)(archive_entry*) = nullptr;
    unsigned short (*filetype)(archive_entry*) = nullptr;
    bool ready = false;
};

const LibArchive& Unpacker() {
    static const LibArchive* library = []() {
        auto* lib = new LibArchive();
        // beside mergeship.exe, never from anywhere else on the search path
        wchar_t exe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        const fs::path file = fs::path(exe).parent_path() / L"archive.dll";
        HMODULE module = LoadLibraryExW(file.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (module == nullptr) {
            return lib;
        }
        bool all = true;
        auto load = [&](auto& function, const char* name) {
            function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(GetProcAddress(module, name));
            all = all && (function != nullptr);
        };
        load(lib->read_new, "archive_read_new");
        load(lib->support_filter_all, "archive_read_support_filter_all");
        load(lib->support_format_all, "archive_read_support_format_all");
        load(lib->open_filename_w, "archive_read_open_filename_w");
        load(lib->next_header, "archive_read_next_header");
        load(lib->read_data, "archive_read_data");
        load(lib->read_free, "archive_read_free");
        load(lib->error_string, "archive_error_string");
        load(lib->pathname_w, "archive_entry_pathname_w");
        load(lib->pathname, "archive_entry_pathname");
        load(lib->filetype, "archive_entry_filetype");
        lib->ready = all;
        return lib;
    }();
    return *library;
}

std::string Lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return text;
}

std::string ExtensionOf(const std::string& name) {
    const size_t slash = name.find_last_of("/\\");
    const size_t dot = name.find_last_of('.');
    return ((dot == std::string::npos) || ((slash != std::string::npos) && (dot < slash))) ? ""
                                                                                          : Lower(name.substr(dot + 1));
}

bool IsMod(const std::string& name) {
    const std::string extension = ExtensionOf(name);
    return (extension == "o2r") || (extension == "otr") || (extension == "ootrs");
}

bool IsArchive(const std::string& name) {
    static const std::set<std::string> kinds = { "zip", "7z",  "rar", "tar",  "gz",  "tgz",
                                                 "xz",  "txz", "bz2", "tbz2", "lzma" };
    return kinds.contains(ExtensionOf(name));
}

// web/mods.js gameOf: the innermost folder of the package named after a game, else the GameBanana section's game
std::string GameOf(const std::string& path, const std::string& fallback) {
    static const std::set<std::string> oot = { "oot", "soh", "shipofharkinian", "ocarina", "ocarinaoftime" };
    static const std::set<std::string> mm = { "mm", "2ship", "2ship2harkinian", "2s2h", "majora", "majorasmask" };
    std::string game = fallback, folder;
    for (char c : path) {
        if ((c == '/') || (c == '\\')) {
            if (mm.contains(folder)) {
                game = "mm";
            } else if (oot.contains(folder)) {
                game = "oot";
            }
            folder.clear();
        } else if (!isspace((unsigned char)c) && (c != '\'') && (c != '_') && (c != '.') && (c != '-')) {
            folder += (char)tolower((unsigned char)c);
        }
    }
    return game;
}

// A file name every part of the game can print: the mod menus read names in the system's code page, where a character it
// lacks throws. No path separators, so nothing in a package can point outside the mods folder.
std::string SafeStem(const std::string& path) {
    std::string name = path.substr(path.find_last_of("/\\") + 1);
    name = name.substr(0, name.find_last_of('.'));
    std::string out;
    for (unsigned char c : name) {
        const bool allowed = (c >= 0x20) && (c < 0x7F) && (std::string_view("\\/:*?\"<>|").find((char)c) == std::string_view::npos);
        if (allowed) {
            out += (char)c;
        } else if (out.empty() || (out.back() != '_')) {
            out += '_';
        }
    }
    while (!out.empty() && ((out.back() == ' ') || (out.back() == '.'))) {
        out.pop_back();
    }
    while (!out.empty() && ((out.front() == ' ') || (out.front() == '.'))) {
        out.erase(out.begin());
    }
    if (out.size() > 120) {
        out.resize(120);
    }
    return out.empty() ? "mod" : out;
}

struct Found {
    std::string path; // inside the package, archives included ("pack.zip/MM/link.o2r")
    fs::path file;    // unpacked, waiting under mods/.mergeship-download
};

struct Job {
    fs::path work;
    int files = 0;
    uint64_t unpacked = 0;
    std::vector<Found> found;

    // (".part": a mod is only a mod under its own extension, so a download that breaks off never loads)
    fs::path NextFile() {
        return work / (std::to_string(++files) + ".part");
    }
};

void Collect(Job& job, const fs::path& file, const std::string& name, int depth) {
    if (IsMod(name)) {
        job.found.push_back({ name, file });
        return;
    }
    if (depth > kMaxDepth) {
        return;
    }
    const LibArchive& lib = Unpacker();
    if (!lib.ready) {
        throw std::runtime_error("archive.dll is missing beside mergeship.exe (unzip the whole MergeShip download again)");
    }
    std::unique_ptr<archive, int (*)(archive*)> reader(lib.read_new(), lib.read_free);
    auto fail = [&](const std::string& what) {
        if (depth == 0) {
            const char* text = lib.error_string(reader.get());
            throw std::runtime_error(what + (text != nullptr ? std::string(": ") + text : std::string()));
        }
    };
    lib.support_filter_all(reader.get());
    lib.support_format_all(reader.get());
    if (lib.open_filename_w(reader.get(), file.c_str(), 256 * 1024) != 0) {
        fail("it can't be unpacked");
        return;
    }
    std::vector<char> buffer(256 * 1024);
    std::vector<Found> inner;
    for (;;) {
        archive_entry* entry = nullptr;
        const int result = lib.next_header(reader.get(), &entry);
        if (result == 1) { // ARCHIVE_EOF
            break;
        }
        if (result < -20) { // worse than ARCHIVE_WARN
            fail("the archive is damaged");
            break;
        }
        std::string path;
        if (const wchar_t* wide = lib.pathname_w(entry); wide != nullptr) {
            path = ToUtf8(fs::path(wide));
        } else if (const char* narrow = lib.pathname(entry); narrow != nullptr) {
            path = narrow;
        }
        if ((lib.filetype(entry) != 0100000) || (!IsMod(path) && !IsArchive(path)) ||
            path.starts_with("__MACOSX/")) {
            continue;
        }
        SetStatus([&](InstallStatus& status) { status.message = "Unpacking " + path + "..."; });
        const fs::path target = job.NextFile();
        std::ofstream out(target, std::ios::binary);
        int64_t read = 0;
        while ((read = lib.read_data(reader.get(), buffer.data(), buffer.size())) > 0) {
            job.unpacked += (uint64_t)read;
            if (job.unpacked > kMaxUnpacked) {
                throw std::runtime_error("it unpacks to more than 16 GB");
            }
            out.write(buffer.data(), (std::streamsize)read);
            if (!out) {
                throw std::runtime_error("the disk is full");
            }
        }
        out.close();
        if (read < 0) {
            const char* text = lib.error_string(reader.get());
            throw std::runtime_error(path + " can't be unpacked" + (text != nullptr ? std::string(": ") + text : ""));
        }
        inner.push_back({ name + "/" + path, target });
    }
    reader.reset(); // (the archive is closed before the ones inside it are opened)
    for (const Found& item : inner) {
        Collect(job, item.file, item.path, depth + 1);
    }
}

nlohmann::json ReadIndex() {
    try {
        std::ifstream in(kIndex, std::ios::binary);
        if (in) {
            nlohmann::json list = nlohmann::json::parse(in);
            if (list.is_array()) {
                return list;
            }
        }
    } catch (...) {
    }
    return nlohmann::json::array();
}

void WriteIndex(const nlohmann::json& list) {
    const std::string temp = std::string(kIndex) + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary);
        out << list.dump(1, ' ', false, nlohmann::json::error_handler_t::replace);
    }
    std::error_code error;
    fs::rename(temp, kIndex, error);
}

void RunInstall(const InstallRequest& request) {
    Job job;
    job.work = fs::path(kModsDir) / ".mergeship-download";
    std::error_code error;
    fs::remove_all(job.work, error);
    fs::create_directories(job.work);
    struct Cleanup {
        fs::path work;
        ~Cleanup() {
            std::error_code error;
            fs::remove_all(work, error);
        }
    } cleanup{ job.work };

    const fs::path package = job.NextFile();
    {
        std::ofstream out(package, std::ios::binary);
        double done = 0;
        bool written = true;
        const int status = HttpGet(request.url, [&](const char* data, size_t size, uint64_t total) {
            out.write(data, (std::streamsize)size);
            written = (bool)out;
            done += (double)size;
            SetStatus([&](InstallStatus& s) {
                s.done = done;
                s.total = (total != 0) ? (double)total : request.size;
            });
            return written;
        });
        if (!written) {
            throw std::runtime_error("the disk is full");
        }
        if (status != 200) {
            throw std::runtime_error(status == 0 ? std::string("the download broke off")
                                                 : "GameBanana answered " + std::to_string(status));
        }
    }
    SetStatus([&](InstallStatus& s) {
        s.message = "Unpacking " + request.fileName + "...";
        s.done = s.total = 0;
    });
    Collect(job, package, request.fileName, 0);
    if (job.found.empty()) {
        throw std::runtime_error(request.fileName + " has no .o2r or .otr file in it");
    }

    std::lock_guard<std::mutex> guard(IndexLock());
    nlohmann::json index = ReadIndex(), kept = nlohmann::json::array();
    for (const auto& entry : index) { // (installing the same file again replaces it)
        if ((entry.value("modId", 0) == request.modId) && (entry.value("fileId", 0) == request.fileId)) {
            std::vector<std::string> old;
            for (const auto& file : entry.value("files", nlohmann::json::array())) {
                old.push_back(file.get<std::string>());
            }
            RemoveFiles(old);
        } else {
            kept.push_back(entry);
        }
    }
    std::vector<std::string> written;
    std::string names;
    for (const Found& item : job.found) {
        const std::string game = GameOf(item.path, request.game);
        const fs::path folder = fs::path(kModsDir) / game;
        fs::create_directories(folder);
        const std::string extension = ExtensionOf(item.path), stem = SafeStem(item.path);
        // the games' mod menus know a mod by its file name: one name, one file, in both folders
        auto taken = [](const std::string& name) {
            for (const char* g : { "oot", "mm" }) {
                for (const char* e : { ".o2r", ".otr", ".ootrs" }) {
                    if (fs::exists(fs::path(kModsDir) / g / (name + e))) {
                        return true;
                    }
                }
            }
            return false;
        };
        std::string name = stem;
        for (int n = 2; taken(name); n++) {
            name = stem + " (" + std::to_string(n) + ")";
        }
        const fs::path target = folder / (name + "." + extension);
        fs::rename(item.file, target);
        written.push_back(ToUtf8(target));
        names += (names.empty() ? "" : ", ") + game + "/" + name + "." + extension;
    }
    kept.push_back({ { "modId", request.modId },
                     { "fileId", request.fileId },
                     { "name", request.modName },
                     { "fileName", request.fileName },
                     { "game", request.game },
                     { "files", written } });
    WriteIndex(kept);
    SetStatus([&](InstallStatus& s) {
        s.ok = true;
        s.message = "Installed " + request.modName + ": " +
                    ((written.size() <= 4) ? names : std::to_string(written.size()) + " files");
    });
}

} // namespace

std::mutex& IndexLock() {
    return Common().index;
}

void Get(const std::string& url, std::function<void(int, std::string)> done) {
    std::thread([url, done = std::move(done)]() mutable {
        Answer answer;
        answer.done = std::move(done);
        answer.status = HttpGet(url, [&](const char* data, size_t size, uint64_t) {
            answer.data.append(data, size);
            return answer.data.size() <= (32u << 20);
        });
        Shared& shared = Common();
        std::lock_guard<std::mutex> guard(shared.lock);
        shared.answers.push_back(std::move(answer));
    }).detach();
}

void Pump() {
    std::deque<Answer> answers;
    {
        Shared& shared = Common();
        std::lock_guard<std::mutex> guard(shared.lock);
        answers.swap(shared.answers);
    }
    for (Answer& answer : answers) {
        answer.done(answer.status, std::move(answer.data));
    }
}

bool Install(const InstallRequest& request) {
    {
        Shared& shared = Common();
        std::lock_guard<std::mutex> guard(shared.lock);
        if (shared.status.busy) {
            return false;
        }
        shared.status = InstallStatus{ true, false, "Downloading " + request.fileName + "...", 0, request.size };
    }
    std::thread([request]() {
        try {
            RunInstall(request);
        } catch (const std::exception& e) {
            SetStatus([&](InstallStatus& s) {
                s.ok = false;
                s.message = std::string("Couldn't install it: ") + e.what() + ".";
            });
        }
        SetStatus([](InstallStatus& s) { s.busy = false; });
    }).detach();
    return true;
}

InstallStatus Status() {
    Shared& shared = Common();
    std::lock_guard<std::mutex> guard(shared.lock);
    return shared.status;
}

bool RemoveFiles(const std::vector<std::string>& files) {
    bool all = true;
    for (const std::string& file : files) {
        // (only what the Mod Finder put there: a hand-edited list can't reach outside the mods folder)
        if (!file.starts_with("mods/") || (file.find("..") != std::string::npos)) {
            continue;
        }
        const fs::path path = FromUtf8(file);
        std::error_code error;
        if (fs::remove(path, error) || !fs::exists(path)) {
            continue;
        }
        std::ofstream out(kRemovals, std::ios::binary | std::ios::app);
        out << file << "\n";
        all = false;
    }
    return all;
}

bool MoveOutLater(const std::string& file) {
    if (!file.starts_with("mods/") || (file.find("..") != std::string::npos)) {
        return false;
    }
    std::ofstream out(kRemovals, std::ios::binary | std::ios::app);
    out << "move " << file << "\n";
    return true;
}

std::vector<std::string> PendingRemovals() {
    std::vector<std::string> list;
    std::ifstream in(kRemovals, std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && (line.back() == '\r')) {
            line.pop_back();
        }
        if (line.starts_with("move ")) {
            line = line.substr(5);
        }
        if (!line.empty()) {
            list.push_back(line);
        }
    }
    return list;
}

} // namespace MergeShip::ModFinderPc

#endif // MERGESHIP_MODFINDER_PC_IMPL
