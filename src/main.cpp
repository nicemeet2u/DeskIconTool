#include "DesktopGrid.h"

#include <ole2.h>

#include <string>

namespace {

void EnableDpiAwareness() {
    using SetContext = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        auto setContext = reinterpret_cast<SetContext>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (setContext && setContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) return;
    }
    SetProcessDPIAware();
}

int RunApplication(bool delayedStartup) {
    DesktopGrid app;
    if (!app.Initialize(delayedStartup)) return 1;
    return app.Run();
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int) {
    UNREFERENCED_PARAMETER(instance);
    EnableDpiAwareness();

    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\DeskIconTool.SingleInstance");
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (mutex) CloseHandle(mutex);
        return 0;
    }

    if (FAILED(OleInitialize(nullptr))) {
        CloseHandle(mutex);
        return 1;
    }

    std::wstring arguments = commandLine ? commandLine : L"";
    bool delayedStartup = arguments.find(L"--startup") != std::wstring::npos;
    int result = RunApplication(delayedStartup);

    OleUninitialize();
    CloseHandle(mutex);
    return result;
}
