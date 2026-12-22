#include "DesktopGrid.h"
#include "resource.h"

#include <commdlg.h>
#include <commctrl.h>
#include <commoncontrols.h>
#include <gdiplus.h>
#include <oleidl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>

#include <windowsx.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <fstream>
#include <functional>
#include <iterator>
#include <random>

namespace {

constexpr UINT WM_DIR_CHANGED = WM_APP + 1;
constexpr UINT WM_TRAY_CALLBACK = WM_APP + 2;
constexpr UINT WM_BEGIN_FILE_DRAG = WM_APP + 3;
constexpr UINT WM_CLEAR_SELECTION = WM_APP + 4;
constexpr UINT WM_CANCEL_DRAW = WM_APP + 5;
constexpr UINT WM_FINISH_RENAME = WM_APP + 6;
constexpr UINT WM_ROOT_RENAMED = WM_APP + 7;
constexpr UINT WM_F2_RENAME = WM_APP + 8;
constexpr UINT WM_TOGGLE_HIDE = WM_APP + 9;
constexpr UINT WM_FILE_KEY = WM_APP + 10;
constexpr UINT WM_THUMBNAIL_READY = WM_APP + 11;
constexpr UINT_PTR TIMER_STARTUP = 1;
constexpr UINT_PTR TIMER_REFRESH = 2;
constexpr UINT_PTR TIMER_ROOT_RENAME = 3;
constexpr UINT_PTR TIMER_WALLPAPER = 4;
constexpr UINT_PTR TIMER_THUMBNAIL = 5;
constexpr UINT ROOT_RENAME_TIMEOUT_MS = 120000;
constexpr int IDC_BORDER_START_COLOR = 1002;
constexpr int IDC_BORDER_END_COLOR = 1004;
constexpr int IDC_BACKGROUND_TRANSPARENCY = 1006;
constexpr int IDC_HELP_SEARCH = 1010;
constexpr int IDC_HELP_CONTENT = 1011;
constexpr int IDC_HELP_STATUS = 1012;
constexpr int IDC_STARTUP_DELAY_EDIT = 1020;
constexpr int IDC_WALLPAPER_INTERVAL_EDIT = 1030;

enum Command {
    CMD_NEW_TOP = 0x2000,
    CMD_DRAW_CELL,
    CMD_NEW_CHILD,
    CMD_OPEN_FOLDER,
    CMD_TOGGLE_COLLAPSE,
    CMD_TOGGLE_LOCK,
    CMD_RENAME,
    CMD_DELETE,
    CMD_BORDER_COLOR,
    CMD_OPEN_FILE,
    CMD_COPY_PATH,
    CMD_SHOW_IN_FOLDER,
    CMD_SHOW_HIDE,
    CMD_HIDE_CELL,
    CMD_HIDE_OTHER_CELLS,
    CMD_SHOW_HIDDEN,
    CMD_OPEN_ROOT,
    CMD_CHANGE_ROOT,
    CMD_RENAME_ROOT,
    CMD_STARTUP,
    CMD_VIEW_LARGE,
    CMD_VIEW_MEDIUM,
    CMD_VIEW_SMALL,
    CMD_VIEW_LIST,
    CMD_VIEW_DETAILS,
    CMD_SORT_NAME,
    CMD_SORT_DATE,
    CMD_SORT_TYPE,
    CMD_SORT_SIZE,
    CMD_SORT_ASCENDING,
    CMD_SORT_DESCENDING,
    CMD_REFRESH,
    CMD_PASTE,
    CMD_NEW_FOLDER,
    CMD_NEW_TEXT,
    CMD_PROPERTIES,
    CMD_STARTUP_DELAY,
    CMD_CONFIG_FILE,
    CMD_HELP,
    CMD_EXIT,
    CMD_WALLPAPER_SET,
    CMD_WALLPAPER_SEQ,
    CMD_WALLPAPER_RANDOM,
    CMD_WALLPAPER_FIXED,
    CMD_WALLPAPER_INTERVAL,
    CMD_WALLPAPER_PREV,
    CMD_WALLPAPER_NEXT,
    CMD_WALLPAPER_REFRESH,
    CMD_WALLPAPER_CANCEL,
    CMD_ALLOW_MULTI_WALLPAPERS,
    CMD_TOGGLE_IMAGE_PREVIEW
};

const wchar_t* g_colorDialogTitle = nullptr;
bool g_helpDialogOpen = false;

UINT_PTR CALLBACK ColorDialogHook(HWND window, UINT message, WPARAM, LPARAM) {
    if (message == WM_INITDIALOG && g_colorDialogTitle) SetWindowTextW(window, g_colorDialogTitle);
    return 0;
}

std::wstring LowerCopy(std::wstring text) {
    if (!text.empty()) CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
    return text;
}

std::wstring TrimTrailingSlashes(std::wstring path) {
    while (path.size() > 3 && (path.back() == L'\\' || path.back() == L'/')) path.pop_back();
    std::replace(path.begin(), path.end(), L'/', L'\\');
    return path;
}

bool IsSameOrChild(const std::wstring& path, const std::wstring& parent) {
    std::wstring child = LowerCopy(TrimTrailingSlashes(path));
    std::wstring prefix = LowerCopy(TrimTrailingSlashes(parent));
    if (child == prefix) return true;
    if (child.size() <= prefix.size()) return false;
    return child.compare(0, prefix.size(), prefix) == 0 && child[prefix.size()] == L'\\';
}

bool PathExists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool PathIsDirectory(const std::wstring& path) {
    DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool IsWallpaperImage(const std::wstring& path) {
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring extension = LowerCopy(path.substr(dot + 1));
    static const wchar_t* extensions[] = { L"jpg", L"jpeg", L"jfif", L"png", L"bmp", L"gif", L"tif", L"tiff", L"webp" };
    for (const wchar_t* item : extensions) {
        if (extension == item) return true;
    }
    return false;
}

void CollectDirectoryImages(const std::wstring& folder, std::set<std::wstring>& visitedDirs,
    std::set<std::wstring>& seenFiles, std::vector<std::wstring>& images) {
    std::vector<std::wstring> pending{ folder };
    while (!pending.empty()) {
        std::wstring current = TrimTrailingSlashes(pending.back());
        pending.pop_back();
        DWORD attributes = GetFileAttributesW(current.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
        if (!visitedDirs.insert(LowerCopy(current)).second) continue;
        WIN32_FIND_DATAW data{};
        std::wstring pattern = current + L"\\*";
        HANDLE find = FindFirstFileExW(pattern.c_str(), FindExInfoStandard, &data, FindExSearchNameMatch,
            nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (find == INVALID_HANDLE_VALUE) continue;
        do {
            std::wstring name = data.cFileName;
            if (name == L"." || name == L"..") continue;
            std::wstring path = current + L"\\" + name;
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if ((data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) pending.push_back(path);
            } else if (IsWallpaperImage(name) && seenFiles.insert(LowerCopy(path)).second) {
                images.push_back(path);
            }
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
}

std::mt19937& WallpaperRandom() {
    static std::mt19937 generator(std::random_device{}());
    return generator;
}

std::wstring FileName(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? path : path.substr(pos + 1);
}

std::wstring ErrorText(DWORD error) {
    LPWSTR buffer = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, error, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::wstring result = buffer ? buffer : L"未知错误";
    LocalFree(buffer);
    return result;
}

std::wstring UniqueDestination(const std::wstring& source, const std::wstring& folder) {
    std::wstring name = FileName(source);
    std::wstring extension;
    std::wstring base = name;
    if (!PathIsDirectory(source)) {
        size_t dot = name.find_last_of(L'.');
        if (dot != std::wstring::npos && dot != 0) {
            base = name.substr(0, dot);
            extension = name.substr(dot);
        }
    }
    std::wstring candidate = folder + L"\\" + name;
    for (int index = 2; PathExists(candidate) && index < 10000; ++index) {
        candidate = folder + L"\\" + base + L" (" + std::to_wstring(index) + L")" + extension;
    }
    return candidate;
}

DWORD MovePath(const std::wstring& source, const std::wstring& destination) {
    if (PathIsDirectory(source)) {
        if (MoveFileExW(source.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH)) return 0;
        DWORD error = GetLastError();
        if (error != ERROR_NOT_SAME_DEVICE) return error;
        std::wstring from = source;
        from.push_back(L'\0');
        from.push_back(L'\0');
        std::wstring to = destination;
        to.push_back(L'\0');
        to.push_back(L'\0');
        SHFILEOPSTRUCTW operation{};
        operation.wFunc = FO_MOVE;
        operation.pFrom = from.c_str();
        operation.pTo = to.c_str();
        operation.fFlags = FOF_SILENT | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_NOCONFIRMMKDIR;
        int result = SHFileOperationW(&operation);
        if (result == 0 && !operation.fAnyOperationsAborted) return 0;
        return result != 0 ? static_cast<DWORD>(result) : ERROR_OPERATION_ABORTED;
    }
    if (MoveFileExW(source.c_str(), destination.c_str(), MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH)) return 0;
    return GetLastError();
}

std::vector<std::wstring> GetPathsFromDataObject(IDataObject* dataObject) {
    std::vector<std::wstring> paths;
    if (!dataObject) return paths;
    FORMATETC format{ CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM medium{};
    if (FAILED(dataObject->GetData(&format, &medium))) return paths;
    if (medium.tymed & TYMED_HGLOBAL) {
        HDROP drop = static_cast<HDROP>(GlobalLock(medium.hGlobal));
        if (drop) {
            UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
            wchar_t buffer[MAX_PATH * 2]{};
            for (UINT index = 0; index < count; ++index) {
                if (DragQueryFileW(drop, index, buffer, static_cast<UINT>(std::size(buffer)))) {
                    paths.emplace_back(buffer);
                }
            }
            GlobalUnlock(medium.hGlobal);
        }
    }
    ReleaseStgMedium(&medium);
    return paths;
}

void AddRoundRect(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& rect, float radius) {    float diameter = radius * 2;
    path.AddArc(rect.X, rect.Y, diameter, diameter, 180, 90);
    path.AddArc(rect.GetRight() - diameter, rect.Y, diameter, diameter, 270, 90);
    path.AddArc(rect.GetRight() - diameter, rect.GetBottom() - diameter, diameter, diameter, 0, 90);
    path.AddArc(rect.X, rect.GetBottom() - diameter, diameter, diameter, 90, 90);
    path.CloseFigure();
}

struct GridLayout {
    int itemWidth;
    int itemHeight;
    int iconSize;
    int iconTop;
    int textTop;
    int textHeight;
};

GridLayout GridLayoutFor(CellViewMode mode) {
    switch (mode) {
    case CellViewMode::LargeIcon: return { 104, 104, 64, 4, 70, 28 };
    case CellViewMode::MediumIcon: return { 88, 86, 48, 2, 53, 28 };
    case CellViewMode::SmallIcon:
    default: return { 76, 70, 32, 0, 35, 28 };
    }
}

int TextPixelWidth(const std::wstring& text, int pixelHeight) {
    static HDC dc = GetDC(nullptr);
    static HFONT font = nullptr;
    static int cachedHeight = 0;
    if (!dc) dc = GetDC(nullptr);
    if (!dc) return 0;
    if (!font || cachedHeight != pixelHeight) {
        if (font) DeleteObject(font);
        font = CreateFontW(-pixelHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        cachedHeight = pixelHeight;
    }
    HGDIOBJ oldFont = SelectObject(dc, font);
    SIZE size{};
    GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
    SelectObject(dc, oldFont);
    return size.cx;
}

int FileIconSize(CellViewMode mode) {
    switch (mode) {
    case CellViewMode::LargeIcon: return 64;
    case CellViewMode::MediumIcon: return 48;
    case CellViewMode::List:
    case CellViewMode::Details: return 16;
    case CellViewMode::SmallIcon:
    default: return 32;
    }
}

std::wstring IconCacheKey(const std::wstring& path, int size) {
    DWORD attributes = GetFileAttributesW(path.c_str());
    bool directory = attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    std::wstring key;
    if (directory) {
        key = path;
    } else {
        std::wstring name = FileName(path);
        size_t dot = name.find_last_of(L'.');
        std::wstring extension = dot == std::wstring::npos || dot == 0 ? std::wstring{} : LowerCopy(name.substr(dot + 1));
        static const std::set<std::wstring> perFileExtensions = {
            L"exe", L"lnk", L"ico", L"cur", L"ani", L"scr", L"cpl", L"msi", L"url", L"website", L"library-ms", L"appref-ms"
        };
        key = extension.empty() || perFileExtensions.count(extension) ? path : L"." + extension;
    }
    return key + L"|" + std::to_wstring(size);
}

struct DetailsColumns {
    int nameLeft;
    int nameWidth;
    int sizeLeft;
    int sizeWidth;
    int dateLeft;
    int dateWidth;
};

DetailsColumns DetailsLayout(const RECT& area) {
    int width = static_cast<int>(area.right - area.left);
    int sizeWidth = width >= 220 ? 72 : 0;
    int dateWidth = width >= 360 ? 124 : 0;
    int nameWidth = width - sizeWidth - dateWidth;
    if (nameWidth < 90) {
        sizeWidth = 0;
        dateWidth = 0;
        nameWidth = width;
    }
    DetailsColumns columns{};
    columns.nameLeft = static_cast<int>(area.left) + 26;
    columns.nameWidth = (std::max)(40, nameWidth - 30);
    columns.sizeLeft = static_cast<int>(area.right) - dateWidth - sizeWidth;
    columns.sizeWidth = sizeWidth;
    columns.dateLeft = static_cast<int>(area.right) - dateWidth;
    columns.dateWidth = dateWidth;
    return columns;
}

std::wstring FormatFileSize(ULONGLONG bytes) {
    wchar_t buffer[64]{};
    if (bytes < 1024) {
        swprintf_s(buffer, L"%I64u 字节", bytes);
        return buffer;
    }
    double value = static_cast<double>(bytes);
    const wchar_t* units[] = { L"KB", L"MB", L"GB", L"TB" };
    int unit = -1;
    do {
        value /= 1024.0;
        ++unit;
    } while (value >= 1024.0 && unit < 3);
    swprintf_s(buffer, L"%.1f %s", value, units[unit]);
    return buffer;
}

std::wstring FormatFileDate(const FILETIME& fileTime) {
    FILETIME local{};
    SYSTEMTIME time{};
    if (!FileTimeToLocalFileTime(&fileTime, &local) || !FileTimeToSystemTime(&local, &time)) return {};
    wchar_t buffer[32]{};
    swprintf_s(buffer, L"%04u-%02u-%02u %02u:%02u", time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute);
    return buffer;
}

Gdiplus::Bitmap* LoadShellIcon(const std::wstring& path, int size) {
    HICON icon = nullptr;
    if (size <= 16 || size == 32) {
        SHFILEINFOW info{};
        UINT flags = SHGFI_ICON | (size <= 16 ? SHGFI_SMALLICON : SHGFI_LARGEICON);
        if (SHGetFileInfoW(path.c_str(), 0, &info, sizeof(info), flags)) icon = info.hIcon;
    } else {
        SHFILEINFOW info{};
        if (SHGetFileInfoW(path.c_str(), 0, &info, sizeof(info), SHGFI_SYSICONINDEX | SHGFI_LARGEICON)) {
            IImageList* list = nullptr;
            int shil = size <= 48 ? SHIL_EXTRALARGE : SHIL_JUMBO;
            if (SUCCEEDED(SHGetImageList(shil, IID_IImageList, reinterpret_cast<void**>(&list))) && list) {
                list->GetIcon(info.iIcon, ILD_TRANSPARENT, &icon);
                list->Release();
            }
        }
    }
    if (!icon) return nullptr;
    Gdiplus::Bitmap* source = Gdiplus::Bitmap::FromHICON(icon);
    DestroyIcon(icon);
    if (!source) return nullptr;
    int width = static_cast<int>(source->GetWidth());
    int height = static_cast<int>(source->GetHeight());
    if (width == size && height == size) return source;
    Gdiplus::Bitmap* scaled = new Gdiplus::Bitmap(size, size, PixelFormat32bppPARGB);
    {
        Gdiplus::Graphics graphics(scaled);
        graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
        graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        graphics.DrawImage(source, Gdiplus::Rect(0, 0, size, size));
    }
    delete source;
    return scaled;
}

std::wstring ThumbnailCacheKey(const std::wstring& path, ULONGLONG version, int size) {
    return path + L"|" + std::to_wstring(version) + L"|" + std::to_wstring(size);
}

bool LoadThumbnailPixels(const std::wstring& path, int size, std::vector<BYTE>& pixels, int& width, int& height) {
    IShellItemImageFactory* factory = nullptr;
    HRESULT hr = SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&factory));
    if (FAILED(hr) || !factory) return false;
    SIZE requested{ size, size };
    HBITMAP bitmap = nullptr;
    hr = factory->GetImage(requested, SIIGBF_THUMBNAILONLY | SIIGBF_RESIZETOFIT, &bitmap);
    factory->Release();
    if (FAILED(hr) || !bitmap) return false;
    BITMAP info{};
    if (!GetObjectW(bitmap, sizeof(info), &info) || info.bmWidth <= 0 || info.bmHeight <= 0) {
        DeleteObject(bitmap);
        return false;
    }
    width = info.bmWidth;
    height = info.bmHeight;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    pixels.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
    HDC dc = GetDC(nullptr);
    int lines = dc ? GetDIBits(dc, bitmap, 0, static_cast<UINT>(height), pixels.data(), &bmi, DIB_RGB_COLORS) : 0;
    if (dc) ReleaseDC(nullptr, dc);
    DeleteObject(bitmap);
    if (lines == 0) {
        pixels.clear();
        return false;
    }
    bool hasAlpha = false;
    for (size_t index = 3; index < pixels.size(); index += 4) {
        if (pixels[index] != 0) {
            hasAlpha = true;
            break;
        }
    }
    if (!hasAlpha) {
        for (size_t index = 3; index < pixels.size(); index += 4) pixels[index] = 255;
    }
    return true;
}

} // namespace

class DropTarget final : public IDropTarget {
public:
    explicit DropTarget(DesktopGrid& app) : app_(app) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        if (iid == IID_IUnknown || iid == IID_IDropTarget) {
            *object = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override { return --refs_; }

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* dataObject, DWORD keyState, POINTL point, DWORD* effect) override {
        auto paths = GetPathsFromDataObject(dataObject);
        GridCell* cell = app_.TargetCellAtPoint({ point.x, point.y });
        std::wstring id = cell && app_.CanDrop(paths, cell->id) ? cell->id : std::wstring{};
        app_.SetDropCell(id);
        *effect = id.empty() ? DROPEFFECT_NONE : DROPEFFECT_MOVE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragOver(DWORD keyState, POINTL point, DWORD* effect) override {
        GridCell* cell = app_.TargetCellAtPoint({ point.x, point.y });
        std::wstring id = cell && PathIsDirectory(cell->folder) ? cell->id : std::wstring{};
        app_.SetDropCell(id);
        *effect = id.empty() ? DROPEFFECT_NONE : DROPEFFECT_MOVE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragLeave() override {
        app_.SetDropCell({});
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Drop(IDataObject* dataObject, DWORD keyState, POINTL point, DWORD* effect) override {
        auto paths = GetPathsFromDataObject(dataObject);
        GridCell* cell = app_.TargetCellAtPoint({ point.x, point.y });
        *effect = DROPEFFECT_NONE;
        if (cell && app_.CanDrop(paths, cell->id)) {
            app_.DropPaths(paths, cell->id);
            *effect = DROPEFFECT_MOVE;
        }
        app_.SetDropCell({});
        return S_OK;
    }

private:
    DesktopGrid& app_;
    ULONG refs_ = 1;
};

namespace {

class FileDropSource final : public IDropSource {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        if (iid == IID_IUnknown || iid == IID_IDropSource) {
            *object = static_cast<IDropSource*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override { return --refs_; }

    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escapePressed, DWORD keyState) override {
        if (escapePressed || (keyState & MK_RBUTTON)) return DRAGDROP_S_CANCEL;
        if (!(keyState & MK_LBUTTON)) return DRAGDROP_S_DROP;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override {
        return DRAGDROP_S_USEDEFAULTCURSORS;
    }

private:
    ULONG refs_ = 1;
};

struct BorderDialogContext {
    COLORREF startColor = RGB(255, 200, 222);
    COLORREF endColor = RGB(246, 162, 198);
    int backgroundTransparency = 90;
    bool confirmed = false;
};

std::wstring BorderColorLabel(COLORREF color) {
    wchar_t buffer[8];
    swprintf_s(buffer, L"#%02X%02X%02X", GetRValue(color), GetGValue(color), GetBValue(color));
    return buffer;
}

BOOL CALLBACK ApplyDialogFont(HWND child, LPARAM font) {
    SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(font), TRUE);
    return TRUE;
}

LRESULT CALLBACK BorderDialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* context = reinterpret_cast<BorderDialogContext*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        context = reinterpret_cast<BorderDialogContext*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(context));
    }
    if (!context) return DefWindowProcW(window, message, wParam, lParam);
    switch (message) {
    case WM_COMMAND: {
        UINT id = LOWORD(wParam);
        if (id == IDOK) {
            wchar_t transparencyText[16]{};
            GetWindowTextW(GetDlgItem(window, IDC_BACKGROUND_TRANSPARENCY), transparencyText, 16);
            int transparency = _wtoi(transparencyText);
            if (transparency < 0) transparency = 0;
            if (transparency > 100) transparency = 100;
            context->backgroundTransparency = transparency;
            context->confirmed = true;
            DestroyWindow(window);
            return 0;
        }
        if (id == IDCANCEL) {
            DestroyWindow(window);
            return 0;
        }
        if (id == IDC_BORDER_START_COLOR || id == IDC_BORDER_END_COLOR) {
            bool start = id == IDC_BORDER_START_COLOR;
            static COLORREF customColors[16] = {};
            customColors[0] = context->startColor;
            customColors[1] = context->endColor;
            CHOOSECOLORW dialog{};
            dialog.lStructSize = sizeof(dialog);
            dialog.hwndOwner = window;
            dialog.lpCustColors = customColors;
            dialog.Flags = CC_FULLOPEN | CC_RGBINIT | CC_ENABLEHOOK;
            dialog.lpfnHook = &ColorDialogHook;
            dialog.rgbResult = start ? context->startColor : context->endColor;
            g_colorDialogTitle = start ? L"选择渐变起始颜色" : L"选择渐变结束颜色";
            if (ChooseColorW(&dialog)) {
                if (start) context->startColor = dialog.rgbResult;
                else context->endColor = dialog.rgbResult;
                SetWindowTextW(GetDlgItem(window, id), BorderColorLabel(dialog.rgbResult).c_str());
                RedrawWindow(GetDlgItem(window, id), nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
            }
            g_colorDialogTitle = nullptr;
            return 0;
        }
        break;
    }
    case WM_DRAWITEM: {
        auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        if (item && item->CtlType == ODT_BUTTON &&
            (item->CtlID == IDC_BORDER_START_COLOR || item->CtlID == IDC_BORDER_END_COLOR)) {
            bool start = item->CtlID == IDC_BORDER_START_COLOR;
            UINT state = DFCS_BUTTONPUSH;
            if (item->itemState & ODS_SELECTED) state |= DFCS_PUSHED;
            if (item->itemState & ODS_DISABLED) state |= DFCS_INACTIVE;
            RECT rc = item->rcItem;
            DrawFrameControl(item->hDC, &rc, DFC_BUTTON, state);
            RECT content = rc;
            InflateRect(&content, -6, -3);
            int swatchSize = 16;
            int swatchTop = content.top + ((content.bottom - content.top) - swatchSize) / 2;
            RECT swatch{ content.left, swatchTop, content.left + swatchSize, swatchTop + swatchSize };
            HBRUSH fill = CreateSolidBrush(start ? context->startColor : context->endColor);
            FillRect(item->hDC, &swatch, fill);
            DeleteObject(fill);
            RECT box = swatch;
            InflateRect(&box, 1, 1);
            FrameRect(item->hDC, &box, GetSysColorBrush(COLOR_BTNSHADOW));
            wchar_t code[8]{};
            GetWindowTextW(item->hwndItem, code, 8);
            RECT text = content;
            text.left = swatch.right + 8;
            HFONT font = reinterpret_cast<HFONT>(SendMessageW(item->hwndItem, WM_GETFONT, 0, 0));
            HGDIOBJ oldFont = font ? SelectObject(item->hDC, font) : nullptr;
            SetBkMode(item->hDC, TRANSPARENT);
            SetTextColor(item->hDC, (item->itemState & ODS_DISABLED) ? GetSysColor(COLOR_GRAYTEXT) : GetSysColor(COLOR_BTNTEXT));
            DrawTextW(item->hDC, code, -1, &text, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
            if (oldFont) SelectObject(item->hDC, oldFont);
            return TRUE;
        }
        break;
    }
    case WM_KEYDOWN:
        if (wParam == VK_RETURN) {
            SendMessageW(window, WM_COMMAND, IDOK, 0);
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            SendMessageW(window, WM_COMMAND, IDCANCEL, 0);
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(window);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

struct HelpEntry {
    std::wstring category;
    std::wstring title;
    std::wstring body;
};

std::wstring HelpFilePath() {
    wchar_t path[MAX_PATH * 2]{};
    DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH * 2);
    std::wstring full(path, length);
    size_t slash = full.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return L"help.txt";
    return full.substr(0, slash + 1) + L"help.txt";
}

bool ReadHelpFile(const std::wstring& path, std::wstring& text) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return false;
    std::string bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF &&
        static_cast<unsigned char>(bytes[1]) == 0xFE) {
        size_t count = (bytes.size() - 2) / sizeof(wchar_t);
        text.resize(count);
        if (count > 0) memcpy(text.data(), bytes.data() + 2, count * sizeof(wchar_t));
        return true;
    }
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB && static_cast<unsigned char>(bytes[2]) == 0xBF) {
        bytes.erase(0, 3);
    }
    int size = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    if (size <= 0) {
        text.clear();
        return true;
    }
    text.resize(static_cast<size_t>(size));
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), text.data(), size);
    return true;
}

std::vector<HelpEntry> ParseHelpEntries(const std::wstring& text) {
    std::vector<HelpEntry> entries;
    std::wstring category = L"帮助";
    HelpEntry current;
    bool hasCurrent = false;
    auto flush = [&]() {
        if (hasCurrent) {
            entries.push_back(current);
            hasCurrent = false;
        }
    };
    size_t position = 0;
    while (position <= text.size()) {
        size_t end = text.find(L'\n', position);
        if (end == std::wstring::npos) end = text.size();
        std::wstring line = text.substr(position, end - position);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        size_t first = line.find_first_not_of(L" \t");
        size_t last = line.find_last_not_of(L" \t");
        std::wstring trimmed = first == std::wstring::npos ? L"" : line.substr(first, last - first + 1);
        if (trimmed.rfind(L"## ", 0) == 0) {
            flush();
            current = HelpEntry{ category, trimmed.substr(3), L"" };
            hasCurrent = true;
        } else if (trimmed.rfind(L"# ", 0) == 0) {
            flush();
            category = trimmed.substr(2);
        } else if (!trimmed.empty() && hasCurrent) {
            if (!current.body.empty()) current.body += L"\r\n";
            current.body += trimmed;
        }
        if (end == text.size()) break;
        position = end + 1;
    }
    flush();
    return entries;
}

struct HelpDialogContext {
    const std::vector<HelpEntry>* entries = nullptr;
    HWND search = nullptr;
    HWND content = nullptr;
    HWND status = nullptr;
    HFONT font = nullptr;
};

std::wstring BuildHelpText(const std::vector<HelpEntry>& entries, const std::wstring& query, size_t& matched) {
    std::vector<std::wstring> tokens;
    std::wstring loweredQuery = LowerCopy(query);
    size_t start = 0;
    while (start < loweredQuery.size()) {
        while (start < loweredQuery.size() && std::iswspace(loweredQuery[start])) ++start;
        size_t end = start;
        while (end < loweredQuery.size() && !std::iswspace(loweredQuery[end])) ++end;
        if (end > start) tokens.push_back(loweredQuery.substr(start, end - start));
        start = end;
    }

    std::wstring text;
    std::wstring currentCategory;
    matched = 0;
    for (const auto& entry : entries) {
        std::wstring haystack = LowerCopy(entry.category + L" " + entry.title + L" " + entry.body);
        bool ok = true;
        for (const auto& token : tokens) {
            if (haystack.find(token) == std::wstring::npos) {
                ok = false;
                break;
            }
        }
        if (!ok) continue;
        ++matched;
        if (currentCategory != entry.category) {
            if (!text.empty()) text += L"\r\n";
            text += L"【";
            text += entry.category;
            text += L"】\r\n\r\n";
            currentCategory = entry.category;
        }
        text += L"● ";
        text += entry.title;
        text += L"\r\n    ";
        text += entry.body;
        text += L"\r\n\r\n";
    }
    if (matched == 0) {
        text = query.empty()
            ? L"暂无帮助内容。"
            : L"未找到与“" + query + L"”匹配的内容。\r\n\r\n请尝试其他关键字，多个关键字请用空格分隔。";
    }
    return text;
}

void RenderHelp(HWND window, HelpDialogContext* context) {
    if (!context || !context->entries || !context->search || !context->content || !context->status) return;
    int length = GetWindowTextLengthW(context->search);
    std::wstring query(static_cast<size_t>(length) + 1, L'\0');
    int copied = GetWindowTextW(context->search, query.data(), length + 1);
    query.resize(static_cast<size_t>(copied > 0 ? copied : 0));
    size_t matched = 0;
    std::wstring text = BuildHelpText(*context->entries, query, matched);
    SetWindowTextW(context->content, text.c_str());
    SendMessageW(context->content, EM_SETSEL, 0, 0);
    SendMessageW(context->content, EM_SCROLLCARET, 0, 0);
    std::wstring status;
    if (query.empty()) {
        status = L"共 " + std::to_wstring(context->entries->size()) + L" 条说明";
    } else {
        status = L"找到 " + std::to_wstring(matched) + L" / " + std::to_wstring(context->entries->size()) + L" 条匹配";
    }
    SetWindowTextW(context->status, status.c_str());
    (void)window;
}

LRESULT CALLBACK HelpDialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* context = reinterpret_cast<HelpDialogContext*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        context = reinterpret_cast<HelpDialogContext*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(context));
    }
    if (!context) return DefWindowProcW(window, message, wParam, lParam);
    switch (message) {
    case WM_COMMAND: {
        UINT id = LOWORD(wParam);
        UINT code = HIWORD(wParam);
        if (id == IDC_HELP_SEARCH && code == EN_CHANGE) {
            RenderHelp(window, context);
            return 0;
        }
        if (id == IDOK) return 0;
        if (id == IDCANCEL) {
            DestroyWindow(window);
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        DestroyWindow(window);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

struct StartupDelayDialogContext {
    int seconds = LayoutStore::DefaultStartupDelaySeconds;
    bool confirmed = false;
};

struct WallpaperIntervalDialogContext {
    int minutes = LayoutStore::DefaultWallpaperIntervalMinutes;
    bool confirmed = false;
};

LRESULT CALLBACK WallpaperIntervalDialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* context = reinterpret_cast<WallpaperIntervalDialogContext*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        context = reinterpret_cast<WallpaperIntervalDialogContext*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(context));
    }
    if (!context) return DefWindowProcW(window, message, wParam, lParam);
    switch (message) {
    case WM_COMMAND: {
        UINT id = LOWORD(wParam);
        if (id == IDOK) {
            wchar_t text[16]{};
            GetWindowTextW(GetDlgItem(window, IDC_WALLPAPER_INTERVAL_EDIT), text, 16);
            int minutes = _wtoi(text);
            if (minutes < 1) minutes = 1;
            if (minutes > LayoutStore::MaxWallpaperIntervalMinutes) minutes = LayoutStore::MaxWallpaperIntervalMinutes;
            context->minutes = minutes;
            context->confirmed = true;
            DestroyWindow(window);
            return 0;
        }
        if (id == IDCANCEL) {
            DestroyWindow(window);
            return 0;
        }
        break;
    }
    case WM_KEYDOWN:
        if (wParam == VK_RETURN) {
            SendMessageW(window, WM_COMMAND, IDOK, 0);
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            SendMessageW(window, WM_COMMAND, IDCANCEL, 0);
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(window);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

LRESULT CALLBACK StartupDelayDialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* context = reinterpret_cast<StartupDelayDialogContext*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        context = reinterpret_cast<StartupDelayDialogContext*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(context));
    }
    if (!context) return DefWindowProcW(window, message, wParam, lParam);
    switch (message) {
    case WM_COMMAND: {
        UINT id = LOWORD(wParam);
        if (id == IDOK) {
            wchar_t text[16]{};
            GetWindowTextW(GetDlgItem(window, IDC_STARTUP_DELAY_EDIT), text, 16);
            int seconds = _wtoi(text);
            if (seconds < 0) seconds = 0;
            if (seconds > LayoutStore::MaxStartupDelaySeconds) seconds = LayoutStore::MaxStartupDelaySeconds;
            context->seconds = seconds;
            context->confirmed = true;
            DestroyWindow(window);
            return 0;
        }
        if (id == IDCANCEL) {
            DestroyWindow(window);
            return 0;
        }
        break;
    }
    case WM_KEYDOWN:
        if (wParam == VK_RETURN) {
            SendMessageW(window, WM_COMMAND, IDOK, 0);
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            SendMessageW(window, WM_COMMAND, IDCANCEL, 0);
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(window);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

BOOL CALLBACK EnumDesktopWindows(HWND window, LPARAM parameter) {
    HWND desktopView = FindWindowExW(window, nullptr, L"SHELLDLL_DefView", nullptr);
    if (desktopView && IsWindowVisible(desktopView)) {
        *reinterpret_cast<HWND*>(parameter) = window;
        return FALSE;
    }
    return TRUE;
}

HWND FindDesktopHost() {
    HWND progman = FindWindowW(L"Progman", nullptr);
    if (!progman) return nullptr;
    DWORD_PTR result = 0;
    SendMessageTimeoutW(progman, 0x052C, 0, 0, SMTO_ABORTIFHUNG, 1000, &result);
    HWND worker = nullptr;
    EnumWindows(EnumDesktopWindows, reinterpret_cast<LPARAM>(&worker));
    return worker ? worker : progman;
}

} // namespace

HHOOK DesktopGrid::mouseHook_ = nullptr;
HHOOK DesktopGrid::keyboardHook_ = nullptr;
DesktopGrid* DesktopGrid::hookApp_ = nullptr;

DesktopGrid::DesktopGrid() {
    instance_ = GetModuleHandleW(nullptr);
    UpdateVirtualScreen();
}

DesktopGrid::~DesktopGrid() {
    Shutdown();
}

bool DesktopGrid::Initialize(bool delayedStartup) {
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&gdiplusToken_, &input, nullptr) != Gdiplus::Ok) return false;
    drawObjects_ = std::make_unique<DrawObjects>();

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_DBLCLKS;
    windowClass.lpfnWndProc = &DesktopGrid::WindowProc;
    windowClass.hInstance = instance_;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = L"DeskIconToolGridWindow";
    windowClass.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(IDI_APP_ICON));
    if (!RegisterClassExW(&windowClass)) return false;

    window_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        windowClass.lpszClassName, L"格子收纳", WS_POPUP,
        virtualScreen_.left, virtualScreen_.top,
        virtualScreen_.right - virtualScreen_.left,
        virtualScreen_.bottom - virtualScreen_.top,
        nullptr, nullptr, instance_, this);
    if (!window_) return false;

    desktopHost_ = FindDesktopHost();
    if (desktopHost_) SetParent(window_, desktopHost_);
    SetWindowPos(window_, HWND_TOP, virtualScreen_.left, virtualScreen_.top,
        virtualScreen_.right - virtualScreen_.left,
        virtualScreen_.bottom - virtualScreen_.top,
        SWP_NOACTIVATE | (delayedStartup ? SWP_HIDEWINDOW : SWP_SHOWWINDOW));

    dropTarget_ = std::make_unique<DropTarget>(*this);
    RegisterDragDrop(window_, dropTarget_.get());
    StartThumbnailWorker();
    SetStartupEnabled(store_.StartupEnabled());
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    AddTray();
    hookApp_ = this;
    mouseHook_ = SetWindowsHookExW(WH_MOUSE_LL, &DesktopGrid::MouseHookProc, instance_, 0);
    keyboardHook_ = SetWindowsHookExW(WH_KEYBOARD_LL, &DesktopGrid::KeyboardHookProc, instance_, 0);
    if (delayedStartup) {
        int delaySeconds = store_.StartupDelaySeconds();
        if (delaySeconds > 0) SetTimer(window_, TIMER_STARTUP, static_cast<UINT>(delaySeconds) * 1000u, nullptr);
        else StartGrid();
    } else {
        StartGrid();
    }
    return true;
}

int DesktopGrid::Run() {
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    Shutdown();
    return static_cast<int>(message.wParam);
}

void DesktopGrid::Shutdown() {
    if (mouseHook_) {
        UnhookWindowsHookEx(mouseHook_);
        mouseHook_ = nullptr;
    }
    if (keyboardHook_) {
        UnhookWindowsHookEx(keyboardHook_);
        keyboardHook_ = nullptr;
    }
    if (hookApp_ == this) hookApp_ = nullptr;
    if (window_ && IsWindow(window_)) {
        if (GetCapture() == window_) ReleaseCapture();
        KillTimer(window_, TIMER_STARTUP);
        KillTimer(window_, TIMER_REFRESH);
        KillTimer(window_, TIMER_ROOT_RENAME);
        KillTimer(window_, TIMER_WALLPAPER);
        KillTimer(window_, TIMER_THUMBNAIL);
    }
    StopThumbnailWorker();
    StopAllWatchers();
    StopRootWatcher();
    ReleaseRootLock();
    if (renameEdit_) {
        HWND edit = renameEdit_;
        renameEdit_ = nullptr;
        renameCellId_.clear();
        if (IsWindow(edit)) {
            if (renameEditProc_) {
                SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(renameEditProc_));
                renameEditProc_ = nullptr;
            }
            SetWindowLongPtrW(edit, GWLP_USERDATA, 0);
            DestroyWindow(edit);
        }
    }
    if (renameEditFont_) {
        DeleteObject(renameEditFont_);
        renameEditFont_ = nullptr;
    }
    if (renameEditBrush_) {
        DeleteObject(renameEditBrush_);
        renameEditBrush_ = nullptr;
    }
    if (window_ && IsWindow(window_)) RevokeDragDrop(window_);
    dropTarget_.reset();
    if (trayAdded_) {
        NOTIFYICONDATAW icon{};
        icon.cbSize = sizeof(icon);
        icon.hWnd = window_;
        icon.uID = 1;
        Shell_NotifyIconW(NIM_DELETE, &icon);
        trayAdded_ = false;
    }
    if (window_ && IsWindow(window_)) DestroyWindow(window_);
    window_ = nullptr;
    desktopHost_ = nullptr;
    views_.clear();
    thumbnailCache_.clear();
    thumbnailCacheOrder_.clear();
    thumbnailPending_.clear();
    thumbnailFailed_.clear();
    thumbnailRedrawPending_ = false;
    DestroySurface();
    drawObjects_.reset();
    if (gdiplusToken_) {
        Gdiplus::GdiplusShutdown(gdiplusToken_);
        gdiplusToken_ = 0;
    }
    UnregisterClassW(L"DeskIconToolGridWindow", instance_);
    UnregisterClassW(L"DeskIconToolBorderDialog", instance_);
    UnregisterClassW(L"DeskIconToolHelpDialog", instance_);
    UnregisterClassW(L"DeskIconToolStartupDelayDialog", instance_);
    UnregisterClassW(L"DeskIconToolWallpaperIntervalDialog", instance_);
    started_ = false;
    moveCellId_.clear();
    resizeCellId_.clear();
    trackedDragPath_.clear();
    pendingDragPath_.clear();
    hoverCellId_.clear();
    hoverTitleCellId_.clear();
    dropCellId_.clear();
    activeViews_.clear();
    contextCellId_.clear();
    contextViewCellId_.clear();
    contextViewUniform_ = false;
    menuScroll_.clear();
    contentScroll_.clear();
    sidebarDragId_.clear();
    menuScrollDragId_.clear();
    contentScrollDragId_.clear();
    selectedCellId_.clear();
    selectedFile_ = static_cast<size_t>(-1);
    drawingCell_ = false;
    drawDragging_ = false;
    drawStart_ = {};
    drawEnd_ = {};
    suppressRightClickUntil_ = 0;
    wallpaperPlaylist_.clear();
    wallpaperIndex_ = 0;
    wallpaperAllFixed_ = false;
    wallpaperHasRandom_ = false;
    currentWallpaperPath_.clear();
    lastWallpaperCellId_.clear();
}

void DesktopGrid::StartGrid() {
    if (started_) return;
    started_ = true;
    std::wstring legacyRoot;
    if (store_.LegacyRootExists(legacyRoot)) {
        std::wstring message = L"检测到旧版本数据目录：\n" + legacyRoot +
            L"\n\n是否迁移到新的位置：\n" + store_.RootPath() + L"？";
        if (MessageBoxW(window_, message.c_str(), L"格子收纳", MB_YESNO | MB_ICONQUESTION) == IDYES) {
            std::wstring error;
            if (!store_.MigrateLegacyRoot(legacyRoot, error)) {
                MessageBoxW(window_, (L"迁移旧数据失败，将使用新目录：\n" + error).c_str(), L"格子收纳", MB_OK | MB_ICONWARNING);
            }
        }
    }
    store_.Load();
    UpdateVirtualScreen();
    if (window_) MoveWindow(window_, virtualScreen_.left, virtualScreen_.top,
        virtualScreen_.right - virtualScreen_.left,
        virtualScreen_.bottom - virtualScreen_.top, FALSE);
    CreateSurface();
    for (const auto& cell : store_.Cells()) {
        StartWatcher(cell);
        RefreshCell(cell.id);
    }
    AcquireRootLock();
    RebuildRegion();
    Redraw();
    EnforceWallpaperLimit();
    RebuildWallpaper();
    if (showAll_ && window_) {
        ShowWindow(window_, SW_SHOWNOACTIVATE);
        SetWindowPos(window_, HWND_TOP, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

void DesktopGrid::UpdateVirtualScreen() {
    virtualScreen_.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
    virtualScreen_.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    virtualScreen_.right = virtualScreen_.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
    virtualScreen_.bottom = virtualScreen_.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
}

void DesktopGrid::CreateSurface() {
    if (surface_) return;
    int width = virtualScreen_.right - virtualScreen_.left;
    int height = virtualScreen_.bottom - virtualScreen_.top;
    if (width <= 0 || height <= 0) return;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(nullptr);
    void* bits = nullptr;
    surfaceBitmap_ = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!surfaceBitmap_) {
        ReleaseDC(nullptr, screen);
        return;
    }
    memoryDc_ = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    if (!memoryDc_) {
        DeleteObject(surfaceBitmap_);
        surfaceBitmap_ = nullptr;
        return;
    }
    HGDIOBJ selected = SelectObject(memoryDc_, surfaceBitmap_);
    if (!selected || selected == HGDI_ERROR) {
        DestroySurface();
        return;
    }
    oldBitmap_ = selected;
    surface_ = Gdiplus::Bitmap::FromBITMAPINFO(&info, bits);
    if (!surface_) {
        DestroySurface();
    }
}

void DesktopGrid::DestroySurface() {
    delete surface_;
    surface_ = nullptr;
    if (memoryDc_) {
        if (oldBitmap_) SelectObject(memoryDc_, oldBitmap_);
        DeleteDC(memoryDc_);
        memoryDc_ = nullptr;
        oldBitmap_ = nullptr;
    }
    if (surfaceBitmap_) {
        DeleteObject(surfaceBitmap_);
        surfaceBitmap_ = nullptr;
    }
}

void DesktopGrid::Redraw() {
    if (!started_ || !window_ || !surface_) return;
    Gdiplus::Graphics graphics(surface_);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
    graphics.Clear(drawingCell_ ? Gdiplus::Color(1, 0, 0, 0) : Gdiplus::Color(0, 0, 0, 0));
    auto cells = VisibleCells();
    std::stable_sort(cells.begin(), cells.end(), [&](const GridCell* left, const GridCell* right) {
        return Depth(*left) < Depth(*right);
    });
    std::set<std::wstring> shownViews;
    for (GridCell* cell : cells) {
        if (!showAll_ || cell->folded) continue;
        const GridCell* active = ActiveViewCell(*cell);
        shownViews.insert(active ? active->id : cell->id);
    }
    ReleaseIcons(shownViews);
    for (GridCell* cell : cells) DrawCell(graphics, *cell);
    if (drawingCell_ && drawDragging_) {
        RECT rect = DrawRect();
        Gdiplus::RectF preview(static_cast<float>(rect.left - virtualScreen_.left),
            static_cast<float>(rect.top - virtualScreen_.top),
            static_cast<float>(rect.right - rect.left),
            static_cast<float>(rect.bottom - rect.top));
        Gdiplus::SolidBrush fill(Gdiplus::Color(48, 246, 162, 198));
        graphics.FillRectangle(&fill, preview);
        Gdiplus::Pen outline(Gdiplus::Color(235, 246, 162, 198), 2.0f);
        outline.SetDashStyle(Gdiplus::DashStyleDash);
        graphics.DrawRectangle(&outline, preview);
    }
    if (snapXActive_ || snapYActive_) {
        Gdiplus::Pen guide(Gdiplus::Color(210, 105, 205, 155), 1.0f);
        float width = static_cast<float>(virtualScreen_.right - virtualScreen_.left);
        float height = static_cast<float>(virtualScreen_.bottom - virtualScreen_.top);
        if (snapXActive_) {
            float x = static_cast<float>(snapX_ - virtualScreen_.left) + 0.5f;
            graphics.DrawLine(&guide, x, 0.0f, x, height);
        }
        if (snapYActive_) {
            float y = static_cast<float>(snapY_ - virtualScreen_.top) + 0.5f;
            graphics.DrawLine(&guide, 0.0f, y, width, y);
        }
    }
    graphics.Flush();

    POINT source{ 0, 0 };
    POINT destination{ virtualScreen_.left, virtualScreen_.top };
    SIZE size{ virtualScreen_.right - virtualScreen_.left, virtualScreen_.bottom - virtualScreen_.top };
    BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(window_, nullptr, &destination, &size, memoryDc_, &source, 0, &blend, ULW_ALPHA);
    RebuildRegion();
}

void DesktopGrid::RebuildRegion() {
    if (!window_) return;
    int width = virtualScreen_.right - virtualScreen_.left;
    int height = virtualScreen_.bottom - virtualScreen_.top;
    HRGN region = CreateRectRgn(0, 0, 0, 0);
    if (drawingCell_) {
        HRGN full = CreateRectRgn(0, 0, width, height);
        if (full) {
            CombineRgn(region, region, full, RGN_OR);
            DeleteObject(full);
        }
    } else {
        auto visible = VisibleCells();
        for (GridCell* cell : visible) {
            RECT view = ViewRect(*cell);
            HRGN cellRegion = CreateRoundRectRgn(
                view.left - virtualScreen_.left,
                view.top - virtualScreen_.top,
                view.right - virtualScreen_.left,
                view.bottom - virtualScreen_.top, 24, 24);
            CombineRgn(region, region, cellRegion, RGN_OR);
            DeleteObject(cellRegion);
        }
        if (snapXActive_) {
            HRGN line = CreateRectRgn(snapX_ - virtualScreen_.left, 0, snapX_ - virtualScreen_.left + 1, height);
            CombineRgn(region, region, line, RGN_OR);
            DeleteObject(line);
        }
        if (snapYActive_) {
            HRGN line = CreateRectRgn(0, snapY_ - virtualScreen_.top, width, snapY_ - virtualScreen_.top + 1);
            CombineRgn(region, region, line, RGN_OR);
            DeleteObject(line);
        }
    }
    if (!SetWindowRgn(window_, region, TRUE)) DeleteObject(region);
}

void DesktopGrid::StartWatcher(const GridCell& cell) {
    StopWatcher(cell.id);
    WPARAM id = nextWatcherId_++;
    auto watcher = std::make_unique<DirectoryWatcher>();
    if (watcher->Start(window_, WM_DIR_CHANGED, id, cell.folder)) {
        watcherIds_[cell.id] = id;
        watcherCells_[id] = cell.id;
        watchers_[cell.id] = std::move(watcher);
    }
}

void DesktopGrid::StopWatcher(const std::wstring& id) {
    auto watcher = watchers_.find(id);
    if (watcher != watchers_.end()) {
        watcher->second->Stop();
        watchers_.erase(watcher);
    }
    auto watcherId = watcherIds_.find(id);
    if (watcherId != watcherIds_.end()) {
        watcherCells_.erase(watcherId->second);
        watcherIds_.erase(watcherId);
    }
    dirtyCells_.erase(id);
}

void DesktopGrid::StopAllWatchers() {
    for (auto& watcher : watchers_) watcher.second->Stop();
    watchers_.clear();
    watcherIds_.clear();
    watcherCells_.clear();
    dirtyCells_.clear();
}

void DesktopGrid::RefreshCell(const std::wstring& id) {
    GridCell* cell = store_.Find(id);
    if (!cell) {
        ClearView(id);
        return;
    }
    struct Entry {
        std::wstring path;
        std::wstring nameLower;
        std::wstring extensionLower;
        ULONGLONG size = 0;
        ULONGLONG writeTime = 0;
        bool directory = false;
    };
    std::vector<Entry> entries;
    std::wstring pattern = cell->folder + L"\\*";
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileExW(pattern.c_str(), FindExInfoStandard, &data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            std::wstring name = data.cFileName;
            if (name == L"." || name == L"..") continue;
            Entry entry;
            entry.path = cell->folder + L"\\" + name;
            entry.nameLower = LowerCopy(name);
            entry.directory = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            entry.size = (static_cast<ULONGLONG>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
            entry.writeTime = (static_cast<ULONGLONG>(data.ftLastWriteTime.dwHighDateTime) << 32) |
                data.ftLastWriteTime.dwLowDateTime;
            if (!entry.directory) {
                size_t dot = name.find_last_of(L'.');
                if (dot != std::wstring::npos && dot != 0) entry.extensionLower = LowerCopy(name.substr(dot + 1));
            }
            entries.push_back(std::move(entry));
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
    const CellSortMode sortMode = cell->sortMode;
    const bool ascending = cell->sortAscending;
    std::stable_sort(entries.begin(), entries.end(), [&](const Entry& left, const Entry& right) {
        if (left.directory != right.directory) return left.directory;
        int compare = 0;
        if (sortMode == CellSortMode::ModifiedDate) {
            compare = left.writeTime < right.writeTime ? -1 : (left.writeTime > right.writeTime ? 1 : 0);
        } else if (sortMode == CellSortMode::Size) {
            compare = left.size < right.size ? -1 : (left.size > right.size ? 1 : 0);
        } else if (sortMode == CellSortMode::Type) {
            int extensionCompare = CompareStringOrdinal(left.extensionLower.c_str(), -1,
                right.extensionLower.c_str(), -1, TRUE);
            compare = extensionCompare == CSTR_LESS_THAN ? -1 : (extensionCompare == CSTR_GREATER_THAN ? 1 : 0);
        }
        if (compare == 0) {
            int nameCompare = CompareStringOrdinal(left.nameLower.c_str(), -1, right.nameLower.c_str(), -1, TRUE);
            compare = nameCompare == CSTR_LESS_THAN ? -1 : (nameCompare == CSTR_GREATER_THAN ? 1 : 0);
        }
        if (compare == 0) return false;
        return ascending ? compare < 0 : compare > 0;
    });

    auto view = std::make_unique<CellView>();
    view->files.reserve(entries.size());
    view->sizes.reserve(entries.size());
    view->dates.reserve(entries.size());
    view->listWidths.reserve(entries.size());
    view->versions.reserve(entries.size());
    view->icons.resize(entries.size());
    view->iconLoaded.assign(entries.size(), 0);
    for (const auto& entry : entries) {
        view->files.push_back(entry.path);
        view->versions.push_back(entry.writeTime);
        view->sizes.push_back(entry.directory ? std::wstring{} : FormatFileSize(entry.size));
        FILETIME fileTime{};
        fileTime.dwLowDateTime = static_cast<DWORD>(entry.writeTime & 0xFFFFFFFFULL);
        fileTime.dwHighDateTime = static_cast<DWORD>(entry.writeTime >> 32);
        view->dates.push_back(FormatFileDate(fileTime));
        view->listWidths.push_back((std::max)(96, TextPixelWidth(FileName(entry.path), 11) + 38));
    }
    views_[id] = std::move(view);
    thumbnailFailed_.clear();
    if (selectedCellId_ == id && selectedFile_ >= views_[id]->files.size()) selectedFile_ = static_cast<size_t>(-1);
}

void DesktopGrid::RefreshAllCells() {
    for (const auto& cell : store_.Cells()) RefreshCell(cell.id);
}

void DesktopGrid::SetViewMode(const std::wstring& id, CellViewMode mode, bool includeDescendants) {
    GridCell* cell = store_.Find(id);
    if (!cell) return;
    std::vector<std::wstring> ids{ cell->id };
    if (includeDescendants) CollectDescendants(cell->id, ids);
    bool changed = false;
    for (const auto& item : ids) {
        GridCell* target = store_.Find(item);
        if (!target || target->viewMode == mode) continue;
        target->viewMode = mode;
        RefreshCell(item);
        changed = true;
    }
    if (!changed) return;
    store_.Save();
    Redraw();
}

void DesktopGrid::SetSortMode(const std::wstring& id, CellSortMode mode, bool ascending, bool includeDescendants) {
    GridCell* cell = store_.Find(id);
    if (!cell) return;
    std::vector<std::wstring> ids{ cell->id };
    if (includeDescendants) CollectDescendants(cell->id, ids);
    bool changed = false;
    for (const auto& item : ids) {
        GridCell* target = store_.Find(item);
        if (!target || (target->sortMode == mode && target->sortAscending == ascending)) continue;
        target->sortMode = mode;
        target->sortAscending = ascending;
        RefreshCell(item);
        changed = true;
    }
    if (!changed) return;
    selectedFile_ = static_cast<size_t>(-1);
    store_.Save();
    Redraw();
}

void DesktopGrid::ClearView(const std::wstring& id) {
    views_.erase(id);
}

std::shared_ptr<Gdiplus::Bitmap> DesktopGrid::GetIcon(const std::wstring& path, int size) {
    std::wstring key = IconCacheKey(path, size);
    auto it = iconCache_.find(key);
    if (it != iconCache_.end()) {
        if (auto icon = it->second.lock()) return icon;
    }
    std::shared_ptr<Gdiplus::Bitmap> icon(LoadShellIcon(path, size));
    iconCache_[key] = icon;
    return icon;
}

void DesktopGrid::StartThumbnailWorker() {
    if (thumbnailWorker_.joinable()) return;
    {
        std::lock_guard<std::mutex> lock(thumbnailMutex_);
        thumbnailStop_ = false;
        thumbnailRequests_.clear();
        thumbnailResults_.clear();
    }
    thumbnailWorker_ = std::thread(&DesktopGrid::ThumbnailWorkerLoop, this);
}

void DesktopGrid::StopThumbnailWorker() {
    if (thumbnailWorker_.joinable()) {
        {
            std::lock_guard<std::mutex> lock(thumbnailMutex_);
            thumbnailStop_ = true;
            thumbnailRequests_.clear();
        }
        thumbnailCv_.notify_all();
        thumbnailWorker_.join();
    }
    {
        std::lock_guard<std::mutex> lock(thumbnailMutex_);
        thumbnailStop_ = false;
        thumbnailRequests_.clear();
        thumbnailResults_.clear();
    }
}

void DesktopGrid::ThumbnailWorkerLoop() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    while (true) {
        ThumbnailRequest request;
        {
            std::unique_lock<std::mutex> lock(thumbnailMutex_);
            thumbnailCv_.wait(lock, [&]() { return thumbnailStop_ || !thumbnailRequests_.empty(); });
            if (thumbnailStop_) break;
            request = std::move(thumbnailRequests_.front());
            thumbnailRequests_.pop_front();
        }
        ThumbnailResult result;
        result.key = std::move(request.key);
        result.size = request.size;
        LoadThumbnailPixels(request.path, request.size, result.pixels, result.width, result.height);
        {
            std::lock_guard<std::mutex> lock(thumbnailMutex_);
            thumbnailResults_.push_back(std::move(result));
        }
        if (window_) PostMessageW(window_, WM_THUMBNAIL_READY, 0, 0);
    }
    CoUninitialize();
}

bool DesktopGrid::RequestThumbnail(const std::wstring& path, ULONGLONG version, int size) {
    if (!thumbnailWorker_.joinable()) return false;
    std::wstring key = ThumbnailCacheKey(path, version, size);
    if (thumbnailCache_.count(key) || thumbnailPending_.count(key) || thumbnailFailed_.count(key)) return false;
    if (thumbnailPending_.size() >= MaxPendingThumbnails) return false;
    thumbnailPending_.insert(key);
    {
        std::lock_guard<std::mutex> lock(thumbnailMutex_);
        thumbnailRequests_.push_back(ThumbnailRequest{ key, path, size });
    }
    thumbnailCv_.notify_one();
    return true;
}

std::shared_ptr<Gdiplus::Bitmap> DesktopGrid::FindThumbnail(const std::wstring& path, ULONGLONG version, int size) const {
    auto it = thumbnailCache_.find(ThumbnailCacheKey(path, version, size));
    return it == thumbnailCache_.end() ? nullptr : it->second;
}

void DesktopGrid::StoreThumbnail(const std::wstring& key, std::shared_ptr<Gdiplus::Bitmap> bitmap) {
    auto existing = thumbnailCache_.find(key);
    if (existing != thumbnailCache_.end()) {
        existing->second = std::move(bitmap);
        return;
    }
    thumbnailCache_[key] = std::move(bitmap);
    thumbnailCacheOrder_.push_back(key);
    while (thumbnailCacheOrder_.size() > MaxThumbnailCacheEntries) {
        std::wstring oldest = std::move(thumbnailCacheOrder_.front());
        thumbnailCacheOrder_.pop_front();
        thumbnailCache_.erase(oldest);
    }
}

void DesktopGrid::ApplyThumbnailResults() {
    std::vector<ThumbnailResult> results;
    {
        std::lock_guard<std::mutex> lock(thumbnailMutex_);
        results.swap(thumbnailResults_);
    }
    if (results.empty()) return;
    bool previewEnabled = store_.PreviewImagesEnabled();
    bool redraw = false;
    for (auto& result : results) {
        thumbnailPending_.erase(result.key);
        if (!previewEnabled) continue;
        size_t expected = result.width > 0 && result.height > 0
            ? static_cast<size_t>(result.width) * static_cast<size_t>(result.height) * 4 : 0;
        if (expected == 0 || result.pixels.size() < expected) {
            thumbnailFailed_.insert(result.key);
            continue;
        }
        auto bitmap = std::make_shared<Gdiplus::Bitmap>(result.width, result.height, PixelFormat32bppPARGB);
        if (bitmap->GetLastStatus() != Gdiplus::Ok) {
            thumbnailFailed_.insert(result.key);
            continue;
        }
        Gdiplus::Rect rect(0, 0, result.width, result.height);
        Gdiplus::BitmapData data{};
        if (bitmap->LockBits(&rect, Gdiplus::ImageLockModeWrite, PixelFormat32bppPARGB, &data) != Gdiplus::Ok) {
            thumbnailFailed_.insert(result.key);
            continue;
        }
        size_t rowBytes = static_cast<size_t>(result.width) * 4;
        BYTE* destination = static_cast<BYTE*>(data.Scan0);
        for (int row = 0; row < result.height; ++row) {
            memcpy(destination + static_cast<ptrdiff_t>(row) * data.Stride,
                result.pixels.data() + static_cast<size_t>(row) * rowBytes, rowBytes);
        }
        bitmap->UnlockBits(&data);
        StoreThumbnail(result.key, std::move(bitmap));
        thumbnailFailed_.erase(result.key);
        redraw = true;
    }
    if (redraw && !thumbnailRedrawPending_ && window_ && IsWindow(window_)) {
        thumbnailRedrawPending_ = true;
        SetTimer(window_, TIMER_THUMBNAIL, 50, nullptr);
    }
}

void DesktopGrid::ToggleImagePreview() {
    bool enabled = !store_.PreviewImagesEnabled();
    store_.SetPreviewImagesEnabled(enabled);
    std::wstring error;
    if (!store_.SaveConfig(error)) {
        MessageBoxW(window_, (L"保存配置失败：" + error).c_str(), L"格子收纳", MB_OK | MB_ICONWARNING);
    }
    thumbnailCache_.clear();
    thumbnailCacheOrder_.clear();
    thumbnailFailed_.clear();
    if (!enabled) {
        {
            std::lock_guard<std::mutex> lock(thumbnailMutex_);
            thumbnailRequests_.clear();
        }
        thumbnailPending_.clear();
    }
    if (window_ && IsWindow(window_)) KillTimer(window_, TIMER_THUMBNAIL);
    thumbnailRedrawPending_ = false;
    Redraw();
}

void DesktopGrid::ReleaseIcons(const std::set<std::wstring>& keepViews) {
    for (auto& item : views_) {
        if (keepViews.find(item.first) != keepViews.end()) continue;
        for (auto& icon : item.second->icons) icon.reset();
        std::fill(item.second->iconLoaded.begin(), item.second->iconLoaded.end(), 0);
    }
    for (auto it = iconCache_.begin(); it != iconCache_.end();) {
        if (it->second.expired()) it = iconCache_.erase(it);
        else ++it;
    }
}

bool DesktopGrid::IsVisible(const GridCell& cell) const {
    return cell.parentId.empty();
}

int DesktopGrid::Depth(const GridCell& cell) const {
    int depth = 0;
    const GridCell* current = &cell;
    std::set<std::wstring> seen;
    while (current && !current->parentId.empty() && seen.insert(current->id).second && depth < 128) {
        current = store_.Find(current->parentId);
        ++depth;
    }
    return depth;
}

bool DesktopGrid::HasChildren(const std::wstring& id) const {
    for (const auto& cell : store_.Cells()) if (cell.parentId == id) return true;
    return false;
}

bool DesktopGrid::IsSelfOrDescendant(const std::wstring& id, const std::wstring& ancestorId) const {
    std::set<std::wstring> seen;
    std::wstring current = id;
    while (!current.empty() && seen.insert(current).second) {
        if (current == ancestorId) return true;
        const GridCell* cell = store_.Find(current);
        current = cell ? cell->parentId : std::wstring{};
    }
    return false;
}

bool DesktopGrid::HasChildMenu(const GridCell& cell) const {
    return cell.parentId.empty() && !cell.folded && !cell.collapsed && HasChildren(cell.id);
}

int DesktopGrid::SidebarWidth(const GridCell& cell) const {
    int viewWidth = static_cast<int>(cell.rect.right - cell.rect.left);
    int maxWidth = (std::max)(72, viewWidth - 100);
    if (cell.sidebarWidth > 0) {
        return (std::max)(72, (std::min)(cell.sidebarWidth, maxWidth));
    }
    int width = viewWidth / 3;
    if (width < 100) width = 100;
    if (width > 150) width = 150;
    return (std::min)(width, maxWidth);
}

RECT DesktopGrid::SidebarRect(const GridCell& cell) const {
    RECT view = ViewRect(cell);
    return { view.left + 8, view.top + 42, view.left + 8 + SidebarWidth(cell), view.bottom - 8 };
}

int DesktopGrid::MaxMenuScroll(const GridCell& root) const {
    RECT side = SidebarRect(root);
    int sideHeight = static_cast<int>(side.bottom - side.top);
    int contentHeight = static_cast<int>(MenuCells(root).size()) * 28 + 8;
    return (std::max)(0, contentHeight - sideHeight);
}

int DesktopGrid::MenuScrollValue(const GridCell& root) const {
    auto it = menuScroll_.find(root.id);
    if (it == menuScroll_.end() || it->second <= 0) return 0;
    return (std::min)(it->second, MaxMenuScroll(root));
}

RECT DesktopGrid::MenuItemRect(const GridCell& cell, size_t index) const {
    RECT side = SidebarRect(cell);
    int top = static_cast<int>(side.top) + 4 + static_cast<int>(index) * 28 - MenuScrollValue(cell);
    return { side.left + 4, top, side.right - 4, top + 26 };
}

RECT DesktopGrid::MenuScrollTrackRect(const GridCell& root) const {
    RECT side = SidebarRect(root);
    return { side.right - 7, side.top + 6, side.right - 3, side.bottom - 6 };
}

RECT DesktopGrid::MenuScrollThumbRect(const GridCell& root) const {
    int maxScroll = MaxMenuScroll(root);
    RECT track = MenuScrollTrackRect(root);
    int trackHeight = static_cast<int>(track.bottom - track.top);
    if (maxScroll <= 0 || trackHeight <= 0) return { 0, 0, 0, 0 };
    RECT side = SidebarRect(root);
    int sideHeight = static_cast<int>(side.bottom - side.top);
    int contentHeight = sideHeight + maxScroll;
    int thumbHeight = (std::max)(24, trackHeight * sideHeight / (std::max)(1, contentHeight));
    if (thumbHeight > trackHeight) thumbHeight = trackHeight;
    int scroll = MenuScrollValue(root);
    int thumbTop = static_cast<int>(track.top) + (trackHeight - thumbHeight) * scroll / maxScroll;
    return { track.left, thumbTop, track.right, thumbTop + thumbHeight };
}

void DesktopGrid::UpdateMenuScrollFromPoint(const std::wstring& rootId, POINT point) {
    GridCell* root = store_.Find(rootId);
    if (!root) return;
    int maxScroll = MaxMenuScroll(*root);
    if (maxScroll <= 0) {
        menuScroll_[rootId] = 0;
        return;
    }
    RECT track = MenuScrollTrackRect(*root);
    RECT thumb = MenuScrollThumbRect(*root);
    int trackTop = static_cast<int>(track.top);
    int trackBottom = static_cast<int>(track.bottom);
    int thumbHeight = static_cast<int>(thumb.bottom - thumb.top);
    int usable = (std::max)(1, (trackBottom - trackTop) - thumbHeight);
    int position = static_cast<int>(point.y) - trackTop - thumbHeight / 2;
    if (position < 0) position = 0;
    if (position > usable) position = usable;
    int scroll = position * maxScroll / usable;
    if (scroll < 0) scroll = 0;
    if (scroll > maxScroll) scroll = maxScroll;
    if (MenuScrollValue(*root) != scroll) {
        menuScroll_[rootId] = scroll;
        Redraw();
    }
}

int DesktopGrid::MaxContentScroll(const GridCell& root) const {
    const GridCell* viewCell = ActiveViewCell(root);
    if (!viewCell) return 0;
    auto viewIt = views_.find(viewCell->id);
    if (viewIt == views_.end() || viewIt->second->files.empty()) return 0;
    RECT area = ClientRect(root);
    int areaWidth = static_cast<int>(area.right - area.left);
    int areaHeight = static_cast<int>(area.bottom - area.top);
    if (areaWidth <= 4 || areaHeight <= 0) return 0;
    size_t total = viewIt->second->files.size();
    if (viewCell->viewMode == CellViewMode::List) {
        int columns = (std::max)(1, (areaWidth - 4) / 150);
        int rows = static_cast<int>((total + static_cast<size_t>(columns) - 1) / static_cast<size_t>(columns));
        int contentHeight = 8 + rows * 24;
        return (std::max)(0, contentHeight - areaHeight);
    }
    if (viewCell->viewMode == CellViewMode::Details) {
        int contentHeight = static_cast<int>(total) * 24 + 4;
        return (std::max)(0, contentHeight - (areaHeight - 24));
    }
    GridLayout layout = GridLayoutFor(viewCell->viewMode);
    int columns = (std::max)(1, (areaWidth - 4) / layout.itemWidth);
    int rows = static_cast<int>((total + static_cast<size_t>(columns) - 1) / static_cast<size_t>(columns));
    int contentHeight = 4 + rows * layout.itemHeight;
    return (std::max)(0, contentHeight - areaHeight);
}

int DesktopGrid::ContentScrollValue(const GridCell& root) const {
    const GridCell* viewCell = ActiveViewCell(root);
    if (!viewCell) return 0;
    auto it = contentScroll_.find(viewCell->id);
    if (it == contentScroll_.end() || it->second <= 0) return 0;
    return (std::min)(it->second, MaxContentScroll(root));
}

RECT DesktopGrid::ContentScrollTrackRect(const GridCell& root) const {
    RECT area = ClientRect(root);
    return { area.right + 2, area.top + 6, area.right + 6, area.bottom - 14 };
}

RECT DesktopGrid::ContentScrollThumbRect(const GridCell& root) const {
    int maxScroll = MaxContentScroll(root);
    RECT track = ContentScrollTrackRect(root);
    int trackHeight = static_cast<int>(track.bottom - track.top);
    if (maxScroll <= 0 || trackHeight <= 0) return { 0, 0, 0, 0 };
    RECT area = ClientRect(root);
    int areaHeight = static_cast<int>(area.bottom - area.top);
    int contentHeight = areaHeight + maxScroll;
    int thumbHeight = (std::max)(24, trackHeight * areaHeight / (std::max)(1, contentHeight));
    if (thumbHeight > trackHeight) thumbHeight = trackHeight;
    int scroll = ContentScrollValue(root);
    int thumbTop = static_cast<int>(track.top) + (trackHeight - thumbHeight) * scroll / maxScroll;
    return { track.left, thumbTop, track.right, thumbTop + thumbHeight };
}

void DesktopGrid::UpdateContentScrollFromPoint(const std::wstring& rootId, POINT point) {
    GridCell* root = store_.Find(rootId);
    if (!root) return;
    const GridCell* viewCell = ActiveViewCell(*root);
    if (!viewCell) return;
    int maxScroll = MaxContentScroll(*root);
    if (maxScroll <= 0) {
        contentScroll_[viewCell->id] = 0;
        return;
    }
    RECT track = ContentScrollTrackRect(*root);
    RECT thumb = ContentScrollThumbRect(*root);
    int trackTop = static_cast<int>(track.top);
    int trackBottom = static_cast<int>(track.bottom);
    int thumbHeight = static_cast<int>(thumb.bottom - thumb.top);
    int usable = (std::max)(1, (trackBottom - trackTop) - thumbHeight);
    int position = static_cast<int>(point.y) - trackTop - thumbHeight / 2;
    if (position < 0) position = 0;
    if (position > usable) position = usable;
    int scroll = position * maxScroll / usable;
    if (scroll < 0) scroll = 0;
    if (scroll > maxScroll) scroll = maxScroll;
    if (ContentScrollValue(*root) != scroll) {
        contentScroll_[viewCell->id] = scroll;
        Redraw();
    }
}

std::vector<const GridCell*> DesktopGrid::MenuCells(const GridCell& root) const {
    std::vector<const GridCell*> result{ &root };
    std::vector<std::wstring> ids;
    CollectDescendants(root.id, ids);
    for (const auto& id : ids) {
        if (const GridCell* cell = store_.Find(id)) result.push_back(cell);
    }
    return result;
}

const GridCell* DesktopGrid::ActiveViewCell(const GridCell& root) const {
    if (!HasChildren(root.id)) return &root;
    auto it = activeViews_.find(root.id);
    if (it != activeViews_.end()) {
        const GridCell* candidate = store_.Find(it->second);
        if (candidate && IsSelfOrDescendant(candidate->id, root.id)) return candidate;
    }
    return &root;
}

void DesktopGrid::SelectActiveView(const std::wstring& rootId, const std::wstring& viewId) {
    if (rootId.empty() || viewId.empty()) return;
    activeViews_[rootId] = viewId;
    selectedFile_ = static_cast<size_t>(-1);
}

RECT DesktopGrid::ViewRect(const GridCell& cell) const {
    RECT rect = cell.rect;
    if (cell.folded) rect.bottom = rect.top + 36;
    return rect;
}

std::vector<GridCell*> DesktopGrid::VisibleCells() {
    std::vector<GridCell*> result;
    for (auto& cell : store_.Cells()) if (IsVisible(cell) && hiddenCells_.find(cell.id) == hiddenCells_.end()) result.push_back(&cell);
    return result;
}

GridCell* DesktopGrid::CellAtPoint(POINT point) {
    auto cells = VisibleCells();
    for (auto it = cells.rbegin(); it != cells.rend(); ++it) {
        RECT view = ViewRect(**it);
        if (PtInRect(&view, point)) return *it;
    }
    return nullptr;
}

GridCell* DesktopGrid::TargetCellAtPoint(POINT point) {
    HitResult hit = HitTest(point);
    return hit.target ? hit.target : hit.cell;
}

RECT DesktopGrid::FileRect(const GridCell& root, CellViewMode mode, size_t index, size_t total) const {
    RECT area = ClientRect(root);
    int scroll = ContentScrollValue(root);
    int areaWidth = static_cast<int>(area.right - area.left);
    if (mode == CellViewMode::List) {
        int usableWidth = (std::max)(1, areaWidth - 4);
        int columns = (std::max)(1, usableWidth / 150);
        int columnWidth = usableWidth / columns;
        int rows = static_cast<int>((total + static_cast<size_t>(columns) - 1) / static_cast<size_t>(columns));
        if (rows < 1) rows = 1;
        int column = static_cast<int>(index / static_cast<size_t>(rows));
        int row = static_cast<int>(index % static_cast<size_t>(rows));
        int left = static_cast<int>(area.left) + 2 + column * columnWidth;
        int top = static_cast<int>(area.top) + 4 + row * 24 - scroll;
        int itemWidth = columnWidth;
        const GridCell* viewCell = ActiveViewCell(root);
        auto viewIt = views_.find(viewCell ? viewCell->id : root.id);
        if (viewIt != views_.end() && index < viewIt->second->listWidths.size()) {
            itemWidth = viewIt->second->listWidths[index];
        }
        itemWidth = (std::min)(itemWidth, (std::max)(60, columnWidth - 12));
        if (itemWidth < 40) itemWidth = 40;
        return { left, top, left + itemWidth, top + 24 };
    }
    if (mode == CellViewMode::Details) {
        int top = static_cast<int>(area.top) + 24 + static_cast<int>(index) * 24 - scroll;
        return { area.left, top, area.right, top + 24 };
    }
    GridLayout layout = GridLayoutFor(mode);
    int columns = (std::max)(1, (areaWidth - 4) / layout.itemWidth);
    int column = static_cast<int>(index % static_cast<size_t>(columns));
    int row = static_cast<int>(index / static_cast<size_t>(columns));
    int left = static_cast<int>(area.left) + 2 + column * layout.itemWidth;
    int top = static_cast<int>(area.top) + 4 + row * layout.itemHeight - scroll;
    return { left, top, left + layout.itemWidth, top + layout.itemHeight - 4 };
}

RECT DesktopGrid::ClientRect(const GridCell& root) const {
    RECT view = ViewRect(root);
    if (HasChildMenu(root)) {
        int sidebar = SidebarWidth(root);
        return { view.left + 8 + sidebar + 10, view.top + 42, view.right - 8, view.bottom - 8 };
    }
    return { view.left + 8, view.top + 40, view.right - 8, view.bottom - 8 };
}

DesktopGrid::HitResult DesktopGrid::HitTest(POINT point) {
    HitResult result;
    result.cell = CellAtPoint(point);
    if (!result.cell) return result;
    GridCell* cell = result.cell;
    result.target = cell;
    RECT view = ViewRect(*cell);
    if (!cell->folded && HasChildren(cell->id) && point.y < view.top + 36 &&
        point.x >= view.left + 6 && point.x < view.left + 38) {
        result.area = HitArea::Children;
        return result;
    }
    if (point.y < view.top + 36 && point.x >= view.right - 56 && point.x < view.right - 34) {
        result.area = HitArea::Lock;
        return result;
    }
    if (point.y < view.top + 36 && point.x >= view.right - 34 && point.x < view.right - 6) {
        result.area = HitArea::Fold;
        return result;
    }
    if (!cell->folded && !cell->locked && point.x >= view.right - 20 && point.y >= view.bottom - 20) {
        result.area = HitArea::Resize;
        return result;
    }
    if (point.y < view.top + 36) {
        result.area = HitArea::Title;
        return result;
    }
    if (HasChildMenu(*cell)) {
        RECT side = SidebarRect(*cell);
        if (MaxMenuScroll(*cell) > 0 && point.x >= side.right - 10 && point.x < side.right &&
            point.y >= side.top && point.y <= side.bottom) {
            result.area = HitArea::MenuScroll;
            return result;
        }
        if (point.x >= side.right && point.x <= side.right + 10 &&
            point.y >= side.top && point.y <= side.bottom) {
            result.area = HitArea::SidebarDivider;
            return result;
        }
        if (PtInRect(&side, point)) {
            auto entries = MenuCells(*cell);
            int scroll = MenuScrollValue(*cell);
            int topBase = static_cast<int>(side.top) + 4 - scroll;
            for (size_t index = 0; index < entries.size(); ++index) {
                int top = topBase + static_cast<int>(index) * 28;
                RECT item{ side.left + 4, top, side.right - 4, top + 26 };
                if (item.top >= side.bottom) break;
                if (item.bottom <= side.top) continue;
                if (PtInRect(&item, point)) {
                    result.area = HitArea::ChildItem;
                    result.target = store_.Find(entries[index]->id);
                    return result;
                }
            }
            result.area = HitArea::Client;
            return result;
        }
    }
    const GridCell* active = ActiveViewCell(*cell);
    result.target = active ? store_.Find(active->id) : cell;
    if (!result.target) result.target = cell;
    RECT contentArea = ClientRect(*cell);
    if (MaxContentScroll(*cell) > 0 && point.x >= contentArea.right && point.x <= contentArea.right + 8 &&
        point.y >= contentArea.top && point.y <= contentArea.bottom) {
        result.area = HitArea::ContentScroll;
        return result;
    }
    auto viewIt = views_.find(result.target->id);
    if (viewIt != views_.end()) {
        RECT viewport = contentArea;
        if (result.target->viewMode == CellViewMode::Details) viewport.top += 24;
        if (PtInRect(&viewport, point)) {
            size_t total = viewIt->second->files.size();
            for (size_t index = 0; index < total; ++index) {
                RECT rect = FileRect(*cell, result.target->viewMode, index, total);
                if (rect.bottom <= viewport.top || rect.top >= viewport.bottom) continue;
                if (PtInRect(&rect, point)) {
                    result.area = HitArea::File;
                    result.file = index;
                    return result;
                }
            }
        }
    }
    result.area = HitArea::Client;
    return result;
}

void DesktopGrid::SnapResize(GridCell& cell, int& width, int& height) {
    snapXActive_ = false;
    snapYActive_ = false;
    const int threshold = 8;
    int right = cell.rect.left + width;
    int bottom = cell.rect.top + height;
    int bestX = threshold + 1;
    int bestY = threshold + 1;
    auto considerX = [&](int candidate) {
        int delta = candidate - right;
        int distance = delta < 0 ? -delta : delta;
        if (distance <= threshold && distance < bestX) {
            bestX = distance;
            snapX_ = candidate;
            snapXActive_ = true;
        }
    };
    auto considerY = [&](int candidate) {
        int delta = candidate - bottom;
        int distance = delta < 0 ? -delta : delta;
        if (distance <= threshold && distance < bestY) {
            bestY = distance;
            snapY_ = candidate;
            snapYActive_ = true;
        }
    };
    for (GridCell* other : VisibleCells()) {
        if (other->id == cell.id) continue;
        RECT rect = ViewRect(*other);
        considerX(rect.left);
        considerX(rect.right);
        considerX((rect.left + rect.right) / 2);
        considerY(rect.top);
        considerY(rect.bottom);
        considerY((rect.top + rect.bottom) / 2);
    }
    considerX(virtualScreen_.right);
    considerY(virtualScreen_.bottom);
    if (snapXActive_) {
        int candidateWidth = snapX_ - cell.rect.left;
        if (candidateWidth >= 220 && candidateWidth <= virtualScreen_.right - cell.rect.left) width = candidateWidth;
        else snapXActive_ = false;
    }
    if (snapYActive_) {
        int candidateHeight = snapY_ - cell.rect.top;
        if (candidateHeight >= 170 && candidateHeight <= virtualScreen_.bottom - cell.rect.top) height = candidateHeight;
        else snapYActive_ = false;
    }
    if (!snapXActive_) snapX_ = 0;
    if (!snapYActive_) snapY_ = 0;
}

void DesktopGrid::SnapMove(RECT& rect) {
    snapXActive_ = false;
    snapYActive_ = false;
    const int threshold = 8;
    int bestX = threshold + 1;
    int bestY = threshold + 1;
    int adjustX = 0;
    int adjustY = 0;
    auto considerX = [&](int moving, int candidate) {
        int delta = candidate - moving;
        int distance = delta < 0 ? -delta : delta;
        if (distance <= threshold && distance < bestX &&
            rect.left + delta >= virtualScreen_.left && rect.right + delta <= virtualScreen_.right) {
            bestX = distance;
            adjustX = delta;
            snapX_ = candidate;
            snapXActive_ = true;
        }
    };
    auto considerY = [&](int moving, int candidate) {
        int delta = candidate - moving;
        int distance = delta < 0 ? -delta : delta;
        if (distance <= threshold && distance < bestY &&
            rect.top + delta >= virtualScreen_.top && rect.bottom + delta <= virtualScreen_.bottom) {
            bestY = distance;
            adjustY = delta;
            snapY_ = candidate;
            snapYActive_ = true;
        }
    };
    auto testRect = [&](const RECT& target) {
        considerX(rect.left, target.left);
        considerX(rect.left, target.right);
        considerX(rect.right, target.left);
        considerX(rect.right, target.right);
        considerX((rect.left + rect.right) / 2, (target.left + target.right) / 2);
        considerY(rect.top, target.top);
        considerY(rect.top, target.bottom);
        considerY(rect.bottom, target.top);
        considerY(rect.bottom, target.bottom);
        considerY((rect.top + rect.bottom) / 2, (target.top + target.bottom) / 2);
    };
    for (GridCell* other : VisibleCells()) {
        if (other->id == moveCellId_) continue;
        testRect(ViewRect(*other));
    }
    testRect(virtualScreen_);
    if (snapXActive_) {
        rect.left += adjustX;
        rect.right += adjustX;
    } else {
        snapX_ = 0;
    }
    if (snapYActive_) {
        rect.top += adjustY;
        rect.bottom += adjustY;
    } else {
        snapY_ = 0;
    }
}

void DesktopGrid::DrawCell(Gdiplus::Graphics& graphics, const GridCell& cell) {
    RECT view = ViewRect(cell);
    Gdiplus::RectF rect(static_cast<float>(view.left - virtualScreen_.left),
        static_cast<float>(view.top - virtualScreen_.top),
        static_cast<float>(view.right - view.left),
        static_cast<float>(view.bottom - view.top));
    bool selected = selectedCellId_ == cell.id;
    bool drop = dropCellId_ == cell.id ||
        (!dropCellId_.empty() && IsSelfOrDescendant(dropCellId_, cell.id));
    int backgroundAlpha = (100 - store_.BackgroundTransparency()) * 255 / 100;
    Gdiplus::Color backgroundTop = drop ? Gdiplus::Color(backgroundAlpha, 42, 84, 64) : Gdiplus::Color(backgroundAlpha, 44, 46, 52);
    Gdiplus::Color backgroundBottom = drop ? Gdiplus::Color(backgroundAlpha, 29, 65, 49) : Gdiplus::Color(backgroundAlpha, 26, 28, 33);
    DrawObjects& d = *drawObjects_;

    Gdiplus::GraphicsPath path;
    AddRoundRect(path, rect, 12.0f);
    Gdiplus::LinearGradientBrush brush(rect, backgroundTop, backgroundBottom, Gdiplus::LinearGradientModeVertical);
    graphics.FillPath(&brush, &path);
    graphics.SetClip(&path, Gdiplus::CombineModeIntersect);

    if (!cell.folded) {
        graphics.DrawLine(&d.separatorPen, rect.X, rect.Y + 36, rect.GetRight(), rect.Y + 36);
    }

    Gdiplus::RectF titleRect(rect.X + 32, rect.Y + 3, rect.Width - 98, 30);
    graphics.DrawString(cell.name.c_str(), -1, &d.titleFont, titleRect, &d.titleFormat, &d.titleBrush);

    bool titleHover = hoverTitleCellId_ == cell.id;
    if (titleHover) {
        bool children = HasChildren(cell.id);
        if (children && !cell.folded) DrawMenuIcon(graphics, { rect.X + 11, rect.Y + 10, 16, 16 }, cell.collapsed);
        DrawArrow(graphics, { rect.GetRight() - 27, rect.Y + 11, 14, 14 }, cell.folded);
        DrawLock(graphics, { rect.GetRight() - 51, rect.Y + 10, 14, 15 }, cell.locked);
    }

    const GridCell* activeView = ActiveViewCell(cell);
    if (!cell.folded) {
        if (HasChildMenu(cell)) {
            RECT side = SidebarRect(cell);
            Gdiplus::RectF sideRect(static_cast<float>(side.left - virtualScreen_.left),
                static_cast<float>(side.top - virtualScreen_.top),
                static_cast<float>(side.right - side.left),
                static_cast<float>(side.bottom - side.top));
            Gdiplus::GraphicsPath sidePath;
            AddRoundRect(sidePath, sideRect, 8.0f);
            graphics.FillPath(&d.sideBrush, &sidePath);
            bool draggingDivider = sidebarDragId_ == cell.id;
            float dividerX = sideRect.GetRight() + 4.0f;
            graphics.DrawLine(draggingDivider ? &d.dividerActivePen : &d.dividerPen,
                dividerX, rect.Y + 42, dividerX, rect.GetBottom() - 8);

            int rootDepth = Depth(cell);
            auto entries = MenuCells(cell);
            int menuScroll = MenuScrollValue(cell);
            int topBase = static_cast<int>(side.top) + 4 - menuScroll;
            Gdiplus::GraphicsState sideState = graphics.Save();
            graphics.SetClip(&sidePath, Gdiplus::CombineModeIntersect);
            for (size_t index = 0; index < entries.size(); ++index) {
                int top = topBase + static_cast<int>(index) * 28;
                RECT item{ side.left + 4, top, side.right - 4, top + 26 };
                if (item.top >= side.bottom) break;
                if (item.bottom <= side.top) continue;
                const GridCell* entry = entries[index];
                bool active = activeView && activeView->id == entry->id;
                Gdiplus::RectF itemRect(static_cast<float>(item.left - virtualScreen_.left),
                    static_cast<float>(item.top - virtualScreen_.top),
                    static_cast<float>(item.right - item.left),
                    static_cast<float>(item.bottom - item.top));
                if (active) {
                    Gdiplus::GraphicsPath highlightPath;
                    AddRoundRect(highlightPath, itemRect, 6.0f);
                    graphics.FillPath(&d.highlightBrush, &highlightPath);
                }
                int indent = Depth(*entry) - rootDepth;
                if (indent < 0) indent = 0;
                if (indent > 4) indent = 4;
                float textLeft = itemRect.X + 8.0f + indent * 10.0f;
                float textWidth = itemRect.Width - 14.0f - indent * 10.0f;
                if (textWidth < 12.0f) textWidth = 12.0f;
                graphics.DrawString(entry->name.c_str(), -1, &d.menuFont,
                    Gdiplus::RectF(textLeft, itemRect.Y, textWidth, itemRect.Height), &d.nearFormat,
                    active ? &d.menuActiveBrush : &d.menuInactiveBrush);
            }
            if (MaxMenuScroll(cell) > 0) {
                RECT track = MenuScrollTrackRect(cell);
                RECT thumb = MenuScrollThumbRect(cell);
                Gdiplus::RectF trackRect(static_cast<float>(track.left - virtualScreen_.left),
                    static_cast<float>(track.top - virtualScreen_.top),
                    static_cast<float>(track.right - track.left),
                    static_cast<float>(track.bottom - track.top));
                Gdiplus::GraphicsPath trackPath;
                AddRoundRect(trackPath, trackRect, 2.0f);
                graphics.FillPath(&d.trackBrush, &trackPath);
                Gdiplus::RectF thumbRect(static_cast<float>(thumb.left - virtualScreen_.left),
                    static_cast<float>(thumb.top - virtualScreen_.top),
                    static_cast<float>(thumb.right - thumb.left),
                    static_cast<float>(thumb.bottom - thumb.top));
                Gdiplus::GraphicsPath thumbPath;
                AddRoundRect(thumbPath, thumbRect, 2.0f);
                graphics.FillPath(&d.thumbBrush, &thumbPath);
            }
            graphics.Restore(sideState);
        }

        RECT content = ClientRect(cell);
        Gdiplus::RectF contentRect(static_cast<float>(content.left - virtualScreen_.left),
            static_cast<float>(content.top - virtualScreen_.top),
            static_cast<float>(content.right - content.left),
            static_cast<float>(content.bottom - content.top));
        const std::wstring viewId = activeView ? activeView->id : cell.id;
        auto viewIt = views_.find(viewId);
        bool empty = viewIt == views_.end() || viewIt->second->files.empty();
        if (empty) {
            graphics.DrawString(L"拖入文件或文件夹", -1, &d.fileFont, contentRect, &d.centerCenterFormat, &d.hintBrush);
        } else {
            const CellViewMode mode = activeView ? activeView->viewMode : cell.viewMode;
            CellView& cellView = *viewIt->second;
            size_t total = cellView.files.size();
            DetailsColumns detailsColumns{};
            if (mode == CellViewMode::Details && total > 0) {
                detailsColumns = DetailsLayout(content);
                graphics.DrawString(L"名称", -1, &d.fileFont,
                    Gdiplus::RectF(static_cast<float>(detailsColumns.nameLeft - virtualScreen_.left),
                        contentRect.Y, static_cast<float>(detailsColumns.nameWidth), 24.0f),
                    &d.nearFormat, &d.mutedBrush);
                if (detailsColumns.sizeWidth > 0) {
                    graphics.DrawString(L"大小", -1, &d.fileFont,
                        Gdiplus::RectF(static_cast<float>(detailsColumns.sizeLeft - virtualScreen_.left),
                            contentRect.Y, static_cast<float>(detailsColumns.sizeWidth - 8), 24.0f),
                        &d.farFormat, &d.mutedBrush);
                }
                if (detailsColumns.dateWidth > 0) {
                    graphics.DrawString(L"修改日期", -1, &d.fileFont,
                        Gdiplus::RectF(static_cast<float>(detailsColumns.dateLeft - virtualScreen_.left),
                            contentRect.Y, static_cast<float>(detailsColumns.dateWidth - 4), 24.0f),
                        &d.farFormat, &d.mutedBrush);
                }
                graphics.DrawLine(&d.headerLinePen, contentRect.X + 2, contentRect.Y + 23,
                    contentRect.GetRight() - 2, contentRect.Y + 23);
            }
            GridLayout gridLayout = GridLayoutFor(mode);
            const bool previewEnabled = store_.PreviewImagesEnabled();
            const int fileIconSize = FileIconSize(mode);
            auto drawImage = [&](Gdiplus::Image* image, const Gdiplus::RectF& target, bool thumbnail) {
                if (!image) return;
                if (!thumbnail) {
                    graphics.DrawImage(image, target);
                    return;
                }
                float imageWidth = static_cast<float>(image->GetWidth());
                float imageHeight = static_cast<float>(image->GetHeight());
                if (imageWidth <= 0.0f || imageHeight <= 0.0f) return;
                float scale = (std::min)(target.Width / imageWidth, target.Height / imageHeight);
                float width = imageWidth * scale;
                float height = imageHeight * scale;
                graphics.DrawImage(image, Gdiplus::RectF(target.X + (target.Width - width) / 2.0f,
                    target.Y + (target.Height - height) / 2.0f, width, height));
            };
            RECT viewport = content;
            Gdiplus::RectF viewportRect = contentRect;
            if (mode == CellViewMode::Details) {
                viewport.top += 24;
                viewportRect.Y += 24.0f;
                viewportRect.Height = (std::max)(0.0f, viewportRect.Height - 24.0f);
            }
            Gdiplus::GraphicsState contentState = graphics.Save();
            graphics.SetClip(viewportRect, Gdiplus::CombineModeIntersect);
            for (size_t index = 0; index < total; ++index) {
                RECT item = FileRect(cell, mode, index, total);
                if (item.bottom <= viewport.top || item.top >= viewport.bottom) {
                    if (index < cellView.icons.size()) {
                        cellView.icons[index].reset();
                        cellView.iconLoaded[index] = 0;
                    }
                    continue;
                }
                Gdiplus::RectF itemRect(static_cast<float>(item.left - virtualScreen_.left),
                    static_cast<float>(item.top - virtualScreen_.top),
                    static_cast<float>(item.right - item.left),
                    static_cast<float>(item.bottom - item.top));
                if (selected && selectedFile_ == index) {
                    Gdiplus::GraphicsPath selectionPath;
                    AddRoundRect(selectionPath, itemRect, mode == CellViewMode::List || mode == CellViewMode::Details ? 4.0f : 6.0f);
                    graphics.FillPath(&d.selectionBrush, &selectionPath);
                }
                std::shared_ptr<Gdiplus::Bitmap> thumbnail;
                bool usingThumbnail = false;
                Gdiplus::Image* image = nullptr;
                if (index < cellView.icons.size()) {
                    if (!cellView.iconLoaded[index] && showAll_) {
                        cellView.icons[index] = GetIcon(cellView.files[index], fileIconSize);
                        cellView.iconLoaded[index] = 1;
                    }
                    image = cellView.icons[index].get();
                    if (previewEnabled && showAll_ && IsWallpaperImage(cellView.files[index])) {
                        ULONGLONG version = index < cellView.versions.size() ? cellView.versions[index] : 0;
                        thumbnail = FindThumbnail(cellView.files[index], version, fileIconSize);
                        if (thumbnail) {
                            image = thumbnail.get();
                            usingThumbnail = true;
                        } else {
                            RequestThumbnail(cellView.files[index], version, fileIconSize);
                        }
                    }
                }
                std::wstring name = FileName(cellView.files[index]);
                if (mode == CellViewMode::List) {
                    drawImage(image, Gdiplus::RectF(
                        itemRect.X + 6.0f, itemRect.Y + (itemRect.Height - 16.0f) / 2.0f, 16.0f, 16.0f), usingThumbnail);
                    graphics.DrawString(name.c_str(), -1, &d.fileFont,
                        Gdiplus::RectF(itemRect.X + 26.0f, itemRect.Y, itemRect.Width - 30.0f, itemRect.Height),
                        &d.nearFormat, &d.textBrush);
                } else if (mode == CellViewMode::Details) {
                    drawImage(image, Gdiplus::RectF(
                        itemRect.X + 4.0f, itemRect.Y + (itemRect.Height - 16.0f) / 2.0f, 16.0f, 16.0f), usingThumbnail);
                    graphics.DrawString(name.c_str(), -1, &d.fileFont,
                        Gdiplus::RectF(static_cast<float>(detailsColumns.nameLeft - virtualScreen_.left),
                            itemRect.Y, static_cast<float>(detailsColumns.nameWidth), itemRect.Height),
                        &d.nearFormat, &d.textBrush);
                    if (detailsColumns.sizeWidth > 0 && index < cellView.sizes.size() &&
                        !cellView.sizes[index].empty()) {
                        graphics.DrawString(cellView.sizes[index].c_str(), -1, &d.fileFont,
                            Gdiplus::RectF(static_cast<float>(detailsColumns.sizeLeft - virtualScreen_.left),
                                itemRect.Y, static_cast<float>(detailsColumns.sizeWidth - 8), itemRect.Height),
                            &d.farFormat, &d.mutedBrush);
                    }
                    if (detailsColumns.dateWidth > 0 && index < cellView.dates.size() &&
                        !cellView.dates[index].empty()) {
                        graphics.DrawString(cellView.dates[index].c_str(), -1, &d.fileFont,
                            Gdiplus::RectF(static_cast<float>(detailsColumns.dateLeft - virtualScreen_.left),
                                itemRect.Y, static_cast<float>(detailsColumns.dateWidth - 4), itemRect.Height),
                            &d.farFormat, &d.mutedBrush);
                    }
                } else {
                    float iconX = itemRect.X + (itemRect.Width - gridLayout.iconSize) / 2.0f;
                    float iconY = itemRect.Y + gridLayout.iconTop;
                    drawImage(image, Gdiplus::RectF(iconX, iconY,
                        static_cast<float>(gridLayout.iconSize), static_cast<float>(gridLayout.iconSize)), usingThumbnail);
                    graphics.DrawString(name.c_str(), -1, &d.fileFont,
                        Gdiplus::RectF(itemRect.X, itemRect.Y + gridLayout.textTop,
                            itemRect.Width, static_cast<float>(gridLayout.textHeight)),
                        &d.centerNearFormat, &d.textBrush);
                }
            }
            graphics.Restore(contentState);
            if (MaxContentScroll(cell) > 0) {
                RECT track = ContentScrollTrackRect(cell);
                RECT thumb = ContentScrollThumbRect(cell);
                Gdiplus::RectF trackRect(static_cast<float>(track.left - virtualScreen_.left),
                    static_cast<float>(track.top - virtualScreen_.top),
                    static_cast<float>(track.right - track.left),
                    static_cast<float>(track.bottom - track.top));
                Gdiplus::GraphicsPath trackPath;
                AddRoundRect(trackPath, trackRect, 2.0f);
                graphics.FillPath(&d.trackBrush, &trackPath);
                Gdiplus::RectF thumbRect(static_cast<float>(thumb.left - virtualScreen_.left),
                    static_cast<float>(thumb.top - virtualScreen_.top),
                    static_cast<float>(thumb.right - thumb.left),
                    static_cast<float>(thumb.bottom - thumb.top));
                Gdiplus::GraphicsPath thumbPath;
                AddRoundRect(thumbPath, thumbRect, 2.0f);
                graphics.FillPath(&d.thumbBrush, &thumbPath);
            }
        }
    }

    graphics.ResetClip();
    Gdiplus::RectF borderRect(rect.X + 1.5f, rect.Y + 1.5f, rect.Width - 3.0f, rect.Height - 3.0f);
    Gdiplus::GraphicsPath borderPath;
    AddRoundRect(borderPath, borderRect, 10.5f);
    if (selected && !drop) {
        COLORREF borderStart = store_.BorderStart();
        COLORREF borderEnd = store_.BorderEnd();
        Gdiplus::Color startColor(255,
            GetRValue(borderStart), GetGValue(borderStart), GetBValue(borderStart));
        Gdiplus::Color endColor(255,
            GetRValue(borderEnd), GetGValue(borderEnd), GetBValue(borderEnd));
        Gdiplus::LinearGradientBrush focusBrush(borderRect, startColor, endColor,
            Gdiplus::LinearGradientModeForwardDiagonal);
        Gdiplus::Pen borderPen(&focusBrush, 2.0f);
        graphics.DrawPath(&borderPen, &borderPath);
    } else if (drop) {
        graphics.DrawPath(&d.dropBorderPen, &borderPath);
    }

    if (!cell.locked && !cell.folded) {
        for (int index = 0; index < 3; ++index) {
            float offset = static_cast<float>(5 + index * 4);
            graphics.DrawLine(&d.handlePen, rect.GetRight() - offset, rect.GetBottom() - 4,
                rect.GetRight() - 4, rect.GetBottom() - offset);
        }
    }
}

void DesktopGrid::DrawLock(Gdiplus::Graphics& graphics, const Gdiplus::RectF& rect, bool locked) {
    Gdiplus::Color color(235, 235, 235, 235);
    Gdiplus::Pen pen(color, 1.4f);
    Gdiplus::SolidBrush brush(color);
    float bodyTop = rect.Y + rect.Height * 0.45f;
    graphics.FillRectangle(&brush, rect.X + 1, bodyTop, rect.Width - 2, rect.GetBottom() - bodyTop);
    float arcHeight = rect.Height * 0.9f;
    if (locked) {
        graphics.DrawArc(&pen, rect.X + 2, rect.Y, rect.Width - 4, arcHeight, 180, 180);
    } else {
        float arcX = rect.X + 5;
        float arcY = rect.Y - 3;
        float arcWidth = rect.Width - 6;
        graphics.DrawArc(&pen, arcX, arcY, arcWidth, arcHeight, 180, 180);
        float legX = arcX + arcWidth;
        float legTop = arcY + arcHeight / 2.0f;
        graphics.DrawLine(&pen, legX, legTop, legX, bodyTop);
    }
}

void DesktopGrid::DrawArrow(Gdiplus::Graphics& graphics, const Gdiplus::RectF& rect, bool collapsed) {
    Gdiplus::PointF points[3];
    if (collapsed) {
        points[0] = { rect.X + 3, rect.Y + 1 };
        points[1] = { rect.X + 11, rect.Y + rect.Height / 2 };
        points[2] = { rect.X + 3, rect.Y + rect.Height - 1 };
    } else {
        points[0] = { rect.X + 1, rect.Y + 4 };
        points[1] = { rect.X + rect.Width - 1, rect.Y + 4 };
        points[2] = { rect.X + rect.Width / 2, rect.Y + 12 };
    }
    Gdiplus::SolidBrush brush(Gdiplus::Color(230, 230, 230, 230));
    graphics.FillPolygon(&brush, points, 3);
}

void DesktopGrid::DrawMenuIcon(Gdiplus::Graphics& graphics, const Gdiplus::RectF& rect, bool collapsed) {
    (void)collapsed;
    Gdiplus::Pen pen(Gdiplus::Color(230, 230, 230, 230), 1.7f);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    float left = rect.X + 1.0f;
    float right = rect.GetRight() - 1.0f;
    for (int index = 0; index < 3; ++index) {
        float y = rect.Y + 3.0f + index * 5.0f;
        graphics.DrawLine(&pen, left, y, right, y);
    }
}

void DesktopGrid::NewCell(const std::wstring& parentId) {
    GridCell cell;
    cell.name = store_.NextCellName(L"new_grid");
    if (!parentId.empty()) {
        GridCell* parent = store_.Find(parentId);
        if (!parent) return;
        cell.parentId = parentId;
        cell.rect = parent->rect;
        parent->collapsed = false;
        parent->folded = false;
        GridCell* top = parent;
        std::set<std::wstring> seen;
        while (!top->parentId.empty() && seen.insert(top->id).second) {
            GridCell* ancestor = store_.Find(top->parentId);
            if (!ancestor) break;
            top = ancestor;
        }
        top->collapsed = false;
        top->folded = false;
    } else {
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        int offset = static_cast<int>((store_.Cells().size() % 8) * 24);
        cell.rect = { work.left + 60 + offset, work.top + 60 + offset,
            work.left + 480 + offset, work.top + 360 + offset };
    }
    int width = cell.rect.right - cell.rect.left;
    int height = cell.rect.bottom - cell.rect.top;
    if (cell.rect.left < virtualScreen_.left) cell.rect.left = virtualScreen_.left;
    if (cell.rect.top < virtualScreen_.top) cell.rect.top = virtualScreen_.top;
    if (cell.rect.right > virtualScreen_.right) cell.rect.left = virtualScreen_.right - width;
    if (cell.rect.bottom > virtualScreen_.bottom) cell.rect.top = virtualScreen_.bottom - height;
    cell.rect.right = cell.rect.left + width;
    cell.rect.bottom = cell.rect.top + height;
    if (!store_.CreateCell(cell, parentId)) {
        MessageBoxW(window_, L"创建格子文件夹失败。", L"格子收纳", MB_OK | MB_ICONWARNING);
        return;
    }
    StartWatcher(cell);
    RefreshCell(cell.id);
    selectedCellId_ = cell.id;
    selectedFile_ = static_cast<size_t>(-1);
    Redraw();
    RenameCell(cell.id);
}

void DesktopGrid::StartDrawCell() {
    if (!window_) return;
    if (!started_) StartGrid();
    if (!started_ || !surface_) return;
    drawingCell_ = true;
    drawDragging_ = false;
    drawStart_ = {};
    drawEnd_ = {};
    snapXActive_ = false;
    snapYActive_ = false;
    snapX_ = 0;
    snapY_ = 0;
    suppressRightClickUntil_ = 0;
    showAll_ = true;
    ShowWindow(window_, SW_SHOWNOACTIVATE);
    SetWindowPos(window_, HWND_TOP, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    Redraw();
    SetCursor(LoadCursorW(nullptr, IDC_CROSS));
}

void DesktopGrid::CancelDrawCell() {
    if (!drawingCell_ && !drawDragging_) return;
    drawingCell_ = false;
    drawDragging_ = false;
    drawStart_ = {};
    drawEnd_ = {};
    snapXActive_ = false;
    snapYActive_ = false;
    snapX_ = 0;
    snapY_ = 0;
    if (window_ && GetCapture() == window_) ReleaseCapture();
    Redraw();
    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
}

RECT DesktopGrid::DrawRect() {
    int rawX = (std::max)(static_cast<int>(virtualScreen_.left),
        (std::min)(static_cast<int>(virtualScreen_.right), static_cast<int>(drawEnd_.x)));
    int rawY = (std::max)(static_cast<int>(virtualScreen_.top),
        (std::min)(static_cast<int>(virtualScreen_.bottom), static_cast<int>(drawEnd_.y)));
    int endX = rawX;
    int endY = rawY;
    snapXActive_ = false;
    snapYActive_ = false;
    snapX_ = 0;
    snapY_ = 0;
    if (drawDragging_) {
        const int threshold = 8;
        int bestX = threshold + 1;
        int bestY = threshold + 1;
        auto considerX = [&](int candidate) {
            int delta = candidate - rawX;
            int distance = delta < 0 ? -delta : delta;
            if (distance <= threshold && distance < bestX) {
                int width = candidate - drawStart_.x;
                if (width < 0) width = -width;
                if (width >= 20) {
                    bestX = distance;
                    endX = candidate;
                    snapX_ = candidate;
                    snapXActive_ = true;
                }
            }
        };
        auto considerY = [&](int candidate) {
            int delta = candidate - rawY;
            int distance = delta < 0 ? -delta : delta;
            if (distance <= threshold && distance < bestY) {
                int height = candidate - drawStart_.y;
                if (height < 0) height = -height;
                if (height >= 20) {
                    bestY = distance;
                    endY = candidate;
                    snapY_ = candidate;
                    snapYActive_ = true;
                }
            }
        };
        for (GridCell* other : VisibleCells()) {
            RECT rect = ViewRect(*other);
            considerX(rect.left);
            considerX(rect.right);
            considerX((rect.left + rect.right) / 2);
            considerY(rect.top);
            considerY(rect.bottom);
            considerY((rect.top + rect.bottom) / 2);
        }
        considerX(virtualScreen_.left);
        considerX(virtualScreen_.right);
        considerX((virtualScreen_.left + virtualScreen_.right) / 2);
        considerY(virtualScreen_.top);
        considerY(virtualScreen_.bottom);
        considerY((virtualScreen_.top + virtualScreen_.bottom) / 2);
    }
    int startX = static_cast<int>(drawStart_.x);
    int startY = static_cast<int>(drawStart_.y);
    int left = (std::min)(startX, endX);
    int top = (std::min)(startY, endY);
    int right = (std::max)(startX, endX);
    int bottom = (std::max)(startY, endY);
    left = (std::max)(static_cast<int>(virtualScreen_.left), left);
    top = (std::max)(static_cast<int>(virtualScreen_.top), top);
    right = (std::min)(static_cast<int>(virtualScreen_.right), right);
    bottom = (std::min)(static_cast<int>(virtualScreen_.bottom), bottom);
    RECT rect{ left, top, right, bottom };
    return rect;
}

void DesktopGrid::FinishDrawCell() {
    if (!drawDragging_) return;
    RECT rect = DrawRect();
    drawDragging_ = false;
    if (window_ && GetCapture() == window_) ReleaseCapture();
    snapXActive_ = false;
    snapYActive_ = false;
    snapX_ = 0;
    snapY_ = 0;
    int drawWidth = rect.right - rect.left;
    int drawHeight = rect.bottom - rect.top;
    if (drawWidth < 20 || drawHeight < 20) {
        CancelDrawCell();
        return;
    }
    int virtualWidth = virtualScreen_.right - virtualScreen_.left;
    int virtualHeight = virtualScreen_.bottom - virtualScreen_.top;
    int width = (std::min)((std::max)(220, drawWidth), virtualWidth);
    int height = (std::min)((std::max)(170, drawHeight), virtualHeight);
    if (rect.left + width > virtualScreen_.right) rect.left = virtualScreen_.right - width;
    if (rect.top + height > virtualScreen_.bottom) rect.top = virtualScreen_.bottom - height;
    if (rect.left < virtualScreen_.left) rect.left = virtualScreen_.left;
    if (rect.top < virtualScreen_.top) rect.top = virtualScreen_.top;
    rect.right = rect.left + width;
    rect.bottom = rect.top + height;
    GridCell cell;
    cell.name = store_.NextCellName(L"new_grid");
    cell.rect = rect;
    if (!store_.CreateCell(cell)) {
        MessageBoxW(window_, L"创建格子文件夹失败。", L"格子收纳", MB_OK | MB_ICONWARNING);
        CancelDrawCell();
        return;
    }
    drawingCell_ = false;
    drawStart_ = {};
    drawEnd_ = {};
    StartWatcher(cell);
    RefreshCell(cell.id);
    selectedCellId_ = cell.id;
    selectedFile_ = static_cast<size_t>(-1);
    Redraw();
    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
    RenameCell(cell.id);
}

void DesktopGrid::RenameCell(const std::wstring& id) {
    GridCell* cell = store_.Find(id);
    if (!cell || (cell->locked && renameFilePath_.empty())) return;
    if (renameEdit_) FinishInlineRename(true);

    const GridCell* root = cell;
    while (!root->parentId.empty()) {
        const GridCell* parent = store_.Find(root->parentId);
        if (!parent || parent == root) break;
        root = parent;
    }

    RECT editRect{};
    int fontPx = 14;
    std::wstring text = cell->name;
    if (!renameFilePath_.empty()) {
        size_t total = 0;
        auto view = views_.find(cell->id);
        if (view != views_.end()) total = view->second->files.size();
        RECT item = FileRect(*cell, cell->viewMode, renameFile_, total);
        if (cell->viewMode == CellViewMode::List || cell->viewMode == CellViewMode::Details) {
            editRect = { item.left + 24, item.top, item.left + 200, item.bottom };
        } else {
            GridLayout layout = GridLayoutFor(cell->viewMode);
            int width = (std::max)(100, static_cast<int>(item.right - item.left));
            int left = (item.left + item.right - width) / 2;
            int top = item.top + layout.textTop - 2;
            editRect = { left, top, left + width, top + 22 };
        }
        text = FileName(renameFilePath_);
        fontPx = 11;
    } else if (root != cell && HasChildMenu(*root)) {
        auto entries = MenuCells(*root);
        size_t index = entries.size();
        for (size_t i = 0; i < entries.size(); ++i) {
            if (entries[i]->id == cell->id) { index = i; break; }
        }
        if (index < entries.size()) {
            RECT side = SidebarRect(*root);
            int topWithoutScroll = static_cast<int>(side.top) + 4 + static_cast<int>(index) * 28;
            int maxScroll = MaxMenuScroll(*root);
            int scroll = MenuScrollValue(*root);
            int minTop = static_cast<int>(side.top) + 4;
            int maxTop = static_cast<int>(side.bottom) - 4 - 26;
            if (topWithoutScroll - scroll < minTop) scroll = topWithoutScroll - minTop;
            else if (topWithoutScroll - scroll > maxTop) scroll = topWithoutScroll - maxTop;
            scroll = (std::max)(0, (std::min)(scroll, maxScroll));
            if (scroll != MenuScrollValue(*root)) {
                menuScroll_[root->id] = scroll;
                Redraw();
            }
            RECT item = MenuItemRect(*root, index);
            int indent = Depth(*cell) - Depth(*root);
            if (indent < 0) indent = 0;
            if (indent > 4) indent = 4;
            int textLeft = static_cast<int>(item.left) + 8 + indent * 10;
            int textWidth = static_cast<int>(item.right - item.left) - 14 - indent * 10;
            if (textWidth < 60) textWidth = 60;
            int width = (std::max)(96, TextPixelWidth(cell->name, 12) + 24);
            width = (std::min)(width, textWidth);
            int height = 22;
            int top = static_cast<int>(item.top) + (static_cast<int>(item.bottom - item.top) - height) / 2;
            editRect = { textLeft, top, textLeft + width, top + height };
            fontPx = 12;
        }
    }
    if (editRect.right <= editRect.left) {
        RECT view = ViewRect(*root);
        int left = static_cast<int>(view.left) + 32;
        int maxWidth = static_cast<int>(view.right - view.left) - 98;
        if (maxWidth < 80) maxWidth = 80;
        int width = (std::max)(100, TextPixelWidth(cell->name, 14) + 28);
        width = (std::min)(width, maxWidth);
        int height = 28;
        int top = static_cast<int>(view.top) + 4;
        editRect = { left, top, left + width, top + height };
        fontPx = 14;
    }

    if (renameEditFont_) {
        DeleteObject(renameEditFont_);
        renameEditFont_ = nullptr;
    }
    renameEditFont_ = CreateFontW(-fontPx, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    if (!renameEditBrush_) renameEditBrush_ = CreateSolidBrush(RGB(58, 61, 70));
    renameCellId_ = id;
    renameEdit_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"EDIT", text.c_str(),
        WS_POPUP | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
        editRect.left, editRect.top, editRect.right - editRect.left, editRect.bottom - editRect.top,
        window_, nullptr, instance_, nullptr);
    if (!renameEdit_) {
        renameCellId_.clear();
        renameFilePath_.clear();
        if (renameEditFont_) {
            DeleteObject(renameEditFont_);
            renameEditFont_ = nullptr;
        }
        return;
    }
    SetWindowLongPtrW(renameEdit_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    renameEditProc_ = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(renameEdit_, GWLP_WNDPROC,
        reinterpret_cast<LONG_PTR>(&DesktopGrid::RenameEditProc)));
    if (renameEditFont_) SendMessageW(renameEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(renameEditFont_), FALSE);
    ShowWindow(renameEdit_, SW_SHOW);
    SetWindowPos(renameEdit_, HWND_TOPMOST, editRect.left, editRect.top,
        editRect.right - editRect.left, editRect.bottom - editRect.top, SWP_SHOWWINDOW);
    DWORD foregroundThread = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
    DWORD currentThread = GetCurrentThreadId();
    bool attached = foregroundThread && foregroundThread != currentThread &&
        AttachThreadInput(currentThread, foregroundThread, TRUE);
    SetForegroundWindow(renameEdit_);
    SetFocus(renameEdit_);
    if (attached) AttachThreadInput(currentThread, foregroundThread, FALSE);
    SendMessageW(renameEdit_, EM_SETSEL, 0, -1);
}

void DesktopGrid::FinishInlineRename(bool commit) {
    if (!renameEdit_) return;
    HWND edit = renameEdit_;
    std::wstring id = renameCellId_;
    std::wstring filePath = renameFilePath_;
    std::wstring text;
    if (commit && IsWindow(edit)) {
        int length = GetWindowTextLengthW(edit);
        if (length > 0) {
            text.resize(static_cast<size_t>(length) + 1);
            GetWindowTextW(edit, text.data(), length + 1);
            text.resize(static_cast<size_t>(length));
        }
    }
    renameEdit_ = nullptr;
    renameCellId_.clear();
    renameFilePath_.clear();
    if (IsWindow(edit)) {
        if (renameEditProc_) {
            SetWindowLongPtrW(edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(renameEditProc_));
            renameEditProc_ = nullptr;
        }
        SetWindowLongPtrW(edit, GWLP_USERDATA, 0);
        DestroyWindow(edit);
    }
    if (renameEditFont_) {
        DeleteObject(renameEditFont_);
        renameEditFont_ = nullptr;
    }
    GridCell* cell = store_.Find(id);
    if (!filePath.empty()) {
        if (commit && cell && text != FileName(filePath)) {
            std::wstring target = cell->folder + L"\\" + text;
            if (!LayoutStore::IsValidName(text)) {
                MessageBoxW(window_, L"文件名不能为空，且不能包含 \\ / : * ? \" < > |。", L"格子收纳", MB_OK | MB_ICONWARNING);
            } else if (PathExists(target) && LowerCopy(target) != LowerCopy(filePath)) {
                MessageBoxW(window_, L"此位置已存在同名文件。", L"格子收纳", MB_OK | MB_ICONWARNING);
            } else if (!MoveFileExW(filePath.c_str(), target.c_str(), 0)) {
                MessageBoxW(window_, (L"重命名失败：" + ErrorText(GetLastError())).c_str(), L"格子收纳", MB_OK | MB_ICONWARNING);
            }
        }
        if (cell) RefreshCell(id);
        Redraw();
        return;
    }
    if (!commit || !cell || cell->locked) {
        Redraw();
        return;
    }
    if (text == cell->name || !LayoutStore::IsValidName(text)) {
        Redraw();
        return;
    }
    std::wstring error;
    if (!store_.RenameCell(id, text, error)) {
        Redraw();
        MessageBoxW(window_, (L"重命名失败：" + error).c_str(), L"格子收纳", MB_OK | MB_ICONWARNING);
        return;
    }
    StartWatcher(*cell);
    RefreshCell(id);
    if (IsWallpaperAffected(id)) RebuildWallpaper();
    Redraw();
}

LRESULT CALLBACK DesktopGrid::RenameEditProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* app = reinterpret_cast<DesktopGrid*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_KEYDOWN && app && app->window_ && app->renameEdit_ == window) {
        if (wParam == VK_RETURN) {
            PostMessageW(app->window_, WM_FINISH_RENAME, 1, 0);
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            PostMessageW(app->window_, WM_FINISH_RENAME, 0, 0);
            return 0;
        }
    }
    if (message == WM_CHAR && (wParam == L'\r' || wParam == L'\n' || wParam == 27)) return 0;
    if (message == WM_KILLFOCUS && app && app->window_ && app->renameEdit_ == window) {
        PostMessageW(app->window_, WM_FINISH_RENAME, 1, 0);
        return 0;
    }
    WNDPROC proc = app && app->renameEditProc_ ? app->renameEditProc_ : DefWindowProcW;
    return CallWindowProcW(proc, window, message, wParam, lParam);
}

void DesktopGrid::CollectDescendants(const std::wstring& id, std::vector<std::wstring>& ids) const {
    for (const auto& cell : store_.Cells()) {
        if (cell.parentId == id) {
            ids.push_back(cell.id);
            CollectDescendants(cell.id, ids);
        }
    }
}

void DesktopGrid::DeleteCell(const std::wstring& id) {
    GridCell* cell = store_.Find(id);
    if (!cell || cell->locked) return;
    std::vector<std::wstring> ids{ id };
    CollectDescendants(id, ids);
    bool wallpaperChanged = false;
    for (const auto& item : ids) {
        GridCell* removing = store_.Find(item);
        if (removing && removing->locked) {
            MessageBoxW(window_, L"子格子中有锁定格子，请先解锁。", L"格子收纳", MB_OK | MB_ICONWARNING);
            return;
        }
        if (removing && removing->wallpaper) wallpaperChanged = true;
    }
    int answer = MessageBoxW(window_,
        L"只删除格子配置，文件会保留。\n\n是：同时删除空文件夹\n否：保留所有文件夹\n取消：不删除",
        L"删除格子", MB_YESNOCANCEL | MB_ICONWARNING);
    if (answer == IDCANCEL) return;
    if (!store_.DeleteCells(ids, answer == IDYES)) {
        MessageBoxW(window_, L"删除配置失败。", L"格子收纳", MB_OK | MB_ICONWARNING);
        return;
    }
    for (const auto& item : ids) {
        StopWatcher(item);
        ClearView(item);
        activeViews_.erase(item);
    }
    for (auto it = activeViews_.begin(); it != activeViews_.end();) {
        if (std::find(ids.begin(), ids.end(), it->second) != ids.end()) it = activeViews_.erase(it);
        else ++it;
    }
    if (std::find(ids.begin(), ids.end(), selectedCellId_) != ids.end()) {
        selectedCellId_.clear();
        selectedFile_ = static_cast<size_t>(-1);
    }
    for (const auto& item : ids) {
        menuScroll_.erase(item);
        contentScroll_.erase(item);
        if (sidebarDragId_ == item) sidebarDragId_.clear();
        if (menuScrollDragId_ == item) menuScrollDragId_.clear();
        if (contentScrollDragId_ == item) contentScrollDragId_.clear();
        if (contextViewCellId_ == item) contextViewCellId_.clear();
        if (lastWallpaperCellId_ == item) lastWallpaperCellId_.clear();
    }
    if (wallpaperChanged) RebuildWallpaper();
    Redraw();
}

void DesktopGrid::ToggleLock(const std::wstring& id) {
    GridCell* cell = store_.Find(id);
    if (!cell) return;
    cell->locked = !cell->locked;
    store_.Save();
    Redraw();
}

void DesktopGrid::ToggleCollapse(const std::wstring& id) {
    GridCell* cell = store_.Find(id);
    if (!cell || !HasChildren(id)) return;
    cell->collapsed = !cell->collapsed;
    store_.Save();
    Redraw();
}

void DesktopGrid::ToggleFold(const std::wstring& id) {
    GridCell* cell = store_.Find(id);
    if (!cell) return;
    cell->folded = !cell->folded;
    store_.Save();
    Redraw();
}

void DesktopGrid::ChooseBorderColors() {
    WNDCLASSEXW dialogClass{};
    dialogClass.cbSize = sizeof(dialogClass);
    dialogClass.lpfnWndProc = &BorderDialogProc;
    dialogClass.hInstance = instance_;
    dialogClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    dialogClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    dialogClass.lpszClassName = L"DeskIconToolBorderDialog";
    if (!GetClassInfoExW(instance_, dialogClass.lpszClassName, &dialogClass)) RegisterClassExW(&dialogClass);

    BorderDialogContext context;
    context.startColor = store_.BorderStart();
    context.endColor = store_.BorderEnd();
    context.backgroundTransparency = store_.BackgroundTransparency();
    RECT owner{};
    GetWindowRect(window_, &owner);
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_TOPMOST;
    RECT windowRect{ 0, 0, 360, 230 };
    AdjustWindowRectEx(&windowRect, style, FALSE, exStyle);
    int width = windowRect.right - windowRect.left;
    int height = windowRect.bottom - windowRect.top;
    int x = owner.left + (owner.right - owner.left - width) / 2;
    int y = owner.top + (owner.bottom - owner.top - height) / 2;
    HWND dialog = CreateWindowExW(exStyle, dialogClass.lpszClassName,
        L"修改边框颜色/格子背景透明度", style, x, y, width, height,
        window_, nullptr, instance_, &context);
    if (!dialog) return;

    CreateWindowExW(0, L"STATIC", L"渐变起始颜色：", WS_CHILD | WS_VISIBLE,
        20, 24, 96, 22, dialog, nullptr, instance_, nullptr);
    HWND startButton = CreateWindowExW(0, L"BUTTON", BorderColorLabel(context.startColor).c_str(),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 120, 20, 130, 28, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BORDER_START_COLOR)), instance_, nullptr);

    CreateWindowExW(0, L"STATIC", L"渐变结束颜色：", WS_CHILD | WS_VISIBLE,
        20, 64, 96, 22, dialog, nullptr, instance_, nullptr);
    CreateWindowExW(0, L"BUTTON", BorderColorLabel(context.endColor).c_str(),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 120, 60, 130, 28, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BORDER_END_COLOR)), instance_, nullptr);

    CreateWindowExW(0, L"STATIC", L"格子背景透明度(0-100)：", WS_CHILD | WS_VISIBLE,
        20, 104, 140, 22, dialog, nullptr, instance_, nullptr);
    std::wstring transparencyText = std::to_wstring(context.backgroundTransparency);
    CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", transparencyText.c_str(),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL, 162, 100, 60, 24, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BACKGROUND_TRANSPARENCY)), instance_, nullptr);

    CreateWindowExW(0, L"STATIC", L"格子背景透明度对所有格子生效，0 为不透明，100 为全透明。",
        WS_CHILD | WS_VISIBLE, 20, 136, width - 40, 40, dialog, nullptr, instance_, nullptr);
    CreateWindowExW(0, L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        180, 180, 78, 30, dialog, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)), instance_, nullptr);
    CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        264, 180, 78, 30, dialog, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)), instance_, nullptr);

    HFONT font = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_ROMAN, L"宋体");
    if (font) EnumChildWindows(dialog, &ApplyDialogFont, reinterpret_cast<LPARAM>(font));

    EnableWindow(window_, FALSE);
    ShowWindow(dialog, SW_SHOW);
    UpdateWindow(dialog);
    SetFocus(startButton);

    MSG message{};
    while (IsWindow(dialog) && GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dialog, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (IsWindow(dialog)) DestroyWindow(dialog);
    if (font) DeleteObject(font);
    EnableWindow(window_, TRUE);
    SetForegroundWindow(window_);
    if (!context.confirmed) return;
    store_.SetBorderColors(context.startColor, context.endColor);
    store_.SetBackgroundTransparency(context.backgroundTransparency);
    std::wstring error;
    if (!store_.SaveConfig(error)) {
        MessageBoxW(window_, (L"保存配置失败：" + error).c_str(), L"格子收纳", MB_OK | MB_ICONWARNING);
    }
    Redraw();
}

void DesktopGrid::ShowGridMenu(POINT point) {
    HitResult hit = HitTest(point);
    GridCell* cell = hit.cell;
    GridCell* target = hit.target ? hit.target : cell;
    GridCell* viewCell = target ? target : cell;
    contextCellId_ = target ? target->id : std::wstring{};
    contextViewCellId_ = viewCell ? viewCell->id : std::wstring{};
    contextViewUniform_ = cell && viewCell && viewCell->id == cell->id && HasChildren(cell->id);
    bool inContent = false;
    if (cell) {
        RECT contentArea = ClientRect(*cell);
        inContent = hit.area == HitArea::ContentScroll || PtInRect(&contentArea, point);
        if (inContent) contextViewUniform_ = false;
    }
    contextFile_ = hit.file;
    bool activateChild = false;
    if (cell) {
        size_t file = hit.file;
        if (hit.area == HitArea::ChildItem && hit.target) {
            const GridCell* active = ActiveViewCell(*cell);
            if (!active || active->id != hit.target->id) {
                SelectActiveView(cell->id, hit.target->id);
                activateChild = true;
            }
            file = static_cast<size_t>(-1);
        }
        bool changed = activateChild || selectedCellId_ != cell->id || selectedFile_ != file;
        selectedCellId_ = cell->id;
        selectedFile_ = file;
        if (changed) Redraw();
    }

    if (target && contextFile_ != static_cast<size_t>(-1)) {
        auto view = views_.find(target->id);
        if (view != views_.end() && contextFile_ < view->second->files.size()) {
            ShowFileMenu(view->second->files[contextFile_], point);
            return;
        }
        contextFile_ = static_cast<size_t>(-1);
    }

    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    if (target) {
        if (inContent) {
            AppendMenuW(menu, MF_STRING | (IsClipboardFormatAvailable(CF_HDROP) ? 0 : MF_GRAYED), CMD_PASTE, L"粘贴");
            HMENU newMenu = CreatePopupMenu();
            if (newMenu) {
                AppendMenuW(newMenu, MF_STRING, CMD_NEW_FOLDER, L"文件夹");
                AppendMenuW(newMenu, MF_STRING, CMD_NEW_TEXT, L"文本文档");
                AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(newMenu), L"新建");
            }
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        } else {
            AppendMenuW(menu, MF_STRING, CMD_NEW_CHILD, L"新建子格子");
            AppendMenuW(menu, MF_STRING, CMD_OPEN_FOLDER, L"打开格子文件夹");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            if (target->wallpaper) {
                HMENU wallpaperMenu = CreatePopupMenu();
                if (wallpaperMenu) {
                    HMENU playMenu = CreatePopupMenu();
                    if (playMenu) {
                        AppendMenuW(playMenu, MF_STRING |
                            (target->wallpaperMode == WallpaperMode::Sequential ? MF_CHECKED : 0),
                            CMD_WALLPAPER_SEQ, L"顺序播放");
                        AppendMenuW(playMenu, MF_STRING |
                            (target->wallpaperMode == WallpaperMode::Random ? MF_CHECKED : 0),
                            CMD_WALLPAPER_RANDOM, L"随机播放");
                        AppendMenuW(playMenu, MF_STRING |
                            (target->wallpaperMode == WallpaperMode::Fixed ? MF_CHECKED : 0),
                            CMD_WALLPAPER_FIXED, L"固定播放");
                        AppendMenuW(wallpaperMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(playMenu), L"播放方式");
                    }
                    AppendMenuW(wallpaperMenu, MF_STRING, CMD_WALLPAPER_INTERVAL,
                        (L"播放间隔(" + std::to_wstring(store_.WallpaperIntervalMinutes()) + L"分钟)...").c_str());
                    AppendMenuW(wallpaperMenu, MF_SEPARATOR, 0, nullptr);
                    AppendMenuW(wallpaperMenu, MF_STRING, CMD_WALLPAPER_PREV, L"上一个");
                    AppendMenuW(wallpaperMenu, MF_STRING, CMD_WALLPAPER_NEXT, L"下一个");
                    AppendMenuW(wallpaperMenu, MF_STRING, CMD_WALLPAPER_REFRESH, L"壁纸刷新");
                    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(wallpaperMenu), L"壁纸");
                }
                AppendMenuW(menu, MF_STRING, CMD_WALLPAPER_CANCEL, L"取消壁纸文件夹");
            } else {
                AppendMenuW(menu, MF_STRING, CMD_WALLPAPER_SET, L"设为壁纸文件夹");
            }
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        }
        HMENU viewMenu = CreatePopupMenu();
        if (viewMenu) {
            struct ViewOption {
                UINT command;
                const wchar_t* label;
                CellViewMode mode;
            };
            const ViewOption options[] = {
                { CMD_VIEW_LARGE, L"大图标", CellViewMode::LargeIcon },
                { CMD_VIEW_MEDIUM, L"中等图标", CellViewMode::MediumIcon },
                { CMD_VIEW_SMALL, L"小图标", CellViewMode::SmallIcon },
                { CMD_VIEW_LIST, L"列表", CellViewMode::List },
                { CMD_VIEW_DETAILS, L"详细信息", CellViewMode::Details },
            };
            for (const auto& option : options) {
                AppendMenuW(viewMenu, MF_STRING |
                    (viewCell && viewCell->viewMode == option.mode ? MF_CHECKED : 0),
                    option.command, option.label);
            }
            AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(viewMenu),contextViewUniform_ ? L"查看(所有子格)" : L"查看(当前格)");
        }
        HMENU sortMenu = CreatePopupMenu();
        if (sortMenu && viewCell) {
            struct SortOption {
                UINT command;
                const wchar_t* label;
                CellSortMode mode;
            };
            const SortOption sortOptions[] = {
                { CMD_SORT_NAME, L"名称", CellSortMode::Name },
                { CMD_SORT_DATE, L"修改日期", CellSortMode::ModifiedDate },
                { CMD_SORT_TYPE, L"类型", CellSortMode::Type },
                { CMD_SORT_SIZE, L"大小", CellSortMode::Size },
            };
            for (const auto& option : sortOptions) {
                AppendMenuW(sortMenu, MF_STRING |
                    (viewCell->sortMode == option.mode ? MF_CHECKED : 0),
                    option.command, option.label);
            }
            AppendMenuW(sortMenu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(sortMenu, MF_STRING | (viewCell->sortAscending ? MF_CHECKED : 0),
                CMD_SORT_ASCENDING, L"递增");
            AppendMenuW(sortMenu, MF_STRING | (!viewCell->sortAscending ? MF_CHECKED : 0),
                CMD_SORT_DESCENDING, L"递减");
            AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sortMenu),
                contextViewUniform_ ? L"排序方式(所有子格)" : L"排序方式(当前格)");
        }
        AppendMenuW(menu, MF_STRING, CMD_REFRESH, L"刷新");
        if (inContent) {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING, CMD_PROPERTIES, L"属性");
        } else {
            if (cell && HasChildren(cell->id)) {
                AppendMenuW(menu, MF_STRING, CMD_TOGGLE_COLLAPSE,
                    cell->collapsed ? L"展开菜单栏" : L"折叠菜单栏");
            }
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING | (target->locked ? MF_CHECKED : 0), CMD_TOGGLE_LOCK,
                target->locked ? L"解锁格子" : L"锁定格子");
            AppendMenuW(menu, MF_STRING | (target->locked ? MF_GRAYED : 0), CMD_RENAME, L"重命名格子");
            AppendMenuW(menu, MF_STRING | (target->locked ? MF_GRAYED : 0), CMD_DELETE, L"删除格子");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING, CMD_HIDE_CELL, L"隐藏");
            AppendMenuW(menu, MF_STRING, CMD_HIDE_OTHER_CELLS, L"隐藏其他窗口");
        }
    } else {
        AppendMenuW(menu, MF_STRING, CMD_NEW_TOP, L"新建格子");
        AppendMenuW(menu, MF_STRING, CMD_OPEN_ROOT, L"打开格子根目录");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, CMD_REFRESH, L"刷新");
    }
    SetForegroundWindow(window_);
    UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, window_, nullptr);
    DestroyMenu(menu);
    PostMessageW(window_, WM_NULL, 0, 0);
    if (command) OnCommand(command);
}

void DesktopGrid::ShowFileMenu(const std::wstring& path, POINT point) {
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(path.c_str());
    if (!pidl) return;
    IShellFolder* folder = nullptr;
    PCUITEMID_CHILD child = nullptr;
    HRESULT hr = SHBindToParent(pidl, IID_IShellFolder, reinterpret_cast<void**>(&folder), &child);
    if (FAILED(hr) || !folder) {
        ILFree(pidl);
        return;
    }
    IContextMenu* contextMenu = nullptr;
    LPCITEMIDLIST children[] = { child };
    hr = folder->GetUIObjectOf(window_, 1, children, IID_IContextMenu, nullptr,
        reinterpret_cast<void**>(&contextMenu));
    HMENU menu = CreatePopupMenu();
    if (SUCCEEDED(hr) && contextMenu && menu) {
        IContextMenu3* menu3 = nullptr;
        IContextMenu2* menu2 = nullptr;
        if (SUCCEEDED(contextMenu->QueryInterface(IID_IContextMenu3, reinterpret_cast<void**>(&menu3))) && menu3) {
            shellMenu3_ = menu3;
        } else if (SUCCEEDED(contextMenu->QueryInterface(IID_IContextMenu2, reinterpret_cast<void**>(&menu2))) && menu2) {
            shellMenu2_ = menu2;
        }
        const UINT idCmdFirst = 1;
        const UINT idCmdLast = 0x7FFF;
        hr = contextMenu->QueryContextMenu(menu, 0, idCmdFirst, idCmdLast, CMF_NORMAL | CMF_EXPLORE);
        if (SUCCEEDED(hr)) {
            SetForegroundWindow(window_);
            UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, window_, nullptr);
            PostMessageW(window_, WM_NULL, 0, 0);
            if (command >= idCmdFirst && command <= idCmdLast) {
                CMINVOKECOMMANDINFOEX info{};
                info.cbSize = sizeof(info);
                info.fMask = CMIC_MASK_ASYNCOK;
                info.hwnd = window_;
                info.lpVerb = reinterpret_cast<LPCSTR>(static_cast<ULONG_PTR>(command - idCmdFirst));
                info.nShow = SW_SHOWNORMAL;
                contextMenu->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&info));
            }
        }
        shellMenu2_ = nullptr;
        shellMenu3_ = nullptr;
        if (menu3) menu3->Release();
        if (menu2) menu2->Release();
    }
    if (menu) DestroyMenu(menu);
    if (contextMenu) contextMenu->Release();
    folder->Release();
    ILFree(pidl);
}

void DesktopGrid::HandleFileKey(WPARAM key) {
    if (key == FILE_KEY_PASTE) {
        if (auto* cell = store_.Find(keyViewId_)) PasteToFolder(cell->folder);
        return;
    }
    auto view = views_.find(keyViewId_);
    if (view == views_.end() || !PathExists(keyPath_)) return;
    std::wstring path = keyPath_;
    if (key == FILE_KEY_RENAME) {
        auto it = std::find(view->second->files.begin(), view->second->files.end(), path);
        if (it == view->second->files.end()) return;
        renameFilePath_ = path;
        renameFile_ = static_cast<size_t>(it - view->second->files.begin());
        RenameCell(keyViewId_);
        return;
    }
    if (key == FILE_KEY_DELETE || key == FILE_KEY_DELETE_PERMANENT) {
        bool wasSelected = selectedFile_ < view->second->files.size() && view->second->files[selectedFile_] == path;
        if (!PathExists(path)) return;
        DeleteFile(path, key == FILE_KEY_DELETE_PERMANENT);
        RefreshCell(keyViewId_);
        if (wasSelected) selectedFile_ = static_cast<size_t>(-1);
        Redraw();
        return;
    }
    if (key == FILE_KEY_COPY || key == FILE_KEY_CUT) CopyFileToClipboard(path, key == FILE_KEY_CUT);
    else if (key == FILE_KEY_OPEN) OpenPath(path);
    else if (key == FILE_KEY_PROPERTIES) ShowProperties(path);
}

void DesktopGrid::DeleteFile(const std::wstring& path, bool permanent) {
    if (permanent && MessageBoxW(window_, (L"确定要永久删除“" + FileName(path) + L"”吗？").c_str(),
        L"格子收纳", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
    std::wstring from = path;
    from.push_back(L'\0');
    from.push_back(L'\0');
    SHFILEOPSTRUCTW operation{};
    operation.hwnd = window_;
    operation.wFunc = FO_DELETE;
    operation.pFrom = from.c_str();
    operation.fFlags = FOF_NOCONFIRMATION | (permanent ? 0 : FOF_ALLOWUNDO);
    SHFileOperationW(&operation);
}

void DesktopGrid::CopyFileToClipboard(const std::wstring& path, bool cut) {
    HGLOBAL files = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + (path.size() + 2) * sizeof(wchar_t));
    HGLOBAL effect = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DWORD));
    if (!files || !effect) {
        if (files) GlobalFree(files);
        if (effect) GlobalFree(effect);
        return;
    }
    auto* drop = static_cast<DROPFILES*>(GlobalLock(files));
    drop->pFiles = sizeof(DROPFILES);
    drop->fWide = TRUE;
    wcscpy_s(reinterpret_cast<wchar_t*>(drop + 1), path.size() + 2, path.c_str());
    GlobalUnlock(files);
    *static_cast<DWORD*>(GlobalLock(effect)) = cut ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
    GlobalUnlock(effect);
    if (!OpenClipboard(window_)) {
        GlobalFree(files);
        GlobalFree(effect);
        return;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_HDROP, files)) GlobalFree(files);
    if (!SetClipboardData(RegisterClipboardFormatW(L"Preferred DropEffect"), effect)) GlobalFree(effect);
    CloseClipboard();
}

void DesktopGrid::PasteToFolder(const std::wstring& folder) {
    if (!IsClipboardFormatAvailable(CF_HDROP) || !OpenClipboard(window_)) return;
    bool cut = false;
    if (HANDLE effect = GetClipboardData(RegisterClipboardFormatW(L"Preferred DropEffect"))) {
        if (auto* value = static_cast<DWORD*>(GlobalLock(effect))) {
            cut = *value == DROPEFFECT_MOVE;
            GlobalUnlock(effect);
        }
    }
    std::vector<std::wstring> paths;
    if (HDROP drop = static_cast<HDROP>(GetClipboardData(CF_HDROP))) {
        UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        for (UINT index = 0; index < count; ++index) {
            wchar_t buffer[MAX_PATH]{};
            if (DragQueryFileW(drop, index, buffer, MAX_PATH) > 0) paths.push_back(buffer);
        }
    }
    CloseClipboard();
    for (const auto& path : paths) {
        if (!PathExists(path) || (cut && IsSameOrChild(path, folder))) continue;
        if (PathIsDirectory(path) && IsSameOrChild(folder, path)) continue;
        std::wstring destination = UniqueDestination(path, folder);
        std::wstring from = path;
        from.push_back(L'\0');
        from.push_back(L'\0');
        std::wstring to = destination;
        to.push_back(L'\0');
        to.push_back(L'\0');
        SHFILEOPSTRUCTW operation{};
        operation.hwnd = window_;
        operation.wFunc = cut ? FO_MOVE : FO_COPY;
        operation.pFrom = from.c_str();
        operation.pTo = to.c_str();
        operation.fFlags = FOF_SILENT | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_NOCONFIRMMKDIR;
        int result = SHFileOperationW(&operation);
        if (result != 0 && !operation.fAnyOperationsAborted) {
            MessageBoxW(window_, (L"粘贴“" + FileName(path) + L"”失败（代码 " + std::to_wstring(result) + L"）。").c_str(),
                L"格子收纳", MB_OK | MB_ICONWARNING);
        }
    }
}

void DesktopGrid::ShowProperties(const std::wstring& path) {
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_INVOKEIDLIST;
    info.lpVerb = L"properties";
    info.lpFile = path.c_str();
    info.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&info);
}

void DesktopGrid::CreateNewItem(WPARAM command) {
    GridCell* cell = store_.Find(contextCellId_);
    if (!cell) return;
    bool folder = command == CMD_NEW_FOLDER;
    std::wstring target = UniqueDestination(cell->folder + (folder ? L"\\新建文件夹" : L"\\新建文本文档.txt"), cell->folder);
    if (folder) {
        if (!CreateDirectoryW(target.c_str(), nullptr)) {
            MessageBoxW(window_, (L"新建失败：" + ErrorText(GetLastError())).c_str(), L"格子收纳", MB_OK | MB_ICONWARNING);
            return;
        }
    } else {
        HANDLE file = CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            MessageBoxW(window_, (L"新建失败：" + ErrorText(GetLastError())).c_str(), L"格子收纳", MB_OK | MB_ICONWARNING);
            return;
        }
        CloseHandle(file);
    }
    RefreshCell(contextCellId_);
    auto view = views_.find(contextCellId_);
    if (view == views_.end()) return;
    auto it = std::find(view->second->files.begin(), view->second->files.end(), target);
    if (it == view->second->files.end()) return;
    renameFilePath_ = target;
    renameFile_ = static_cast<size_t>(it - view->second->files.begin());
    RenameCell(contextCellId_);
}

void DesktopGrid::ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, CMD_NEW_TOP, L"新建格子");
    AppendMenuW(menu, MF_STRING, CMD_DRAW_CELL, L"画新格子");
    AppendMenuW(menu, MF_STRING, CMD_SHOW_HIDE,
        showAll_ ? L"隐藏全部格子(Ctrl+H)" : L"显示全部格子");
    if (!hiddenCells_.empty()) AppendMenuW(menu, MF_STRING, CMD_SHOW_HIDDEN, L"显示隐藏的窗口");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_OPEN_ROOT, L"打开格子根目录");
    AppendMenuW(menu, MF_STRING, CMD_RENAME_ROOT, L"重命名根目录");
    AppendMenuW(menu, MF_STRING, CMD_CHANGE_ROOT, L"修改根目录路径...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_BORDER_COLOR, L"修改边框颜色/格子背景透明度...");
    AppendMenuW(menu, MF_STRING | (store_.PreviewImagesEnabled() ? MF_CHECKED : 0),
        CMD_TOGGLE_IMAGE_PREVIEW, L"预览图片缩略图");
    AppendMenuW(menu, MF_STRING | (store_.AllowMultipleWallpaperCells() ? MF_CHECKED : 0),
        CMD_ALLOW_MULTI_WALLPAPERS, L"允许多个格子同时设为壁纸");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    bool startupEnabled = IsStartupEnabled();
    int delaySeconds = store_.StartupDelaySeconds();
    AppendMenuW(menu, MF_STRING | (startupEnabled ? MF_CHECKED : 0), CMD_STARTUP,
        (L"开机自启（延迟 " + std::to_wstring(delaySeconds) + L" 秒）").c_str());
    AppendMenuW(menu, MF_STRING, CMD_STARTUP_DELAY,
        (L"修改开机自启延迟(" + std::to_wstring(delaySeconds) + L"秒)...").c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_CONFIG_FILE, L"修改配置(config.json)...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_HELP, L"帮助");
    AppendMenuW(menu, MF_STRING, CMD_EXIT, L"退出");
    POINT point{};
    GetCursorPos(&point);
    SetForegroundWindow(window_);
    UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, window_, nullptr);
    DestroyMenu(menu);
    PostMessageW(window_, WM_NULL, 0, 0);
    if (command) OnCommand(command);
}

void DesktopGrid::ShowHelp() {
    WNDCLASSEXW dialogClass{};
    dialogClass.cbSize = sizeof(dialogClass);
    dialogClass.lpfnWndProc = &HelpDialogProc;
    dialogClass.hInstance = instance_;
    dialogClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    dialogClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    dialogClass.lpszClassName = L"DeskIconToolHelpDialog";
    if (!GetClassInfoExW(instance_, dialogClass.lpszClassName, &dialogClass)) RegisterClassExW(&dialogClass);

    HelpDialogContext context;
    std::wstring helpPath = HelpFilePath();
    std::wstring helpText;
    std::vector<HelpEntry> entries;
    if (ReadHelpFile(helpPath, helpText)) entries = ParseHelpEntries(helpText);
    if (entries.empty()) {
        entries.push_back(HelpEntry{ L"帮助", L"未找到帮助文件",
            L"无法读取帮助文件或文件为空：" + helpPath });
    }
    context.entries = &entries;
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_TOPMOST;
    RECT windowRect{ 0, 0, 720, 620 };
    AdjustWindowRectEx(&windowRect, style, FALSE, exStyle);
    int width = windowRect.right - windowRect.left;
    int height = windowRect.bottom - windowRect.top;
    POINT cursor{};
    GetCursorPos(&cursor);
    HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo{ sizeof(monitorInfo) };
    RECT work{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    if (monitor && GetMonitorInfoW(monitor, &monitorInfo)) work = monitorInfo.rcWork;
    int x = work.left + (work.right - work.left - width) / 2;
    int y = work.top + (work.bottom - work.top - height) / 2;
    HWND dialog = CreateWindowExW(exStyle, dialogClass.lpszClassName, L"帮助 - 格子收纳",
        style, x, y, width, height, window_, nullptr, instance_, &context);
    if (!dialog) return;

    RECT client{};
    GetClientRect(dialog, &client);
    int clientWidth = client.right;
    int clientHeight = client.bottom;

    CreateWindowExW(0, L"STATIC", L"搜索：", WS_CHILD | WS_VISIBLE,
        16, 19, 44, 20, dialog, nullptr, instance_, nullptr);
    context.search = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        64, 15, clientWidth - 80, 24, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_HELP_SEARCH)), instance_, nullptr);
    SendMessageW(context.search, EM_SETCUEBANNER, TRUE,
        reinterpret_cast<LPARAM>(L"输入关键字搜索，多个关键字用空格分隔"));

    context.content = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_NOHIDESEL,
        16, 50, clientWidth - 32, clientHeight - 100, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_HELP_CONTENT)), instance_, nullptr);
    context.status = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE,
        16, clientHeight - 38, clientWidth - 140, 20, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_HELP_STATUS)), instance_, nullptr);
    CreateWindowExW(0, L"BUTTON", L"关闭", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        clientWidth - 104, clientHeight - 44, 88, 28, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)), instance_, nullptr);

    HFONT font = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    context.font = font;
    if (font) EnumChildWindows(dialog, &ApplyDialogFont, reinterpret_cast<LPARAM>(font));
    RenderHelp(dialog, &context);

    g_helpDialogOpen = true;
    EnableWindow(window_, FALSE);
    ShowWindow(dialog, SW_SHOW);
    UpdateWindow(dialog);
    SetForegroundWindow(dialog);
    SetFocus(context.search);

    MSG message{};
    while (IsWindow(dialog) && GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dialog, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (IsWindow(dialog)) DestroyWindow(dialog);
    g_helpDialogOpen = false;
    if (font) DeleteObject(font);
    EnableWindow(window_, TRUE);
    SetForegroundWindow(window_);
}

void DesktopGrid::ChooseStartupDelay() {
    WNDCLASSEXW dialogClass{};
    dialogClass.cbSize = sizeof(dialogClass);
    dialogClass.lpfnWndProc = &StartupDelayDialogProc;
    dialogClass.hInstance = instance_;
    dialogClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    dialogClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    dialogClass.lpszClassName = L"DeskIconToolStartupDelayDialog";
    if (!GetClassInfoExW(instance_, dialogClass.lpszClassName, &dialogClass)) RegisterClassExW(&dialogClass);

    StartupDelayDialogContext context;
    context.seconds = store_.StartupDelaySeconds();
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_TOPMOST;
    RECT windowRect{ 0, 0, 360, 184 };
    AdjustWindowRectEx(&windowRect, style, FALSE, exStyle);
    int width = windowRect.right - windowRect.left;
    int height = windowRect.bottom - windowRect.top;
    POINT cursor{};
    GetCursorPos(&cursor);
    HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo{ sizeof(monitorInfo) };
    RECT work{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    if (monitor && GetMonitorInfoW(monitor, &monitorInfo)) work = monitorInfo.rcWork;
    int x = work.left + (work.right - work.left - width) / 2;
    int y = work.top + (work.bottom - work.top - height) / 2;
    HWND dialog = CreateWindowExW(exStyle, dialogClass.lpszClassName, L"开机自启延迟",
        style, x, y, width, height, window_, nullptr, instance_, &context);
    if (!dialog) return;

    RECT client{};
    GetClientRect(dialog, &client);
    int clientWidth = client.right;
    int clientHeight = client.bottom;

    CreateWindowExW(0, L"STATIC", L"开机自启延迟时间（秒，0-3600）：", WS_CHILD | WS_VISIBLE,
        20, 22, clientWidth - 40, 20, dialog, nullptr, instance_, nullptr);
    std::wstring secondsText = std::to_wstring(context.seconds);
    HWND edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", secondsText.c_str(),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL,
        20, 50, 110, 26, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_STARTUP_DELAY_EDIT)), instance_, nullptr);
    CreateWindowExW(0, L"STATIC", L"0 表示立即启动，默认 10 秒。", WS_CHILD | WS_VISIBLE,
        20, 88, clientWidth - 40, 20, dialog, nullptr, instance_, nullptr);
    CreateWindowExW(0, L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        clientWidth - 184, clientHeight - 46, 78, 28, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)), instance_, nullptr);
    CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        clientWidth - 100, clientHeight - 46, 78, 28, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)), instance_, nullptr);

    HFONT font = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    if (font) EnumChildWindows(dialog, &ApplyDialogFont, reinterpret_cast<LPARAM>(font));

    EnableWindow(window_, FALSE);
    ShowWindow(dialog, SW_SHOW);
    UpdateWindow(dialog);
    SetForegroundWindow(dialog);
    SetFocus(edit);
    SendMessageW(edit, EM_SETSEL, 0, -1);

    MSG message{};
    while (IsWindow(dialog) && GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dialog, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (IsWindow(dialog)) DestroyWindow(dialog);
    if (font) DeleteObject(font);
    EnableWindow(window_, TRUE);
    SetForegroundWindow(window_);
    if (!context.confirmed) return;
    store_.SetStartupDelaySeconds(context.seconds);
    std::wstring error;
    if (!store_.SaveConfig(error)) {
        MessageBoxW(window_, (L"保存配置失败：" + error).c_str(), L"格子收纳", MB_OK | MB_ICONWARNING);
    }
}

void DesktopGrid::OpenConfigFile() {
    std::wstring error;
    if (!store_.SaveConfig(error)) {
        MessageBoxW(window_, (L"保存配置失败：" + error).c_str(), L"格子收纳", MB_OK | MB_ICONWARNING);
        return;
    }
    std::wstring path = store_.ConfigPath();
    std::wstring arguments = L"\"" + path + L"\"";
    HINSTANCE result = ShellExecuteW(window_, L"open", L"notepad.exe", arguments.c_str(), nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        MessageBoxW(window_, (L"无法打开配置文件：" + path).c_str(), L"格子收纳", MB_OK | MB_ICONWARNING);
    }
}

void DesktopGrid::ChooseWallpaperInterval() {
    WNDCLASSEXW dialogClass{};
    dialogClass.cbSize = sizeof(dialogClass);
    dialogClass.lpfnWndProc = &WallpaperIntervalDialogProc;
    dialogClass.hInstance = instance_;
    dialogClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    dialogClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    dialogClass.lpszClassName = L"DeskIconToolWallpaperIntervalDialog";
    if (!GetClassInfoExW(instance_, dialogClass.lpszClassName, &dialogClass)) RegisterClassExW(&dialogClass);

    WallpaperIntervalDialogContext context;
    context.minutes = store_.WallpaperIntervalMinutes();
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_TOPMOST;
    RECT windowRect{ 0, 0, 360, 184 };
    AdjustWindowRectEx(&windowRect, style, FALSE, exStyle);
    int width = windowRect.right - windowRect.left;
    int height = windowRect.bottom - windowRect.top;
    POINT cursor{};
    GetCursorPos(&cursor);
    HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo{ sizeof(monitorInfo) };
    RECT work{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    if (monitor && GetMonitorInfoW(monitor, &monitorInfo)) work = monitorInfo.rcWork;
    int x = work.left + (work.right - work.left - width) / 2;
    int y = work.top + (work.bottom - work.top - height) / 2;
    HWND dialog = CreateWindowExW(exStyle, dialogClass.lpszClassName, L"壁纸播放间隔",
        style, x, y, width, height, window_, nullptr, instance_, &context);
    if (!dialog) return;

    RECT client{};
    GetClientRect(dialog, &client);
    int clientWidth = client.right;
    int clientHeight = client.bottom;

    CreateWindowExW(0, L"STATIC", L"壁纸播放间隔时间（分钟，1-1440）：", WS_CHILD | WS_VISIBLE,
        20, 22, clientWidth - 40, 20, dialog, nullptr, instance_, nullptr);
    std::wstring minutesText = std::to_wstring(context.minutes);
    HWND edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", minutesText.c_str(),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL,
        20, 50, 110, 26, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_WALLPAPER_INTERVAL_EDIT)), instance_, nullptr);
    CreateWindowExW(0, L"STATIC", L"默认 30 分钟；修改后重新计时。", WS_CHILD | WS_VISIBLE,
        20, 88, clientWidth - 40, 20, dialog, nullptr, instance_, nullptr);
    CreateWindowExW(0, L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        clientWidth - 184, clientHeight - 46, 78, 28, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)), instance_, nullptr);
    CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        clientWidth - 100, clientHeight - 46, 78, 28, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)), instance_, nullptr);

    HFONT font = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    if (font) EnumChildWindows(dialog, &ApplyDialogFont, reinterpret_cast<LPARAM>(font));

    EnableWindow(window_, FALSE);
    ShowWindow(dialog, SW_SHOW);
    UpdateWindow(dialog);
    SetForegroundWindow(dialog);
    SetFocus(edit);
    SendMessageW(edit, EM_SETSEL, 0, -1);

    MSG message{};
    while (IsWindow(dialog) && GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dialog, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (IsWindow(dialog)) DestroyWindow(dialog);
    if (font) DeleteObject(font);
    EnableWindow(window_, TRUE);
    SetForegroundWindow(window_);
    if (!context.confirmed) return;
    store_.SetWallpaperIntervalMinutes(context.minutes);
    std::wstring error;
    if (!store_.SaveConfig(error)) {
        MessageBoxW(window_, (L"保存配置失败：" + error).c_str(), L"格子收纳", MB_OK | MB_ICONWARNING);
    }
    RestartWallpaperTimer();
}

bool DesktopGrid::IsWallpaperAffected(const std::wstring& id) const {
    for (const auto& cell : store_.Cells()) {
        if (cell.wallpaper && IsSelfOrDescendant(id, cell.id)) return true;
    }
    return false;
}

void DesktopGrid::CollectWallpaperImages(const std::wstring& id, std::vector<std::wstring>& images) const {
    const GridCell* cell = store_.Find(id);
    if (!cell) return;
    std::vector<std::wstring> ids{ cell->id };
    CollectDescendants(cell->id, ids);
    std::set<std::wstring> visitedDirs;
    std::set<std::wstring> seenFiles;
    for (const auto& item : ids) {
        const GridCell* source = store_.Find(item);
        if (source) CollectDirectoryImages(source->folder, visitedDirs, seenFiles, images);
    }
    std::stable_sort(images.begin(), images.end(), [](const std::wstring& left, const std::wstring& right) {
        int compare = CompareStringOrdinal(LowerCopy(FileName(left)).c_str(), -1,
            LowerCopy(FileName(right)).c_str(), -1, TRUE);
        if (compare == CSTR_LESS_THAN) return true;
        if (compare == CSTR_GREATER_THAN) return false;
        return LowerCopy(left) < LowerCopy(right);
    });
}

bool DesktopGrid::BuildWallpaperPlaylist(std::vector<std::wstring>& playlist, bool& allFixed, bool& hasRandom) const {
    playlist.clear();
    allFixed = false;
    hasRandom = false;
    struct Source {
        std::vector<std::wstring> images;
        WallpaperMode mode = WallpaperMode::Sequential;
    };
    std::vector<Source> sources;
    for (const auto& cell : store_.Cells()) {
        if (!cell.wallpaper) continue;
        Source source;
        source.mode = cell.wallpaperMode;
        CollectWallpaperImages(cell.id, source.images);
        if (source.images.empty()) continue;
        sources.push_back(std::move(source));
    }
    if (sources.empty()) return false;
    bool fixedOnly = true;
    for (const auto& source : sources) {
        if (source.mode != WallpaperMode::Fixed) {
            fixedOnly = false;
            break;
        }
    }
    if (fixedOnly) {
        allFixed = true;
        playlist.push_back(sources.front().images.front());
        return true;
    }
    for (auto& source : sources) {
        if (source.mode == WallpaperMode::Random) {
            hasRandom = true;
            std::shuffle(source.images.begin(), source.images.end(), WallpaperRandom());
            playlist.insert(playlist.end(), source.images.begin(), source.images.end());
        } else if (source.mode == WallpaperMode::Fixed) {
            playlist.push_back(source.images.front());
        } else {
            playlist.insert(playlist.end(), source.images.begin(), source.images.end());
        }
    }
    std::set<std::wstring> seen;
    std::vector<std::wstring> unique;
    for (auto& path : playlist) {
        if (seen.insert(LowerCopy(path)).second) unique.push_back(std::move(path));
    }
    playlist = std::move(unique);
    return !playlist.empty();
}

bool DesktopGrid::ApplyWallpaperImage(const std::wstring& path) {
    if (path.empty() || !PathExists(path)) return false;
    currentWallpaperPath_ = path;
    return SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, const_cast<LPWSTR>(path.c_str()),
        SPIF_UPDATEINIFILE | SPIF_SENDCHANGE) != FALSE;
}

void DesktopGrid::RestartWallpaperTimer() {
    if (!window_) return;
    KillTimer(window_, TIMER_WALLPAPER);
    if (wallpaperPlaylist_.size() <= 1 || wallpaperAllFixed_) return;
    int minutes = store_.WallpaperIntervalMinutes();
    if (minutes < 1) return;
    SetTimer(window_, TIMER_WALLPAPER, static_cast<UINT>(minutes) * 60000u, nullptr);
}

void DesktopGrid::RebuildWallpaper(bool preserveCurrent, bool reapply) {
    std::vector<std::wstring> playlist;
    bool allFixed = false;
    bool hasRandom = false;
    BuildWallpaperPlaylist(playlist, allFixed, hasRandom);
    if (playlist.empty()) {
        wallpaperPlaylist_.clear();
        wallpaperAllFixed_ = false;
        wallpaperHasRandom_ = false;
        wallpaperIndex_ = 0;
        if (window_) KillTimer(window_, TIMER_WALLPAPER);
        return;
    }
    size_t index = 0;
    bool keepCurrent = false;
    if (preserveCurrent && !currentWallpaperPath_.empty()) {
        auto it = std::find(playlist.begin(), playlist.end(), currentWallpaperPath_);
        if (it != playlist.end()) {
            index = static_cast<size_t>(it - playlist.begin());
            keepCurrent = true;
        }
    }
    wallpaperPlaylist_ = std::move(playlist);
    wallpaperAllFixed_ = allFixed;
    wallpaperHasRandom_ = hasRandom;
    wallpaperIndex_ = index;
    if (!keepCurrent || reapply) ApplyWallpaperImage(wallpaperPlaylist_[wallpaperIndex_]);
    RestartWallpaperTimer();
}

void DesktopGrid::OnWallpaperTimer() {
    if (wallpaperPlaylist_.size() <= 1 || wallpaperAllFixed_) {
        if (window_) KillTimer(window_, TIMER_WALLPAPER);
        return;
    }
    size_t next = wallpaperIndex_ + 1;
    if (next >= wallpaperPlaylist_.size()) {
        if (wallpaperHasRandom_) {
            std::vector<std::wstring> playlist;
            bool allFixed = false;
            bool hasRandom = false;
            BuildWallpaperPlaylist(playlist, allFixed, hasRandom);
            if (playlist.empty()) {
                if (window_) KillTimer(window_, TIMER_WALLPAPER);
                return;
            }
            if (playlist.size() > 1 && playlist[0] == currentWallpaperPath_) std::swap(playlist[0], playlist[1]);
            wallpaperPlaylist_ = std::move(playlist);
            wallpaperAllFixed_ = allFixed;
            wallpaperHasRandom_ = hasRandom;
            wallpaperIndex_ = 0;
            ApplyWallpaperImage(wallpaperPlaylist_[0]);
            RestartWallpaperTimer();
            return;
        }
        next = 0;
    }
    wallpaperIndex_ = next;
    ApplyWallpaperImage(wallpaperPlaylist_[wallpaperIndex_]);
}

void DesktopGrid::EnforceWallpaperLimit() {
    bool allowMultiple = store_.AllowMultipleWallpaperCells();
    if (allowMultiple) {
        bool changed = false;
        for (auto& cell : store_.Cells()) {
            if (!cell.wallpaper) continue;
            const GridCell* parent = cell.parentId.empty() ? nullptr : store_.Find(cell.parentId);
            std::set<std::wstring> seen;
            while (parent && seen.insert(parent->id).second) {
                if (parent->wallpaper) {
                    cell.wallpaper = false;
                    changed = true;
                    break;
                }
                parent = parent->parentId.empty() ? nullptr : store_.Find(parent->parentId);
            }
        }
        if (changed) store_.Save();
        return;
    }
    std::vector<GridCell*> enabled;
    for (auto& cell : store_.Cells()) {
        if (cell.wallpaper) enabled.push_back(&cell);
    }
    if (enabled.size() <= 1) {
        lastWallpaperCellId_ = enabled.empty() ? std::wstring{} : enabled.front()->id;
        return;
    }
    GridCell* keep = nullptr;
    for (GridCell* cell : enabled) {
        if (cell->id == lastWallpaperCellId_) {
            keep = cell;
            break;
        }
    }
    if (!keep) keep = enabled.front();
    for (GridCell* cell : enabled) {
        if (cell != keep) cell->wallpaper = false;
    }
    lastWallpaperCellId_ = keep->id;
    store_.Save();
}

void DesktopGrid::SetWallpaperFolder(const std::wstring& id) {
    GridCell* cell = store_.Find(id);
    if (!cell) return;
    std::vector<std::wstring> images;
    CollectWallpaperImages(id, images);
    if (images.empty()) {
        MessageBoxW(window_,
            L"该格子及其子文件夹中没有可用的图片文件。\n支持 jpg、jpeg、png、bmp、gif、tif、tiff、webp。",
            L"格子收纳", MB_OK | MB_ICONINFORMATION);
        return;
    }
    bool allowMultiple = store_.AllowMultipleWallpaperCells();
    for (auto& item : store_.Cells()) {
        if (item.id == id) continue;
        if (!allowMultiple || IsSelfOrDescendant(id, item.id) || IsSelfOrDescendant(item.id, id)) {
            item.wallpaper = false;
        }
    }
    cell->wallpaper = true;
    lastWallpaperCellId_ = id;
    store_.Save();
    RebuildWallpaper();
}

void DesktopGrid::SetWallpaperMode(const std::wstring& id, WallpaperMode mode) {
    GridCell* cell = store_.Find(id);
    if (!cell || !cell->wallpaper || cell->wallpaperMode == mode) return;
    cell->wallpaperMode = mode;
    lastWallpaperCellId_ = id;
    store_.Save();
    RebuildWallpaper();
}

void DesktopGrid::CancelWallpaperFolder(const std::wstring& id) {
    GridCell* cell = store_.Find(id);
    if (!cell || !cell->wallpaper) return;
    cell->wallpaper = false;
    if (lastWallpaperCellId_ == id) lastWallpaperCellId_.clear();
    store_.Save();
    RebuildWallpaper(true, false);
}

void DesktopGrid::ToggleAllowMultipleWallpaperCells() {
    bool allowMultiple = !store_.AllowMultipleWallpaperCells();
    store_.SetAllowMultipleWallpaperCells(allowMultiple);
    std::wstring error;
    if (!store_.SaveConfig(error)) {
        MessageBoxW(window_, (L"保存配置失败：" + error).c_str(), L"格子收纳", MB_OK | MB_ICONWARNING);
    }
    if (!allowMultiple) EnforceWallpaperLimit();
    RebuildWallpaper();
}

void DesktopGrid::OnCommand(WPARAM command) {
    switch (command) {
    case CMD_NEW_TOP: NewCell(L""); break;
    case CMD_DRAW_CELL: StartDrawCell(); break;
    case CMD_NEW_CHILD: if (!contextCellId_.empty()) NewCell(contextCellId_); break;
    case CMD_OPEN_FOLDER: if (auto* cell = store_.Find(contextCellId_)) OpenFolder(cell->folder); break;
    case CMD_TOGGLE_COLLAPSE: {
        GridCell* cell = store_.Find(contextCellId_);
        if (!cell) break;
        std::set<std::wstring> seen;
        while (!cell->parentId.empty() && seen.insert(cell->id).second) {
            GridCell* parent = store_.Find(cell->parentId);
            if (!parent) break;
            cell = parent;
        }
        ToggleCollapse(cell->id);
        break;
    }
    case CMD_TOGGLE_LOCK: ToggleLock(contextCellId_); break;
    case CMD_RENAME: RenameCell(contextCellId_); break;
    case CMD_DELETE: DeleteCell(contextCellId_); break;
    case CMD_BORDER_COLOR: ChooseBorderColors(); break;
    case CMD_OPEN_FILE: {
        auto view = views_.find(contextCellId_);
        if (view != views_.end() && contextFile_ < view->second->files.size()) OpenPath(view->second->files[contextFile_]);
        break;
    }
    case CMD_COPY_PATH: {
        auto view = views_.find(contextCellId_);
        if (view != views_.end() && contextFile_ < view->second->files.size()) CopyPath(view->second->files[contextFile_]);
        break;
    }
    case CMD_SHOW_IN_FOLDER: {
        auto view = views_.find(contextCellId_);
        if (view != views_.end() && contextFile_ < view->second->files.size()) ShowInFolder(view->second->files[contextFile_]);
        break;
    }
    case CMD_SHOW_HIDE: ToggleVisibility(); break;
    case CMD_PASTE: if (auto* cell = store_.Find(contextCellId_)) PasteToFolder(cell->folder); break;
    case CMD_PROPERTIES: if (auto* cell = store_.Find(contextCellId_)) ShowProperties(cell->folder); break;
    case CMD_NEW_FOLDER:
    case CMD_NEW_TEXT: CreateNewItem(command); break;
    case CMD_HIDE_CELL:
    case CMD_HIDE_OTHER_CELLS: {
        GridCell* cell = store_.Find(contextCellId_);
        if (!cell) break;
        std::set<std::wstring> seen;
        while (!cell->parentId.empty() && seen.insert(cell->id).second) {
            GridCell* parent = store_.Find(cell->parentId);
            if (!parent) break;
            cell = parent;
        }
        if (command == CMD_HIDE_CELL) {
            hiddenCells_.insert(cell->id);
        } else {
            for (GridCell& item : store_.Cells()) {
                if (IsVisible(item) && item.id != cell->id) hiddenCells_.insert(item.id);
            }
            hiddenCells_.erase(cell->id);
        }
        if (!store_.Find(selectedCellId_) || hiddenCells_.count(selectedCellId_)) selectedCellId_.clear();
        hoverCellId_.clear();
        hoverTitleCellId_.clear();
        Redraw();
        break;
    }
    case CMD_SHOW_HIDDEN:
        hiddenCells_.clear();
        Redraw();
        break;
    case CMD_OPEN_ROOT: OpenFolder(store_.RootPath()); break;
    case CMD_CHANGE_ROOT: ChangeRootFolder(); break;
    case CMD_RENAME_ROOT: RenameRootFolder(); break;
    case CMD_VIEW_LARGE: SetViewMode(contextViewCellId_, CellViewMode::LargeIcon, contextViewUniform_); break;
    case CMD_VIEW_MEDIUM: SetViewMode(contextViewCellId_, CellViewMode::MediumIcon, contextViewUniform_); break;
    case CMD_VIEW_SMALL: SetViewMode(contextViewCellId_, CellViewMode::SmallIcon, contextViewUniform_); break;
    case CMD_VIEW_LIST: SetViewMode(contextViewCellId_, CellViewMode::List, contextViewUniform_); break;
    case CMD_VIEW_DETAILS: SetViewMode(contextViewCellId_, CellViewMode::Details, contextViewUniform_); break;
    case CMD_SORT_NAME: {
        const GridCell* cell = store_.Find(contextViewCellId_);
        if (cell) SetSortMode(contextViewCellId_, CellSortMode::Name, cell->sortAscending, contextViewUniform_);
        break;
    }
    case CMD_SORT_DATE: {
        const GridCell* cell = store_.Find(contextViewCellId_);
        if (cell) SetSortMode(contextViewCellId_, CellSortMode::ModifiedDate, cell->sortAscending, contextViewUniform_);
        break;
    }
    case CMD_SORT_TYPE: {
        const GridCell* cell = store_.Find(contextViewCellId_);
        if (cell) SetSortMode(contextViewCellId_, CellSortMode::Type, cell->sortAscending, contextViewUniform_);
        break;
    }
    case CMD_SORT_SIZE: {
        const GridCell* cell = store_.Find(contextViewCellId_);
        if (cell) SetSortMode(contextViewCellId_, CellSortMode::Size, cell->sortAscending, contextViewUniform_);
        break;
    }
    case CMD_SORT_ASCENDING: {
        const GridCell* cell = store_.Find(contextViewCellId_);
        if (cell) SetSortMode(contextViewCellId_, cell->sortMode, true, contextViewUniform_);
        break;
    }
    case CMD_SORT_DESCENDING: {
        const GridCell* cell = store_.Find(contextViewCellId_);
        if (cell) SetSortMode(contextViewCellId_, cell->sortMode, false, contextViewUniform_);
        break;
    }
    case CMD_REFRESH:
        if (!contextViewCellId_.empty()) {
            bool wallpaperAffected = IsWallpaperAffected(contextViewCellId_);
            RefreshCell(contextViewCellId_);
            if (wallpaperAffected) RebuildWallpaper(true);
        } else {
            RefreshAllCells();
            RebuildWallpaper(true);
        }
        Redraw();
        break;
    case CMD_WALLPAPER_SET: SetWallpaperFolder(contextCellId_); break;
    case CMD_WALLPAPER_SEQ: SetWallpaperMode(contextCellId_, WallpaperMode::Sequential); break;
    case CMD_WALLPAPER_RANDOM: SetWallpaperMode(contextCellId_, WallpaperMode::Random); break;
    case CMD_WALLPAPER_FIXED: SetWallpaperMode(contextCellId_, WallpaperMode::Fixed); break;
    case CMD_WALLPAPER_INTERVAL: ChooseWallpaperInterval(); break;
    case CMD_WALLPAPER_PREV:
    case CMD_WALLPAPER_NEXT: {
        if (wallpaperPlaylist_.empty() || wallpaperPlaylist_.size() <= 1 || wallpaperAllFixed_) break;
        size_t count = wallpaperPlaylist_.size();
        if (command == CMD_WALLPAPER_PREV) {
            wallpaperIndex_ = (wallpaperIndex_ + count - 1) % count;
        } else {
            wallpaperIndex_ = (wallpaperIndex_ + 1) % count;
        }
        ApplyWallpaperImage(wallpaperPlaylist_[wallpaperIndex_]);
        RestartWallpaperTimer();
        break;
    }
    case CMD_WALLPAPER_REFRESH: RebuildWallpaper(true, true); break;
    case CMD_WALLPAPER_CANCEL: CancelWallpaperFolder(contextCellId_); break;
    case CMD_ALLOW_MULTI_WALLPAPERS: ToggleAllowMultipleWallpaperCells(); break;
    case CMD_TOGGLE_IMAGE_PREVIEW: ToggleImagePreview(); break;
    case CMD_STARTUP: {
        bool enabled = !IsStartupEnabled();
        if (!SetStartupEnabled(enabled)) MessageBoxW(window_, L"更新开机自启设置失败。", L"格子收纳", MB_OK | MB_ICONWARNING);
        break;
    }
    case CMD_STARTUP_DELAY: ChooseStartupDelay(); break;
    case CMD_CONFIG_FILE: OpenConfigFile(); break;
    case CMD_HELP: ShowHelp(); break;
    case CMD_EXIT: PostQuitMessage(0); break;
    default: break;
    }
}

void DesktopGrid::OpenPath(const std::wstring& path) {
    ShellExecuteW(window_, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void DesktopGrid::OpenFolder(const std::wstring& path) {
    ShellExecuteW(window_, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void DesktopGrid::ShowInFolder(const std::wstring& path) {
    std::wstring arguments = L"/select,\"" + path + L"\"";
    ShellExecuteW(window_, L"open", L"explorer.exe", arguments.c_str(), nullptr, SW_SHOWNORMAL);
}

bool DesktopGrid::PromptFolder(const std::wstring& title, const std::wstring& initial, std::wstring& result) {
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) || !dialog) return false;
    DWORD options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options))) {
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    }
    dialog->SetTitle(title.c_str());
    if (!initial.empty()) {
        IShellItem* folder = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(initial.c_str(), nullptr, IID_PPV_ARGS(&folder))) && folder) {
            dialog->SetFolder(folder);
            folder->Release();
        }
    }
    bool confirmed = false;
    if (SUCCEEDED(dialog->Show(window_))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item)) && item) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                result = path;
                confirmed = true;
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dialog->Release();
    return confirmed;
}

void DesktopGrid::ChangeRootFolder() {
    if (renameEdit_) FinishInlineRename(true);
    std::wstring initial = store_.RootPath();
    size_t slash = initial.find_last_of(L'\\');
    if (slash != std::wstring::npos && slash > 2) initial = initial.substr(0, slash);
    else if (slash == 2) initial = initial.substr(0, 3);
    std::wstring chosen;
    if (!PromptFolder(L"选择格子根目录的新位置（整个根文件夹将移动到此处）", initial, chosen)) return;
    std::wstring target = store_.PreviewRootPath(chosen);
    if (target.empty()) return;
    std::wstring message = L"将把当前根目录文件夹“" + FileName(store_.RootPath()) + L"”及其中所有格子整体移动到：\n" +
        target + L"\n\n是否继续？";
    if (MessageBoxW(window_, message.c_str(), L"修改根目录", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    KillTimer(window_, TIMER_ROOT_RENAME);
    StopRootWatcher();
    ReleaseRootLock();
    StopAllWatchers();
    std::wstring error;
    if (!store_.ChangeRootPath(chosen, error)) {
        for (const auto& cell : store_.Cells()) StartWatcher(cell);
        RefreshAllCells();
        AcquireRootLock();
        Redraw();
        MessageBoxW(window_, (L"修改根目录失败：\n" + error).c_str(), L"格子收纳", MB_OK | MB_ICONWARNING);
        return;
    }
    for (const auto& cell : store_.Cells()) {
        StartWatcher(cell);
        RefreshCell(cell.id);
    }
    AcquireRootLock();
    RebuildWallpaper();
    Redraw();
}

void DesktopGrid::RenameRootFolder() {
    if (renameEdit_) FinishInlineRename(true);
    std::wstring root = store_.RootPath();
    if (!PathExists(root)) return;
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(root.c_str());
    if (!pidl) return;
    PIDLIST_ABSOLUTE parent = ILClone(pidl);
    if (parent) ILRemoveLastID(parent);
    ReleaseRootLock();
    StartRootWatcher();
    SetTimer(window_, TIMER_ROOT_RENAME, ROOT_RENAME_TIMEOUT_MS, nullptr);
    if (parent) {
        PCUITEMID_CHILD child = ILFindLastID(pidl);
        SHOpenFolderAndSelectItems(parent, 1, &child, 0);
        ILFree(parent);
    }
    ILFree(pidl);
    std::thread([]() {
        for (int attempt = 0; attempt < 50; ++attempt) {
            Sleep(100);
            HWND foreground = GetForegroundWindow();
            if (!foreground) continue;
            wchar_t className[64]{};
            GetClassNameW(foreground, className, static_cast<int>(std::size(className)));
            if (wcscmp(className, L"CabinetWClass") != 0) continue;
            INPUT input[2]{};
            input[0].type = INPUT_KEYBOARD;
            input[0].ki.wVk = VK_F2;
            input[1].type = INPUT_KEYBOARD;
            input[1].ki.wVk = VK_F2;
            input[1].ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput(2, input, sizeof(INPUT));
            break;
        }
    }).detach();
}

void DesktopGrid::StartRootWatcher() {
    StopRootWatcher();
    std::wstring root = store_.RootPath();
    size_t slash = root.find_last_of(L'\\');
    if (slash == std::wstring::npos) return;
    std::wstring parent = slash == 2 ? root.substr(0, 3) : root.substr(0, slash);
    std::wstring name = root.substr(slash + 1);
    if (name.empty() || !PathExists(parent)) return;
    auto watcher = std::make_unique<ParentRenameWatcher>();
    if (watcher->Start(window_, WM_ROOT_RENAMED, 0, parent, name)) rootWatcher_ = std::move(watcher);
}

void DesktopGrid::StopRootWatcher() {
    if (rootWatcher_) {
        rootWatcher_->Stop();
        rootWatcher_.reset();
    }
}

void DesktopGrid::AcquireRootLock() {
    ReleaseRootLock();
    std::wstring root = store_.RootPath();
    if (root.empty()) return;
    rootLock_ = CreateFileW(root.c_str(), FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS, nullptr);
}

void DesktopGrid::ReleaseRootLock() {
    if (rootLock_ != INVALID_HANDLE_VALUE) {
        CloseHandle(rootLock_);
        rootLock_ = INVALID_HANDLE_VALUE;
    }
}

void DesktopGrid::OnRootFolderRenamed(const std::wstring& newName) {
    if (newName.empty()) return;
    if (window_) KillTimer(window_, TIMER_ROOT_RENAME);
    StopRootWatcher();
    std::wstring oldRoot = store_.RootPath();
    size_t slash = oldRoot.find_last_of(L'\\');
    if (slash == std::wstring::npos) return;
    std::wstring parent = slash == 2 ? oldRoot.substr(0, 3) : oldRoot.substr(0, slash);
    std::wstring newRoot = parent;
    if (newRoot.empty() || newRoot.back() != L'\\') newRoot.push_back(L'\\');
    newRoot += newName;
    std::wstring error;
    if (!store_.AdoptRenamedRoot(newRoot, error)) {
        AcquireRootLock();
        MessageBoxW(window_, (L"同步根目录重命名失败：\n" + error).c_str(), L"格子收纳", MB_OK | MB_ICONWARNING);
        return;
    }
    StopAllWatchers();
    for (const auto& cell : store_.Cells()) {
        StartWatcher(cell);
        RefreshCell(cell.id);
    }
    AcquireRootLock();
    RebuildWallpaper();
    Redraw();
}

void DesktopGrid::CopyPath(const std::wstring& path) {
    if (!OpenClipboard(window_)) return;
    EmptyClipboard();
    size_t bytes = (path.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (memory) {
        void* target = GlobalLock(memory);
        memcpy(target, path.c_str(), bytes);
        GlobalUnlock(memory);
        if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
    }
    CloseClipboard();
}

void DesktopGrid::BeginFileDrag(const std::wstring& path) {
    PIDLIST_ABSOLUTE full = ILCreateFromPathW(path.c_str());
    if (!full) return;
    IShellFolder* folder = nullptr;
    PCUITEMID_CHILD child = nullptr;
    SHBindToParent(full, IID_IShellFolder,
        reinterpret_cast<void**>(&folder), &child);
    if (!folder) {
        ILFree(full);
        return;
    }
    LPCITEMIDLIST children[] = { child };
    IDataObject* data = nullptr;
    HRESULT created = folder->GetUIObjectOf(nullptr, 1, children,
        IID_IDataObject, nullptr, reinterpret_cast<void**>(&data));
    if (FAILED(created) || !data) {
        folder->Release();
        ILFree(full);
        return;
    }
    FileDropSource source;
    DWORD effect = DROPEFFECT_NONE;
    DoDragDrop(data, &source, DROPEFFECT_MOVE, &effect);
    data->Release();
    folder->Release();
    ILFree(full);
}

bool DesktopGrid::CanDrop(const std::vector<std::wstring>& paths, const std::wstring& targetId) const {
    const GridCell* target = store_.Find(targetId);
    if (!target) return false;
    for (const auto& path : paths) {
        if (!PathExists(path) || IsSameOrChild(path, target->folder)) continue;
        if (PathIsDirectory(path) && IsSameOrChild(target->folder, path)) continue;
        return true;
    }
    return false;
}

void DesktopGrid::DropPaths(const std::vector<std::wstring>& paths, const std::wstring& targetId) {
    GridCell* target = store_.Find(targetId);
    if (!target) return;
    CreateDirectoryW(target->folder.c_str(), nullptr);
    std::vector<std::wstring> ordered = paths;
    std::sort(ordered.begin(), ordered.end(), [](const std::wstring& left, const std::wstring& right) {
        return left.size() < right.size();
    });
    std::vector<std::wstring> accepted;
    for (const auto& path : ordered) {
        if (!PathExists(path) || IsSameOrChild(path, target->folder)) continue;
        bool nested = false;
        for (const auto& existing : accepted) {
            if (IsSameOrChild(path, existing) && LowerCopy(path) != LowerCopy(existing)) {
                nested = true;
                break;
            }
        }
        if (nested) continue;
        bool protectedPath = false;
        if (PathIsDirectory(path)) {
            if (IsSameOrChild(store_.RootPath(), path)) protectedPath = true;
            for (const auto& cell : store_.Cells()) {
                if (IsSameOrChild(cell.folder, path)) {
                    protectedPath = true;
                    break;
                }
            }
        }
        if (protectedPath || (PathIsDirectory(path) && IsSameOrChild(target->folder, path))) continue;
        accepted.push_back(path);
    }

    int moved = 0;
    std::vector<std::wstring> errors;
    for (const auto& source : accepted) {
        std::wstring destination = UniqueDestination(source, target->folder);
        DWORD moveError = MovePath(source, destination);
        if (moveError == 0) {
            ++moved;
        } else {
            errors.push_back(FileName(source) + L"：" + ErrorText(moveError));
        }
    }
    RefreshAllCells();
    Redraw();
    if (!errors.empty()) {
        std::wstring message = L"以下项目移动失败：\n\n";
        for (size_t index = 0; index < errors.size() && index < 5; ++index) message += errors[index] + L"\n";
        if (errors.size() > 5) message += L"…";
        MessageBoxW(window_, message.c_str(), L"格子收纳", MB_OK | MB_ICONWARNING);
    }
    (void)moved;
}

bool DesktopGrid::IsStartupEnabled() const {
    return store_.StartupEnabled();
}

bool DesktopGrid::SetStartupEnabled(bool enabled) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) return false;
    LONG result = ERROR_SUCCESS;
    if (enabled) {
        wchar_t path[MAX_PATH * 2]{};
        GetModuleFileNameW(nullptr, path, MAX_PATH * 2);
        std::wstring command = L"\"" + std::wstring(path) + L"\" --startup";
        result = RegSetValueExW(key, L"DeskIconTool", 0, REG_SZ,
            reinterpret_cast<const BYTE*>(command.c_str()),
            static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    } else {
        result = RegDeleteValueW(key, L"DeskIconTool");
        if (result == ERROR_FILE_NOT_FOUND) result = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    if (result != ERROR_SUCCESS) return false;
    store_.SetStartupEnabled(enabled);
    std::wstring error;
    return store_.SaveConfig(error);
}

void DesktopGrid::ToggleVisibility() {
    showAll_ = !showAll_;
    if (showAll_) hiddenCells_.clear();
    if (window_) ShowWindow(window_, showAll_ ? SW_SHOWNOACTIVATE : SW_HIDE);
    if (showAll_) {
        CreateSurface();
        Redraw();
    } else {
        ReleaseIcons({});
        DestroySurface();
    }
}

LRESULT CALLBACK DesktopGrid::MouseHookProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION && hookApp_ && hookApp_->started_ && hookApp_->window_) {
        if (hookApp_->drawingCell_) {
            if (wParam == WM_RBUTTONDOWN) {
                hookApp_->suppressRightClickUntil_ = GetTickCount64() + 500;
                PostMessageW(hookApp_->window_, WM_CANCEL_DRAW, 0, 0);
            }
            return CallNextHookEx(nullptr, code, wParam, lParam);
        }
        if (wParam == WM_LBUTTONDOWN || wParam == WM_RBUTTONDOWN ||
            wParam == WM_MBUTTONDOWN || wParam == WM_XBUTTONDOWN) {
            const MSLLHOOKSTRUCT* info = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
            POINT point{ info->pt.x, info->pt.y };
            if (hookApp_->renameEdit_) {
                HWND target = WindowFromPoint(point);
                if (target != hookApp_->renameEdit_ && !IsChild(hookApp_->renameEdit_, target)) {
                    PostMessageW(hookApp_->window_, WM_FINISH_RENAME, 1, 0);
                }
            }
            GridCell* cell = hookApp_->showAll_ ? hookApp_->CellAtPoint(point) : nullptr;
            if (!cell && hookApp_->moveCellId_.empty() && hookApp_->resizeCellId_.empty() &&
                (!hookApp_->selectedCellId_.empty() || hookApp_->selectedFile_ != static_cast<size_t>(-1))) {
                PostMessageW(hookApp_->window_, WM_CLEAR_SELECTION, 0, 0);
            }
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

LRESULT CALLBACK DesktopGrid::KeyboardHookProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code != HC_ACTION || (wParam != WM_KEYDOWN && wParam != WM_SYSKEYDOWN) ||
        !hookApp_ || !hookApp_->started_ || !hookApp_->window_ || !hookApp_->showAll_ ||
        hookApp_->drawingCell_ || hookApp_->renameEdit_ || g_helpDialogOpen) {
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }
    const KBDLLHOOKSTRUCT* info = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
    bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    bool altDown = (GetKeyState(VK_MENU) & 0x8000) != 0;
    UINT key = 0;
    if (info->vkCode == VK_F2 && !ctrlDown && !shiftDown && !altDown) key = FILE_KEY_RENAME;
    else if (info->vkCode == VK_DELETE && !ctrlDown && !altDown) key = shiftDown ? FILE_KEY_DELETE_PERMANENT : FILE_KEY_DELETE;
    else if (info->vkCode == VK_RETURN && !ctrlDown && !shiftDown) key = altDown ? FILE_KEY_PROPERTIES : FILE_KEY_OPEN;
    else if (ctrlDown && !shiftDown && !altDown) {
        if (info->vkCode == 'C') key = FILE_KEY_COPY;
        else if (info->vkCode == 'X') key = FILE_KEY_CUT;
        else if (info->vkCode == 'V') key = FILE_KEY_PASTE;
        else if (info->vkCode == 'H') key = FILE_KEY_HIDE;
    }
    if (!key) return CallNextHookEx(nullptr, code, wParam, lParam);

    POINT point{};
    GetCursorPos(&point);
    HWND under = WindowFromPoint(point);
    bool onGrid = under == hookApp_->window_ ||
        (under && GetAncestor(under, GA_ROOT) == hookApp_->window_) ||
        (under && GetParent(under) == hookApp_->window_);
    if (!onGrid) return CallNextHookEx(nullptr, code, wParam, lParam);
    DesktopGrid::HitResult hit = hookApp_->HitTest(point);
    if (!hit.cell) return CallNextHookEx(nullptr, code, wParam, lParam);

    if (hit.area == HitArea::Title) {
        if (key == FILE_KEY_RENAME && !hit.cell->locked) {
            hookApp_->pendingRenameCellId_ = hit.cell->id;
            PostMessageW(hookApp_->window_, WM_F2_RENAME, 0, 0);
            return 1;
        }
        if (key == FILE_KEY_HIDE && hit.cell->id == hookApp_->selectedCellId_) {
            PostMessageW(hookApp_->window_, WM_TOGGLE_HIDE, 0, 0);
            return 1;
        }
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }
    if (key == FILE_KEY_HIDE) return CallNextHookEx(nullptr, code, wParam, lParam);

    bool onFile = hit.area == HitArea::File && hit.target;
    if (!onFile) {
        RECT contentArea = hookApp_->ClientRect(*hit.cell);
        if (key != FILE_KEY_PASTE || !hit.target || !PtInRect(&contentArea, point)) return CallNextHookEx(nullptr, code, wParam, lParam);
    }
    hookApp_->keyViewId_ = hit.target->id;
    hookApp_->keyFile_ = hit.file;
    hookApp_->keyPath_.clear();
    if (onFile) {
        auto view = hookApp_->views_.find(hit.target->id);
        if (view == hookApp_->views_.end() || hit.file >= view->second->files.size()) return CallNextHookEx(nullptr, code, wParam, lParam);
        hookApp_->keyPath_ = view->second->files[hit.file];
    }
    PostMessageW(hookApp_->window_, WM_FILE_KEY, key, 0);
    return 1;
}

LRESULT CALLBACK DesktopGrid::WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    DesktopGrid* app = reinterpret_cast<DesktopGrid*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        app = reinterpret_cast<DesktopGrid*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    if (!app) return DefWindowProcW(window, message, wParam, lParam);

    switch (message) {
    case WM_DIR_CHANGED: {
        auto it = app->watcherCells_.find(wParam);
        if (it != app->watcherCells_.end()) {
            app->dirtyCells_.insert(it->second);
            SetTimer(window, TIMER_REFRESH, 120, nullptr);
        }
        return 0;
    }
    case WM_BEGIN_FILE_DRAG: {
        std::wstring path = std::move(app->pendingDragPath_);
        app->pendingDragPath_.clear();
        if (!path.empty()) app->BeginFileDrag(path);
        return 0;
    }
    case WM_CLEAR_SELECTION:
        if (!app->drawingCell_ && (!app->selectedCellId_.empty() || app->selectedFile_ != static_cast<size_t>(-1))) {
            app->selectedCellId_.clear();
            app->selectedFile_ = static_cast<size_t>(-1);
            app->Redraw();
        }
        return 0;
    case WM_CANCEL_DRAW:
        app->CancelDrawCell();
        return 0;
    case WM_THUMBNAIL_READY:
        app->ApplyThumbnailResults();
        return 0;
    case WM_FINISH_RENAME:
        app->FinishInlineRename(wParam != 0);
        return 0;
    case WM_ROOT_RENAMED:
        if (app->rootWatcher_) app->OnRootFolderRenamed(app->rootWatcher_->TakeRenamedName());
        return 0;
    case WM_F2_RENAME: {
        std::wstring id = std::move(app->pendingRenameCellId_);
        app->pendingRenameCellId_.clear();
        if (!id.empty()) app->RenameCell(id);
        return 0;
    }
    case WM_TOGGLE_HIDE:
        if (app->showAll_) app->ToggleVisibility();
        return 0;
    case WM_FILE_KEY:
        app->HandleFileKey(wParam);
        return 0;
    case WM_CTLCOLOREDIT:
        if (app->renameEdit_ && reinterpret_cast<HWND>(lParam) == app->renameEdit_) {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, RGB(245, 245, 245));
            SetBkColor(dc, RGB(58, 61, 70));
            if (!app->renameEditBrush_) app->renameEditBrush_ = CreateSolidBrush(RGB(58, 61, 70));
            return reinterpret_cast<LRESULT>(app->renameEditBrush_);
        }
        break;
    case WM_INITMENUPOPUP:
    case WM_DRAWITEM:
    case WM_MEASUREITEM:
    case WM_MENUCHAR: {
        if (app->shellMenu3_ || app->shellMenu2_) {
            LRESULT result = 0;
            HRESULT hr = E_NOTIMPL;
            if (app->shellMenu3_) {
                hr = app->shellMenu3_->HandleMenuMsg2(message, wParam, lParam, &result);
            } else {
                hr = app->shellMenu2_->HandleMenuMsg(message, wParam, lParam);
            }
            if (SUCCEEDED(hr)) {
                if (message == WM_INITMENUPOPUP) return 0;
                if (message == WM_DRAWITEM || message == WM_MEASUREITEM) return TRUE;
                if (message == WM_MENUCHAR) return result;
            }
        }
        break;
    }
    case WM_TIMER:
        if (wParam == TIMER_STARTUP) {
            KillTimer(window, TIMER_STARTUP);
            app->StartGrid();
            return 0;
        }
        if (wParam == TIMER_REFRESH) {
            KillTimer(window, TIMER_REFRESH);
            auto dirty = app->dirtyCells_;
            app->dirtyCells_.clear();
            bool wallpaperAffected = false;
            for (const auto& id : dirty) {
                app->RefreshCell(id);
                if (app->IsWallpaperAffected(id)) wallpaperAffected = true;
            }
            if (wallpaperAffected) app->RebuildWallpaper(true);
            app->Redraw();
            return 0;
        }
        if (wParam == TIMER_ROOT_RENAME) {
            KillTimer(window, TIMER_ROOT_RENAME);
            app->StopRootWatcher();
            app->AcquireRootLock();
            return 0;
        }
        if (wParam == TIMER_WALLPAPER) {
            app->OnWallpaperTimer();
            return 0;
        }
        if (wParam == TIMER_THUMBNAIL) {
            KillTimer(window, TIMER_THUMBNAIL);
            app->thumbnailRedrawPending_ = false;
            app->Redraw();
            return 0;
        }
        break;
    case WM_TRAY_CALLBACK:
        if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) app->ShowTrayMenu();
        if (lParam == WM_LBUTTONUP || lParam == NIN_SELECT) {
            app->showAll_ = true;
            if (app->started_ && app->window_) ShowWindow(app->window_, SW_SHOWNOACTIVATE);
            app->Redraw();
        }
        return 0;
    case WM_DISPLAYCHANGE:
        app->UpdateVirtualScreen();
        if (app->started_) {
            MoveWindow(window, app->virtualScreen_.left, app->virtualScreen_.top,
                app->virtualScreen_.right - app->virtualScreen_.left,
                app->virtualScreen_.bottom - app->virtualScreen_.top, FALSE);
            app->DestroySurface();
            app->CreateSurface();
            app->Redraw();
        }
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_SETCURSOR:
        if (app->drawingCell_) {
            SetCursor(LoadCursorW(nullptr, IDC_CROSS));
            return TRUE;
        }
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        ValidateRect(window, nullptr);
        return 0;
    case WM_LBUTTONDOWN: {
        if (app->renameEdit_) app->FinishInlineRename(true);
        app->trackedDragPath_.clear();
        POINT point{ app->virtualScreen_.left + GET_X_LPARAM(lParam), app->virtualScreen_.top + GET_Y_LPARAM(lParam) };
        if (app->drawingCell_) {
            app->drawDragging_ = true;
            app->drawStart_ = point;
            app->drawEnd_ = point;
            SetCapture(window);
            SetCursor(LoadCursorW(nullptr, IDC_CROSS));
            app->Redraw();
            return 0;
        }
        DesktopGrid::HitResult hit = app->HitTest(point);
        if (!hit.cell) return 0;
        app->selectedCellId_ = hit.cell->id;
        app->selectedFile_ = hit.file;
        if (hit.area == DesktopGrid::HitArea::Lock) {
            app->ToggleLock(hit.cell->id);
            return 0;
        }
        if (hit.area == DesktopGrid::HitArea::Fold) {
            app->ToggleFold(hit.cell->id);
            return 0;
        }
        if (hit.area == DesktopGrid::HitArea::Children) {
            app->ToggleCollapse(hit.cell->id);
            return 0;
        }
        if (hit.area == DesktopGrid::HitArea::ChildItem) {
            if (hit.target) app->SelectActiveView(hit.cell->id, hit.target->id);
            app->Redraw();
            return 0;
        }
        if (hit.area == DesktopGrid::HitArea::SidebarDivider) {
            app->sidebarDragId_ = hit.cell->id;
            SetCapture(window);
            app->Redraw();
            return 0;
        }
        if (hit.area == DesktopGrid::HitArea::MenuScroll) {
            app->menuScrollDragId_ = hit.cell->id;
            app->UpdateMenuScrollFromPoint(hit.cell->id, point);
            SetCapture(window);
            return 0;
        }
        if (hit.area == DesktopGrid::HitArea::ContentScroll) {
            app->contentScrollDragId_ = hit.cell->id;
            app->UpdateContentScrollFromPoint(hit.cell->id, point);
            SetCapture(window);
            return 0;
        }
        SetCapture(window);
        if (hit.area == DesktopGrid::HitArea::Title && !hit.cell->locked) {
            app->moveCellId_ = hit.cell->id;
            app->dragStartRect_ = hit.cell->rect;
            app->dragStartPoint_ = point;
        } else if (hit.area == DesktopGrid::HitArea::Resize && !hit.cell->locked) {
            app->resizeCellId_ = hit.cell->id;
            app->dragStartRect_ = hit.cell->rect;
            app->dragStartPoint_ = point;
        }
        app->Redraw();
        if (hit.area == DesktopGrid::HitArea::File && hit.target) {
            auto view = app->views_.find(hit.target->id);
            if (view != app->views_.end() && hit.file < view->second->files.size()) {
                app->trackedDragPath_ = view->second->files[hit.file];
                app->trackedDragStart_ = POINT{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            }
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        POINT screen{ app->virtualScreen_.left + GET_X_LPARAM(lParam), app->virtualScreen_.top + GET_Y_LPARAM(lParam) };
        if (app->drawingCell_) {
            if (app->drawDragging_ && (screen.x != app->drawEnd_.x || screen.y != app->drawEnd_.y)) {
                app->drawEnd_ = screen;
                app->Redraw();
            }
            SetCursor(LoadCursorW(nullptr, IDC_CROSS));
            return 0;
        }
        if (!app->trackedDragPath_.empty()) {
            if (!(wParam & MK_LBUTTON)) {
                app->trackedDragPath_.clear();
            } else {
                int dx = GET_X_LPARAM(lParam) - app->trackedDragStart_.x;
                int dy = GET_Y_LPARAM(lParam) - app->trackedDragStart_.y;
                int thresholdX = (std::max)(4, GetSystemMetrics(SM_CXDRAG));
                int thresholdY = (std::max)(4, GetSystemMetrics(SM_CYDRAG));
                if (std::abs(dx) >= thresholdX || std::abs(dy) >= thresholdY) {
                    app->pendingDragPath_ = std::move(app->trackedDragPath_);
                    app->trackedDragPath_.clear();
                    ReleaseCapture();
                    PostMessageW(window, WM_BEGIN_FILE_DRAG, 0, 0);
                }
                return 0;
            }
        }
        if (!app->contentScrollDragId_.empty()) {
            app->UpdateContentScrollFromPoint(app->contentScrollDragId_, screen);
            return 0;
        }
        if (!app->menuScrollDragId_.empty()) {
            app->UpdateMenuScrollFromPoint(app->menuScrollDragId_, screen);
            return 0;
        }
        if (!app->sidebarDragId_.empty()) {
            GridCell* cell = app->store_.Find(app->sidebarDragId_);
            if (cell) {
                RECT view = app->ViewRect(*cell);
                int width = static_cast<int>(screen.x) - (static_cast<int>(view.left) + 8 + 4);
                int maxWidth = (std::max)(72, static_cast<int>(view.right - view.left) - 100);
                width = (std::max)(72, (std::min)(width, maxWidth));
                if (cell->sidebarWidth != width) {
                    cell->sidebarWidth = width;
                    app->Redraw();
                }
            }
            return 0;
        }
        if (!app->moveCellId_.empty()) {
            GridCell* cell = app->store_.Find(app->moveCellId_);
            if (cell) {
                RECT rect = app->dragStartRect_;
                OffsetRect(&rect, screen.x - app->dragStartPoint_.x, screen.y - app->dragStartPoint_.y);
                int width = rect.right - rect.left;
                int height = rect.bottom - rect.top;
                if (rect.left < app->virtualScreen_.left) rect.left = app->virtualScreen_.left;
                if (rect.top < app->virtualScreen_.top) rect.top = app->virtualScreen_.top;
                if (rect.left + width > app->virtualScreen_.right) rect.left = app->virtualScreen_.right - width;
                if (rect.top + height > app->virtualScreen_.bottom) rect.top = app->virtualScreen_.bottom - height;
                rect.right = rect.left + width;
                rect.bottom = rect.top + height;
                app->SnapMove(rect);
                cell->rect = rect;
                app->Redraw();
            }
            return 0;
        }
        if (!app->resizeCellId_.empty()) {
            GridCell* cell = app->store_.Find(app->resizeCellId_);
            if (cell) {
                int dx = static_cast<int>(screen.x - app->dragStartPoint_.x);
                int dy = static_cast<int>(screen.y - app->dragStartPoint_.y);
                int absX = dx < 0 ? -dx : dx;
                int absY = dy < 0 ? -dy : dy;
                if (absX < 3 && absY < 3) return 0;
                int startWidth = app->dragStartRect_.right - app->dragStartRect_.left;
                int startHeight = app->dragStartRect_.bottom - app->dragStartRect_.top;
                int width = (std::max)(220, startWidth + dx);
                int height = (std::max)(170, startHeight + dy);
                width = (std::min)(width, static_cast<int>(app->virtualScreen_.right - cell->rect.left));
                height = (std::min)(height, static_cast<int>(app->virtualScreen_.bottom - cell->rect.top));
                cell->rect.left = app->dragStartRect_.left;
                cell->rect.top = app->dragStartRect_.top;
                app->SnapResize(*cell, width, height);
                cell->rect.right = cell->rect.left + width;
                cell->rect.bottom = cell->rect.top + height;
                app->Redraw();
            }
            return 0;
        }
        DesktopGrid::HitResult hit = app->HitTest(screen);
        std::wstring hover = hit.cell ? hit.cell->id : std::wstring{};
        std::wstring hoverTitle;
        if (hit.cell) {
            RECT view = app->ViewRect(*hit.cell);
            if (screen.y < view.top + 36) hoverTitle = hit.cell->id;
        }
        if (hover != app->hoverCellId_ || hoverTitle != app->hoverTitleCellId_) {
            app->hoverCellId_ = hover;
            app->hoverTitleCellId_ = hoverTitle;
            app->Redraw();
        }
        if (hit.area == DesktopGrid::HitArea::Title && !hit.cell->locked) SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
        else if (hit.area == DesktopGrid::HitArea::Resize && !hit.cell->locked) SetCursor(LoadCursorW(nullptr, IDC_SIZENWSE));
        else if (hit.area == DesktopGrid::HitArea::SidebarDivider) SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
        else SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, window, 0 };
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_LBUTTONUP:
        if (app->drawingCell_) {
            app->FinishDrawCell();
            return 0;
        }
        app->trackedDragPath_.clear();
        if (!app->moveCellId_.empty() || !app->resizeCellId_.empty() || !app->sidebarDragId_.empty()) app->store_.Save();
        app->moveCellId_.clear();
        app->resizeCellId_.clear();
        app->sidebarDragId_.clear();
        app->menuScrollDragId_.clear();
        app->contentScrollDragId_.clear();
        app->snapXActive_ = false;
        app->snapYActive_ = false;
        ReleaseCapture();
        return 0;
    case WM_MOUSEWHEEL: {
        if (app->renameEdit_) app->FinishInlineRename(true);
        POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        GridCell* cell = app->CellAtPoint(point);
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        if (cell && delta != 0) {
            bool overMenu = false;
            if (app->HasChildMenu(*cell)) {
                RECT side = app->SidebarRect(*cell);
                RECT menuZone{ side.left, side.top, side.right + 10, side.bottom };
                overMenu = PtInRect(&menuZone, point);
            }
            if (overMenu) {
                int maxScroll = app->MaxMenuScroll(*cell);
                if (maxScroll > 0) {
                    int scroll = app->MenuScrollValue(*cell) - (delta / WHEEL_DELTA) * 84;
                    scroll = (std::max)(0, (std::min)(scroll, maxScroll));
                    app->menuScroll_[cell->id] = scroll;
                    app->Redraw();
                }
            } else {
                const GridCell* active = app->ActiveViewCell(*cell);
                std::wstring viewId = active ? active->id : cell->id;
                int maxScroll = app->MaxContentScroll(*cell);
                if (maxScroll > 0) {
                    int scroll = app->ContentScrollValue(*cell) - (delta / WHEEL_DELTA) * 84;
                    scroll = (std::max)(0, (std::min)(scroll, maxScroll));
                    app->contentScroll_[viewId] = scroll;
                    app->Redraw();
                }
            }
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        app->trackedDragPath_.clear();
        POINT point{ app->virtualScreen_.left + GET_X_LPARAM(lParam), app->virtualScreen_.top + GET_Y_LPARAM(lParam) };
        if (app->drawingCell_) {
            app->drawDragging_ = true;
            app->drawStart_ = point;
            app->drawEnd_ = point;
            SetCapture(window);
            SetCursor(LoadCursorW(nullptr, IDC_CROSS));
            app->Redraw();
            return 0;
        }
        DesktopGrid::HitResult hit = app->HitTest(point);
        if (!hit.cell) return 0;
        if (hit.area == DesktopGrid::HitArea::File && hit.target) {
            auto view = app->views_.find(hit.target->id);
            if (view != app->views_.end() && hit.file < view->second->files.size()) app->OpenPath(view->second->files[hit.file]);
        } else if (hit.area == DesktopGrid::HitArea::ChildItem && hit.target) {
            app->SelectActiveView(hit.cell->id, hit.target->id);
            app->Redraw();
        } else if (hit.area == DesktopGrid::HitArea::Title) {
            if (app->HasChildren(hit.cell->id)) app->ToggleCollapse(hit.cell->id);
            else app->OpenFolder(hit.cell->folder);
        }
        return 0;
    }
    case WM_RBUTTONDOWN: {
        if (app->renameEdit_) app->FinishInlineRename(true);
        app->trackedDragPath_.clear();
        if (app->drawingCell_) {
            app->suppressRightClickUntil_ = 0;
            app->CancelDrawCell();
            return 0;
        }
        if (app->suppressRightClickUntil_ && GetTickCount64() <= app->suppressRightClickUntil_) {
            app->suppressRightClickUntil_ = 0;
            return 0;
        }
        POINT point{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ClientToScreen(window, &point);
        app->ShowGridMenu(point);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (!app->hoverCellId_.empty() || !app->hoverTitleCellId_.empty()) {
            app->hoverCellId_.clear();
            app->hoverTitleCellId_.clear();
            app->Redraw();
        }
        return 0;
    case WM_CAPTURECHANGED:
        app->trackedDragPath_.clear();
        if (app->drawDragging_) {
            app->CancelDrawCell();
            return 0;
        }
        if (!app->moveCellId_.empty() || !app->resizeCellId_.empty() || !app->sidebarDragId_.empty()) app->store_.Save();
        app->moveCellId_.clear();
        app->resizeCellId_.clear();
        app->sidebarDragId_.clear();
        app->menuScrollDragId_.clear();
        app->contentScrollDragId_.clear();
        app->snapXActive_ = false;
        app->snapYActive_ = false;
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE && app->drawingCell_) {
            app->CancelDrawCell();
            return 0;
        }
        if (wParam == VK_ESCAPE && (!app->sidebarDragId_.empty() || !app->menuScrollDragId_.empty() ||
            !app->contentScrollDragId_.empty())) {
            app->sidebarDragId_.clear();
            app->menuScrollDragId_.clear();
            app->contentScrollDragId_.clear();
            ReleaseCapture();
            return 0;
        }
        if (wParam == VK_ESCAPE && (!app->moveCellId_.empty() || !app->resizeCellId_.empty())) {
            if (GridCell* cell = app->store_.Find(!app->moveCellId_.empty() ? app->moveCellId_ : app->resizeCellId_)) cell->rect = app->dragStartRect_;
            app->moveCellId_.clear();
            app->resizeCellId_.clear();
            app->snapXActive_ = false;
            app->snapYActive_ = false;
            app->Redraw();
        }
        return 0;
    case WM_COMMAND:
        app->OnCommand(wParam);
        return 0;
    case WM_CLOSE:
        PostQuitMessage(0);
        return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        break;
    }
    if (app->taskbarCreated_ && message == app->taskbarCreated_) {
        if (app->window_) {
            NOTIFYICONDATAW icon{};
            icon.cbSize = sizeof(icon);
            icon.hWnd = app->window_;
            icon.uID = 1;
            icon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
            icon.uCallbackMessage = WM_TRAY_CALLBACK;
            icon.hIcon = LoadIconW(app->instance_, MAKEINTRESOURCEW(IDI_APP_ICON));
            wcscpy_s(icon.szTip, L"格子收纳");
            Shell_NotifyIconW(NIM_ADD, &icon);
            app->trayAdded_ = true;
        }
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void DesktopGrid::AddTray() {
    if (!window_) return;
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = window_;
    icon.uID = 1;
    icon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    icon.uCallbackMessage = WM_TRAY_CALLBACK;
    icon.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(IDI_APP_ICON));
    wcscpy_s(icon.szTip, L"格子收纳");
    if (Shell_NotifyIconW(NIM_ADD, &icon)) trayAdded_ = true;
}
