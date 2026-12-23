#pragma once

#include <string>

namespace MergeShipHost {

// mergeship.exe --prepare --oot=<ROM> --mm=<ROM>: builds the archives a first run would ask for (oot.o2r or oot-mq.o2r,
// and mm.o2r) into the current directory with the two games' own extractors, without a window or a question.
struct PrepareRequest {
    bool wanted = false;
    std::wstring ootRom;
    std::wstring mmRom;
};

// Reads the command line. Relative ROM paths are made absolute, so call it before changing the current directory.
PrepareRequest ParsePrepare();

// Returns the process's exit code: 0 when the archives are there. Prints "progress <0-1> <text>" lines, and for a ROM
// that can't be used "wrong-input <oot|mm> <reason>"; any other failure's reason is the last line printed.
int RunPrepare(const PrepareRequest& request);

} // namespace MergeShipHost
