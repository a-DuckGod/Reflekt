#include "CrashHandler.h"

#include <cstdio>
#include <cstring>

#include <windows.h>
#include <dbghelp.h>

namespace studio {

namespace {

// Last-chance handler: print a symbolised stack to stderr (shows up in the
// self-test log and when launched from a console).
LONG WINAPI crashFilter(EXCEPTION_POINTERS* ep) {
    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
    SymInitialize(proc, nullptr, TRUE);
    fprintf(stderr, "CRASH: exception 0x%08lX at %p\n", ep->ExceptionRecord->ExceptionCode, ep->ExceptionRecord->ExceptionAddress);
    CONTEXT ctx = *ep->ContextRecord;
    STACKFRAME64 frame{};
    frame.AddrPC.Offset = ctx.Rip; frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Offset = ctx.Rbp; frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Offset = ctx.Rsp; frame.AddrStack.Mode = AddrModeFlat;
    for (int i = 0; i < 40 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, GetCurrentThread(), &frame, &ctx, nullptr,
                                           SymFunctionTableAccess64, SymGetModuleBase64, nullptr); ++i) {
        char buf[sizeof(SYMBOL_INFO) + 512]{};
        auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 511;
        DWORD64 disp = 0;
        IMAGEHLP_LINE64 line{sizeof(line)};
        DWORD ldisp = 0;
        char mod[MAX_PATH] = "?";
        if (DWORD64 base = SymGetModuleBase64(proc, frame.AddrPC.Offset)) GetModuleFileNameA(HMODULE(base), mod, MAX_PATH);
        const bool hasSym = SymFromAddr(proc, frame.AddrPC.Offset, &disp, sym);
        const bool hasLine = SymGetLineFromAddr64(proc, frame.AddrPC.Offset, &ldisp, &line);
        const char* slash = strrchr(mod, '\\');
        fprintf(stderr, "  #%02d %s!%s %s:%lu\n", i, slash ? slash + 1 : mod,
                hasSym ? sym->Name : "?", hasLine ? line.FileName : "", hasLine ? line.LineNumber : 0);
    }
    fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace

void installCrashHandler() { SetUnhandledExceptionFilter(crashFilter); }

}  // namespace studio
