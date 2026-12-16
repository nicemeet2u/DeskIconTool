#pragma once

#include <windows.h>

#include <mutex>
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

class ParentRenameWatcher {
public:
    ParentRenameWatcher() = default;
    ~ParentRenameWatcher();

    ParentRenameWatcher(const ParentRenameWatcher&) = delete;
    ParentRenameWatcher& operator=(const ParentRenameWatcher&) = delete;

    bool Start(HWND window, UINT message, WPARAM id, const std::wstring& parent, const std::wstring& folderName);
    void Stop();
    std::wstring TakeRenamedName();

private:
    void Run();

    HWND window_ = nullptr;
    UINT message_ = 0;
    WPARAM id_ = 0;
    std::wstring folderName_;
    HANDLE directory_ = INVALID_HANDLE_VALUE;
    HANDLE stopEvent_ = nullptr;
    std::thread thread_;
    std::mutex mutex_;
    std::wstring renamedName_;
};
