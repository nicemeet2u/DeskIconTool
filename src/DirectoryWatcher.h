#pragma once

#include <windows.h>

#include <string>
#include <thread>

class DirectoryWatcher {
public:
    DirectoryWatcher() = default;
    ~DirectoryWatcher();

    DirectoryWatcher(const DirectoryWatcher&) = delete;
    DirectoryWatcher& operator=(const DirectoryWatcher&) = delete;

    bool Start(HWND window, UINT message, WPARAM id, const std::wstring& path);
    void Stop();

private:
    void Run();

    HWND window_ = nullptr;
    UINT message_ = 0;
    WPARAM id_ = 0;
    std::wstring path_;
    HANDLE directory_ = INVALID_HANDLE_VALUE;
    HANDLE stopEvent_ = nullptr;
    std::thread thread_;
};
