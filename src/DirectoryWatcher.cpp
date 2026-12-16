#include "DirectoryWatcher.h"

#include <vector>

DirectoryWatcher::~DirectoryWatcher() {
    Stop();
}

bool DirectoryWatcher::Start(HWND window, UINT message, WPARAM id, const std::wstring& path) {
    Stop();
    window_ = window;
    message_ = message;
    id_ = id;
    path_ = path;
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    directory_ = CreateFileW(path_.c_str(), FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (directory_ == INVALID_HANDLE_VALUE || !stopEvent_) {
        if (directory_ != INVALID_HANDLE_VALUE) CloseHandle(directory_);
        directory_ = INVALID_HANDLE_VALUE;
        if (stopEvent_) CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
        return false;
    }
    thread_ = std::thread(&DirectoryWatcher::Run, this);
    return true;
}

void DirectoryWatcher::Stop() {
    if (stopEvent_) SetEvent(stopEvent_);
    if (directory_ != INVALID_HANDLE_VALUE) CancelIoEx(directory_, nullptr);
    if (thread_.joinable()) thread_.join();
    if (directory_ != INVALID_HANDLE_VALUE) CloseHandle(directory_);
    if (stopEvent_) CloseHandle(stopEvent_);
    directory_ = INVALID_HANDLE_VALUE;
    stopEvent_ = nullptr;
    window_ = nullptr;
}

void DirectoryWatcher::Run() {
    std::vector<BYTE> buffer(16384);
    while (WaitForSingleObject(stopEvent_, 0) != WAIT_OBJECT_0) {
        OVERLAPPED overlapped{};
        overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!overlapped.hEvent) break;
        BOOL ok = ReadDirectoryChangesW(directory_, buffer.data(), static_cast<DWORD>(buffer.size()), TRUE,
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
            FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_ATTRIBUTES,
            nullptr, &overlapped, nullptr);
        if (!ok && GetLastError() != ERROR_IO_PENDING) {
            CloseHandle(overlapped.hEvent);
            break;
        }
        DWORD transferred = 0;
        BOOL result = GetOverlappedResult(directory_, &overlapped, &transferred, TRUE);
        DWORD error = GetLastError();
        CloseHandle(overlapped.hEvent);
        if (!result || error == ERROR_OPERATION_ABORTED || transferred == 0) break;
        if (WaitForSingleObject(stopEvent_, 0) == WAIT_OBJECT_0) break;
        PostMessageW(window_, message_, id_, 0);
    }
}

ParentRenameWatcher::~ParentRenameWatcher() {
    Stop();
}

bool ParentRenameWatcher::Start(HWND window, UINT message, WPARAM id,
    const std::wstring& parent, const std::wstring& folderName) {
    Stop();
    window_ = window;
    message_ = message;
    id_ = id;
    folderName_ = folderName;
    {
        std::lock_guard<std::mutex> guard(mutex_);
        renamedName_.clear();
    }
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    directory_ = CreateFileW(parent.c_str(), FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (directory_ == INVALID_HANDLE_VALUE || !stopEvent_) {
        if (directory_ != INVALID_HANDLE_VALUE) CloseHandle(directory_);
        directory_ = INVALID_HANDLE_VALUE;
        if (stopEvent_) CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
        return false;
    }
    thread_ = std::thread(&ParentRenameWatcher::Run, this);
    return true;
}

void ParentRenameWatcher::Stop() {
    if (stopEvent_) SetEvent(stopEvent_);
    if (directory_ != INVALID_HANDLE_VALUE) CancelIoEx(directory_, nullptr);
    if (thread_.joinable()) thread_.join();
    if (directory_ != INVALID_HANDLE_VALUE) CloseHandle(directory_);
    if (stopEvent_) CloseHandle(stopEvent_);
    directory_ = INVALID_HANDLE_VALUE;
    stopEvent_ = nullptr;
    window_ = nullptr;
}

std::wstring ParentRenameWatcher::TakeRenamedName() {
    std::lock_guard<std::mutex> guard(mutex_);
    std::wstring result = std::move(renamedName_);
    renamedName_.clear();
    return result;
}

void ParentRenameWatcher::Run() {
    std::vector<BYTE> buffer(16384);
    bool pendingOldName = false;
    while (WaitForSingleObject(stopEvent_, 0) != WAIT_OBJECT_0) {
        OVERLAPPED overlapped{};
        overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!overlapped.hEvent) break;
        BOOL ok = ReadDirectoryChangesW(directory_, buffer.data(), static_cast<DWORD>(buffer.size()), FALSE,
            FILE_NOTIFY_CHANGE_DIR_NAME, nullptr, &overlapped, nullptr);
        if (!ok && GetLastError() != ERROR_IO_PENDING) {
            CloseHandle(overlapped.hEvent);
            break;
        }
        DWORD transferred = 0;
        BOOL result = GetOverlappedResult(directory_, &overlapped, &transferred, TRUE);
        DWORD error = GetLastError();
        CloseHandle(overlapped.hEvent);
        if (!result || error == ERROR_OPERATION_ABORTED || transferred == 0) break;
        if (WaitForSingleObject(stopEvent_, 0) == WAIT_OBJECT_0) break;
        bool matched = false;
        const BYTE* pointer = buffer.data();
        for (;;) {
            const FILE_NOTIFY_INFORMATION* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(pointer);
            std::wstring name(info->FileName, info->FileNameLength / sizeof(wchar_t));
            if (info->Action == FILE_ACTION_RENAMED_OLD_NAME) {
                pendingOldName = CompareStringOrdinal(name.c_str(), -1, folderName_.c_str(), -1, TRUE) == CSTR_EQUAL;
            } else if (info->Action == FILE_ACTION_RENAMED_NEW_NAME && pendingOldName) {
                pendingOldName = false;
                {
                    std::lock_guard<std::mutex> guard(mutex_);
                    renamedName_ = name;
                }
                matched = true;
            } else {
                pendingOldName = false;
            }
            if (!info->NextEntryOffset) break;
            pointer += info->NextEntryOffset;
        }
        if (matched) PostMessageW(window_, message_, id_, 0);
    }
}
