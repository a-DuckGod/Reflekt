// The PiPL resource After Effects reads to find the plug-in's entry point. Compiled with
// the SDK's PiPLtool by plugin/ae/CMakeLists.txt.
#include "AEConfig.h"

#ifndef AE_OS_WIN
    #include "AE_General.r"
#endif

resource 'PiPL' (16000) {
    {
        Kind {
            AEGP
        },
        Name {
            "Reflekt"
        },
        Category {
            "General Plugin"
        },
        Version {
            65536
        },
#ifdef AE_OS_WIN
    #if defined(AE_PROC_INTELx64)
        CodeWin64X86 {"EntryPointFunc"},
    #elif defined(AE_PROC_ARM64)
        CodeWinARM64 {"EntryPointFunc"},
    #endif
#endif
    }
};
