#if defined(_WIN32) && defined(_DEBUG)

#include <Windows.h>
#include <DbgHelp.h>
#include <crtdbg.h>
#include <algorithm>
#include <csignal>
#include <string>

#include <ship/Context.h>
#include <spdlog/spdlog.h>

#include "soh/ShipInit.hpp"

#pragma comment(lib, "Dbghelp.lib")

// The Debug runtime's error boxes and aborts bypass the crash handler, so their message and stack go to the log too.
static constexpr USHORT MAX_FRAMES = 48;
static constexpr ULONG SKIPPED_FRAMES = 2;

static thread_local bool sLogging = false;
static void LogStack() {
    const HANDLE process = GetCurrentProcess();
    static bool sSymbolsReady = false;
    if (!sSymbolsReady) {
        SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
        sSymbolsReady = SymInitialize(process, nullptr, TRUE) || (GetLastError() == ERROR_INVALID_PARAMETER);
    }
    void* frames[MAX_FRAMES];
    const USHORT count = CaptureStackBackTrace(SKIPPED_FRAMES, MAX_FRAMES, frames, nullptr);
    alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + MAX_SYM_NAME];
    SYMBOL_INFO* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
    for (USHORT i = 0; i < count; i++) {
        const DWORD64 address = reinterpret_cast<DWORD64>(frames[i]);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = MAX_SYM_NAME;
        DWORD64 displacement = 0;
        const char* name = SymFromAddr(process, address, &displacement, symbol) ? symbol->Name : "<no symbol>";
        IMAGEHLP_LINE64 line = {};
        line.SizeOfStruct = sizeof(line);
        DWORD lineDisplacement = 0;
        if (SymGetLineFromAddr64(process, address, &lineDisplacement, &line)) {
            SPDLOG_CRITICAL("    {} in {}:{}", name, line.FileName, line.LineNumber);
        } else {
            SPDLOG_CRITICAL("    {} [0x{:X}]", name, address);
        }
    }
}

static void LogError(const char* kind, const std::string& message) {
    if (sLogging) {
        return;
    }
    sLogging = true;
    SPDLOG_CRITICAL("Debug runtime {}: {}", kind, message);
    LogStack();
    Ship::Context::GetRawInstance()->GetLogger()->flush();
    sLogging = false;
}

[[nodiscard]] static const char* ReportKind(int reportType) {
    switch (reportType) {
        case _CRT_ASSERT:
            return "assertion";
        case _CRT_ERROR:
            return "error";
        default:
            return nullptr;
    }
}

static int __cdecl LogReport(int reportType, char* message, int* returnValue) {
    if (const char* kind = ReportKind(reportType)) {
        LogError(kind, (message != nullptr) ? message : "");
    }
    return FALSE;
}

static int __cdecl LogWideReport(int reportType, wchar_t* message, int* returnValue) {
    const char* kind = ReportKind(reportType);
    if ((kind == nullptr) || (message == nullptr)) {
        return FALSE;
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, message, -1, nullptr, 0, nullptr, nullptr);
    std::string text(static_cast<size_t>((std::max)(size, 1)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, message, -1, text.data(), size, nullptr, nullptr);
    text.resize(text.find('\0'));
    LogError(kind, text);
    return FALSE;
}

static void __cdecl LogAbort(int) {
    LogError("abort", "abort() was called, after an assert() box or an uncaught exception");
}

static void InstallDebugErrorLog() {
    static bool sInstalled = false;
    if (sInstalled) {
        return;
    }
    sInstalled = true;
    _CrtSetReportHook2(_CRT_RPTHOOK_INSTALL, LogReport);
    _CrtSetReportHookW2(_CRT_RPTHOOK_INSTALL, LogWideReport);
    signal(SIGABRT, LogAbort);
}

static RegisterShipInitFunc initFunc(InstallDebugErrorLog);

#endif
