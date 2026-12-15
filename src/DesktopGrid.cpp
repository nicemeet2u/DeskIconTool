#include "DesktopGrid.h"
#include "resource.h"

#include <commdlg.h>
#include <gdiplus.h>
#include <oleidl.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <windowsx.h>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <cwchar>
#include <functional>
#include <iterator>

namespace {

constexpr UINT WM_DIR_CHANGED = WM_APP + 1;
constexpr UINT WM_TRAY_CALLBACK = WM_APP + 2;
constexpr UINT WM_BEGIN_FILE_DRAG = WM_APP + 3;
constexpr UINT WM_CLEAR_SELECTION = WM_APP + 4;
constexpr UINT WM_CANCEL_DRAW = WM_APP + 5;
constexpr UINT_PTR TIMER_STARTUP = 1;
constexpr UINT_PTR TIMER_REFRESH = 2;
constexpr int IDC_NAME_EDIT = 1001;
constexpr int IDC_BORDER_START_COLOR = 1002;
constexpr int IDC_BORDER_START_TRANSPARENT = 1003;
constexpr int IDC_BORDER_END_COLOR = 1004;
constexpr int IDC_BORDER_END_TRANSPARENT = 1005;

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
    CMD_OPEN_ROOT,
    CMD_STARTUP,
    CMD_EXIT
};

const wchar_t* g_colorDialogTitle = nullptr;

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
        GridCell* cell = app_.CellAtPoint({ point.x, point.y });
        std::wstring id = cell && app_.CanDrop(paths, cell->id) ? cell->id : std::wstring{};
        app_.SetDropCell(id);
        *effect = id.empty() ? DROPEFFECT_NONE : DROPEFFECT_MOVE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragOver(DWORD keyState, POINTL point, DWORD* effect) override {
        GridCell* cell = app_.CellAtPoint({ point.x, point.y });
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
        GridCell* cell = app_.CellAtPoint({ point.x, point.y });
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

struct InputDialogContext {
    std::wstring initial;
    std::wstring result;
    bool confirmed = false;
};

struct BorderDialogContext {
    COLORREF startColor = RGB(255, 200, 222);
    COLORREF endColor = RGB(246, 162, 198);
    bool startTransparent = false;
    bool endTransparent = false;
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
            context->startTransparent = SendMessageW(GetDlgItem(window, IDC_BORDER_START_TRANSPARENT), BM_GETCHECK, 0, 0) == BST_CHECKED;
            context->endTransparent = SendMessageW(GetDlgItem(window, IDC_BORDER_END_TRANSPARENT), BM_GETCHECK, 0, 0) == BST_CHECKED;
            context->confirmed = true;
            DestroyWindow(window);
            return 0;
        }
        if (id == IDCANCEL) {
            DestroyWindow(window);
            return 0;
        }
        if (id == IDC_BORDER_START_TRANSPARENT || id == IDC_BORDER_END_TRANSPARENT) {
            bool start = id == IDC_BORDER_START_TRANSPARENT;
            HWND check = GetDlgItem(window, id);
            HWND button = GetDlgItem(window, start ? IDC_BORDER_START_COLOR : IDC_BORDER_END_COLOR);
            EnableWindow(button, SendMessageW(check, BM_GETCHECK, 0, 0) != BST_CHECKED);
            InvalidateRect(button, nullptr, TRUE);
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
                SendMessageW(GetDlgItem(window, start ? IDC_BORDER_START_TRANSPARENT : IDC_BORDER_END_TRANSPARENT), BM_SETCHECK, BST_UNCHECKED, 0);
                EnableWindow(GetDlgItem(window, id), TRUE);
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

DesktopGrid::CellView::~CellView() {
    for (Gdiplus::Bitmap* icon : icons) delete icon;
}

HHOOK DesktopGrid::mouseHook_ = nullptr;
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
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    AddTray();
    hookApp_ = this;
    mouseHook_ = SetWindowsHookExW(WH_MOUSE_LL, &DesktopGrid::MouseHookProc, instance_, 0);
    if (delayedStartup) SetTimer(window_, TIMER_STARTUP, 10000, nullptr);
    else StartGrid();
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
    if (hookApp_ == this) hookApp_ = nullptr;
    if (window_ && IsWindow(window_)) {
        if (GetCapture() == window_) ReleaseCapture();
        KillTimer(window_, TIMER_STARTUP);
        KillTimer(window_, TIMER_REFRESH);
    }
    StopAllWatchers();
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
    DestroySurface();
    if (gdiplusToken_) {
        Gdiplus::GdiplusShutdown(gdiplusToken_);
        gdiplusToken_ = 0;
    }
    UnregisterClassW(L"DeskIconToolGridWindow", instance_);
    UnregisterClassW(L"DeskIconToolInputDialog", instance_);
    UnregisterClassW(L"DeskIconToolBorderDialog", instance_);
    started_ = false;
    moveCellId_.clear();
    resizeCellId_.clear();
    trackedDragPath_.clear();
    pendingDragPath_.clear();
    hoverCellId_.clear();
    dropCellId_.clear();
    contextCellId_.clear();
    selectedCellId_.clear();
    selectedFile_ = static_cast<size_t>(-1);
    drawingCell_ = false;
    drawDragging_ = false;
    drawStart_ = {};
    drawEnd_ = {};
    suppressRightClickUntil_ = 0;
}

void DesktopGrid::StartGrid() {
    if (started_) return;
    started_ = true;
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
    RebuildRegion();
    Redraw();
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
    std::vector<std::wstring> files;
    std::wstring pattern = cell->folder + L"\\*";
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileExW(pattern.c_str(), FindExInfoStandard, &data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            std::wstring name = data.cFileName;
            if (name == L"." || name == L"..") continue;
            files.push_back(cell->folder + L"\\" + name);
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
    std::sort(files.begin(), files.end(), [](const std::wstring& left, const std::wstring& right) {
        return CompareStringOrdinal(LowerCopy(left).c_str(), -1, LowerCopy(right).c_str(), -1, TRUE) == CSTR_LESS_THAN;
    });

    auto view = std::make_unique<CellView>();
    view->files = std::move(files);
    for (const auto& path : view->files) {
        SHFILEINFOW info{};
        HICON icon = nullptr;
        SHGetFileInfoW(path.c_str(), 0, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON);
        icon = info.hIcon;
        Gdiplus::Bitmap* bitmap = icon ? Gdiplus::Bitmap::FromHICON(icon) : nullptr;
        if (icon) DestroyIcon(icon);
        view->icons.push_back(bitmap);
    }
    views_[id] = std::move(view);
    if (selectedCellId_ == id && selectedFile_ >= views_[id]->files.size()) selectedFile_ = static_cast<size_t>(-1);
}

void DesktopGrid::RefreshAllCells() {
    for (const auto& cell : store_.Cells()) RefreshCell(cell.id);
}

void DesktopGrid::ClearView(const std::wstring& id) {
    views_.erase(id);
}

bool DesktopGrid::IsVisible(const GridCell& cell) const {
    if (cell.parentId.empty()) return true;
    const GridCell* parent = store_.Find(cell.parentId);
    return parent && !parent->collapsed && !parent->folded && IsVisible(*parent);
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

RECT DesktopGrid::ViewRect(const GridCell& cell) const {
    RECT rect = cell.rect;
    if (cell.folded) rect.bottom = rect.top + 36;
    return rect;
}

std::vector<GridCell*> DesktopGrid::VisibleCells() {
    std::vector<GridCell*> result;
    for (auto& cell : store_.Cells()) if (IsVisible(cell)) result.push_back(&cell);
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

RECT DesktopGrid::FileRect(const GridCell& cell, size_t index) const {
    int width = cell.rect.right - cell.rect.left;
    int columns = (std::max)(1, (width - 20) / 76);
    int column = static_cast<int>(index % columns);
    int row = static_cast<int>(index / columns);
    return { cell.rect.left + 10 + column * 76, cell.rect.top + 44 + row * 70,
        cell.rect.left + 10 + column * 76 + 76, cell.rect.top + 44 + row * 70 + 66 };
}

RECT DesktopGrid::ClientRect(const GridCell& cell) const {
    return { cell.rect.left + 8, cell.rect.top + 40, cell.rect.right - 8, cell.rect.bottom - 8 };
}

DesktopGrid::HitResult DesktopGrid::HitTest(POINT point) {
    HitResult result;
    result.cell = CellAtPoint(point);
    if (!result.cell) return result;
    GridCell* cell = result.cell;
    RECT view = ViewRect(*cell);
    if (point.y < view.top + 36 && point.x < view.left + 32) {
        result.area = HitArea::Fold;
        return result;
    }
    if (!cell->folded && HasChildren(cell->id) && point.y < view.top + 36 &&
        point.x >= view.right - 34 && point.x < view.right - 6) {
        result.area = HitArea::Children;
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
    auto viewIt = views_.find(cell->id);
    if (viewIt != views_.end()) {
        for (size_t index = 0; index < viewIt->second->files.size(); ++index) {
            RECT rect = FileRect(*cell, index);
            if (PtInRect(&rect, point)) {
                result.area = HitArea::File;
                result.file = index;
                return result;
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
    bool drop = dropCellId_ == cell.id;
    Gdiplus::Color backgroundTop = drop ? Gdiplus::Color(226, 42, 84, 64) : Gdiplus::Color(216, 44, 46, 52);
    Gdiplus::Color backgroundBottom = drop ? Gdiplus::Color(226, 29, 65, 49) : Gdiplus::Color(216, 26, 28, 33);
    Gdiplus::Color border = drop ? Gdiplus::Color(235, 105, 205, 155) : Gdiplus::Color(0, 0, 0, 0);

    Gdiplus::GraphicsPath path;
    AddRoundRect(path, rect, 12.0f);
    Gdiplus::LinearGradientBrush brush(rect, backgroundTop, backgroundBottom, Gdiplus::LinearGradientModeVertical);
    graphics.FillPath(&brush, &path);
    graphics.SetClip(&path, Gdiplus::CombineModeIntersect);

    if (!cell.folded) {
        Gdiplus::Pen separator(Gdiplus::Color(52, 255, 255, 255), 1.0f);
        graphics.DrawLine(&separator, rect.X, rect.Y + 36, rect.GetRight(), rect.Y + 36);
    }

    Gdiplus::FontFamily family(L"Segoe UI");
    Gdiplus::Font titleFont(&family, 14.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font fileFont(&family, 11.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font hintFont(&family, 11.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat titleFormat;
    titleFormat.SetAlignment(Gdiplus::StringAlignmentNear);
    titleFormat.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    titleFormat.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    Gdiplus::SolidBrush titleBrush(Gdiplus::Color(255, 245, 245, 245));
    Gdiplus::RectF titleRect(rect.X + 32, rect.Y + 3, rect.Width - 98, 30);
    graphics.DrawString(cell.name.c_str(), -1, &titleFont, titleRect, &titleFormat, &titleBrush);

    DrawArrow(graphics, { rect.X + 11, rect.Y + 11, 14, 14 }, cell.folded);
    bool children = HasChildren(cell.id);
    if (children && !cell.folded) DrawArrow(graphics, { rect.GetRight() - 27, rect.Y + 11, 14, 14 }, cell.collapsed);
    if (cell.locked) DrawLock(graphics, { rect.GetRight() - 50, rect.Y + 11, 13, 14 });

    auto viewIt = views_.find(cell.id);
    if (!cell.folded) {
        bool empty = viewIt == views_.end() || viewIt->second->files.empty();
        if (empty) {
            Gdiplus::StringFormat format;
            format.SetAlignment(Gdiplus::StringAlignmentCenter);
            format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            Gdiplus::SolidBrush hintBrush(Gdiplus::Color(125, 214, 217, 224));
            graphics.DrawString(L"拖入文件或文件夹", -1, &hintFont,
                Gdiplus::RectF(rect.X + 10, rect.Y + 44, rect.Width - 20, rect.Height - 54), &format, &hintBrush);
        } else {
            size_t visibleCount = 0;
            for (size_t index = 0; index < viewIt->second->files.size(); ++index) {
                RECT item = FileRect(cell, index);
                if (item.top > cell.rect.bottom - 8) break;
                ++visibleCount;
                Gdiplus::RectF itemRect(static_cast<float>(item.left - virtualScreen_.left),
                    static_cast<float>(item.top - virtualScreen_.top),
                    static_cast<float>(item.right - item.left),
                    static_cast<float>(item.bottom - item.top));
                if (selected && selectedFile_ == index) {
                    Gdiplus::SolidBrush selection(Gdiplus::Color(48, 255, 255, 255));
                    Gdiplus::GraphicsPath selectionPath;
                    AddRoundRect(selectionPath, itemRect, 6.0f);
                    graphics.FillPath(&selection, &selectionPath);
                }
                if (index < viewIt->second->icons.size() && viewIt->second->icons[index]) {
                    Gdiplus::Image* image = viewIt->second->icons[index];
                    graphics.DrawImage(image, Gdiplus::RectF(
                        itemRect.X + (itemRect.Width - 32) / 2, itemRect.Y, 32, 32));
                }
                Gdiplus::StringFormat format;
                format.SetAlignment(Gdiplus::StringAlignmentCenter);
                format.SetLineAlignment(Gdiplus::StringAlignmentNear);
                format.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
                format.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
                Gdiplus::SolidBrush textBrush(Gdiplus::Color(242, 242, 243, 246));
                std::wstring name = FileName(viewIt->second->files[index]);
                Gdiplus::RectF textRect(itemRect.X, itemRect.Y + 35, itemRect.Width, 28);
                graphics.DrawString(name.c_str(), -1, &fileFont, textRect, &format, &textBrush);
            }
            if (visibleCount < viewIt->second->files.size()) {
                Gdiplus::SolidBrush moreBrush(Gdiplus::Color(160, 200, 200, 200));
                graphics.DrawString(L"…", -1, &fileFont,
                    Gdiplus::PointF(rect.X + 12, rect.GetBottom() - 24), &moreBrush);
            }
        }
    }

    graphics.ResetClip();
    Gdiplus::RectF borderRect(rect.X + 1.5f, rect.Y + 1.5f, rect.Width - 3.0f, rect.Height - 3.0f);
    Gdiplus::GraphicsPath borderPath;
    AddRoundRect(borderPath, borderRect, 10.5f);
    if (selected && !drop) {
        bool startTransparent = store_.BorderStartTransparent();
        bool endTransparent = store_.BorderEndTransparent();
        if (!startTransparent || !endTransparent) {
            COLORREF borderStart = store_.BorderStart();
            COLORREF borderEnd = store_.BorderEnd();
            Gdiplus::Color startColor(startTransparent ? 0 : 255,
                GetRValue(borderStart), GetGValue(borderStart), GetBValue(borderStart));
            Gdiplus::Color endColor(endTransparent ? 0 : 255,
                GetRValue(borderEnd), GetGValue(borderEnd), GetBValue(borderEnd));
            Gdiplus::LinearGradientBrush focusBrush(borderRect, startColor, endColor,
                Gdiplus::LinearGradientModeForwardDiagonal);
            Gdiplus::Pen borderPen(&focusBrush, 2.0f);
            graphics.DrawPath(&borderPen, &borderPath);
        }
    } else if (drop) {
        Gdiplus::Pen borderPen(border, 1.8f);
        graphics.DrawPath(&borderPen, &borderPath);
    }

    if (!cell.locked && !cell.folded) {
        Gdiplus::Pen handle(Gdiplus::Color(100, 220, 222, 228), 1.0f);
        for (int index = 0; index < 3; ++index) {
            float offset = static_cast<float>(5 + index * 4);
            graphics.DrawLine(&handle, rect.GetRight() - offset, rect.GetBottom() - 4,
                rect.GetRight() - 4, rect.GetBottom() - offset);
        }
    }
}

void DesktopGrid::DrawLock(Gdiplus::Graphics& graphics, const Gdiplus::RectF& rect) {
    Gdiplus::Pen pen(Gdiplus::Color(235, 235, 235, 235), 1.4f);
    graphics.DrawArc(&pen, rect.X + 2, rect.Y, rect.Width - 4, rect.Height * 0.75f, 180, 180);
    Gdiplus::SolidBrush brush(Gdiplus::Color(235, 235, 235, 235));
    graphics.FillRectangle(&brush, rect.X + 1, rect.Y + rect.Height * 0.45f, rect.Width - 2, rect.Height * 0.55f);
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

void DesktopGrid::NewCell(const std::wstring& parentId) {
    GridCell cell;
    cell.name = store_.NextCellName(L"新格子");
    if (!parentId.empty()) {
        GridCell* parent = store_.Find(parentId);
        if (!parent) return;
        cell.parentId = parentId;
        cell.rect = { parent->rect.left + 28, parent->rect.top + 28,
            parent->rect.left + 448, parent->rect.top + 328 };
        parent->collapsed = false;
        parent->folded = false;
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
    Redraw();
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
    cell.name = store_.NextCellName(L"新格子");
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
}

void DesktopGrid::RenameCell(const std::wstring& id) {
    GridCell* cell = store_.Find(id);
    if (!cell || cell->locked) return;
    std::wstring name;
    if (!PromptName(L"重命名格子", cell->name, name) || !LayoutStore::IsValidName(name)) return;
    std::wstring error;
    if (!store_.RenameCell(id, name, error)) {
        MessageBoxW(window_, (L"重命名失败：" + error).c_str(), L"格子收纳", MB_OK | MB_ICONWARNING);
        return;
    }
    StartWatcher(*cell);
    RefreshCell(id);
    Redraw();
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
    for (const auto& item : ids) {
        GridCell* removing = store_.Find(item);
        if (removing && removing->locked) {
            MessageBoxW(window_, L"子格子中有锁定格子，请先解锁。", L"格子收纳", MB_OK | MB_ICONWARNING);
            return;
        }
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
    }
    if (std::find(ids.begin(), ids.end(), selectedCellId_) != ids.end()) {
        selectedCellId_.clear();
        selectedFile_ = static_cast<size_t>(-1);
    }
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
    context.startTransparent = store_.BorderStartTransparent();
    context.endTransparent = store_.BorderEndTransparent();
    RECT owner{};
    GetWindowRect(window_, &owner);
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_TOPMOST;
    RECT windowRect{ 0, 0, 360, 214 };
    AdjustWindowRectEx(&windowRect, style, FALSE, exStyle);
    int width = windowRect.right - windowRect.left;
    int height = windowRect.bottom - windowRect.top;
    int x = owner.left + (owner.right - owner.left - width) / 2;
    int y = owner.top + (owner.bottom - owner.top - height) / 2;
    HWND dialog = CreateWindowExW(exStyle, dialogClass.lpszClassName,
        L"修改边框颜色", style, x, y, width, height,
        window_, nullptr, instance_, &context);
    if (!dialog) return;

    CreateWindowExW(0, L"STATIC", L"渐变起始颜色：", WS_CHILD | WS_VISIBLE,
        20, 24, 96, 22, dialog, nullptr, instance_, nullptr);
    HWND startButton = CreateWindowExW(0, L"BUTTON", BorderColorLabel(context.startColor).c_str(),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 120, 20, 130, 28, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BORDER_START_COLOR)), instance_, nullptr);
    HWND startTransparent = CreateWindowExW(0, L"BUTTON", L"透明",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 260, 22, 64, 24, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BORDER_START_TRANSPARENT)), instance_, nullptr);
    SendMessageW(startTransparent, BM_SETCHECK, context.startTransparent ? BST_CHECKED : BST_UNCHECKED, 0);
    if (context.startTransparent) EnableWindow(startButton, FALSE);

    CreateWindowExW(0, L"STATIC", L"渐变结束颜色：", WS_CHILD | WS_VISIBLE,
        20, 64, 96, 22, dialog, nullptr, instance_, nullptr);
    HWND endButton = CreateWindowExW(0, L"BUTTON", BorderColorLabel(context.endColor).c_str(),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 120, 60, 130, 28, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BORDER_END_COLOR)), instance_, nullptr);
    HWND endTransparent = CreateWindowExW(0, L"BUTTON", L"透明",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 260, 62, 64, 24, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BORDER_END_TRANSPARENT)), instance_, nullptr);
    SendMessageW(endTransparent, BM_SETCHECK, context.endTransparent ? BST_CHECKED : BST_UNCHECKED, 0);
    if (context.endTransparent) EnableWindow(endButton, FALSE);

    CreateWindowExW(0, L"STATIC", L"勾选“透明”后该端颜色不显示。\n起始和结束都为透明时，选中边框不可见。",
        WS_CHILD | WS_VISIBLE, 20, 106, width - 40, 42, dialog, nullptr, instance_, nullptr);
    CreateWindowExW(0, L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        180, 164, 78, 30, dialog, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)), instance_, nullptr);
    CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        264, 164, 78, 30, dialog, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)), instance_, nullptr);

    HFONT font = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_ROMAN, L"宋体");
    if (font) EnumChildWindows(dialog, &ApplyDialogFont, reinterpret_cast<LPARAM>(font));

    EnableWindow(window_, FALSE);
    ShowWindow(dialog, SW_SHOW);
    UpdateWindow(dialog);
    SetFocus(IsWindowEnabled(startButton) ? startButton : startTransparent);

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
    store_.SetBorderColors(context.startColor, context.endColor, context.startTransparent, context.endTransparent);
    store_.Save();
    Redraw();
}

void DesktopGrid::ShowGridMenu(POINT point) {
    GridCell* cell = CellAtPoint(point);
    contextCellId_ = cell ? cell->id : std::wstring{};
    contextFile_ = static_cast<size_t>(-1);
    if (cell) {
        selectedCellId_ = cell->id;
        HitResult hit = HitTest(point);
        contextFile_ = hit.file;
        selectedFile_ = hit.file;
        Redraw();
    }

    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    if (cell && contextFile_ != static_cast<size_t>(-1) && cell) {
        auto view = views_.find(cell->id);
        if (view != views_.end() && contextFile_ < view->second->files.size()) {
            AppendMenuW(menu, MF_STRING, CMD_OPEN_FILE, L"打开");
            AppendMenuW(menu, MF_STRING, CMD_SHOW_IN_FOLDER, L"打开文件所在文件夹");
            AppendMenuW(menu, MF_STRING, CMD_COPY_PATH, L"复制路径");
        }
    } else if (cell) {
        AppendMenuW(menu, MF_STRING, CMD_NEW_CHILD, L"新建子格子");
        AppendMenuW(menu, MF_STRING, CMD_OPEN_FOLDER, L"打开格子文件夹");
        if (HasChildren(cell->id)) AppendMenuW(menu, MF_STRING, CMD_TOGGLE_COLLAPSE, cell->collapsed ? L"展开子格子" : L"折叠子格子");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (cell->locked ? MF_CHECKED : 0), CMD_TOGGLE_LOCK, cell->locked ? L"解锁格子" : L"锁定格子");
        AppendMenuW(menu, MF_STRING | (cell->locked ? MF_GRAYED : 0), CMD_RENAME, L"重命名格子");
        AppendMenuW(menu, MF_STRING | (cell->locked ? MF_GRAYED : 0), CMD_DELETE, L"删除格子");
    } else {
        AppendMenuW(menu, MF_STRING, CMD_NEW_TOP, L"新建格子");
        AppendMenuW(menu, MF_STRING, CMD_OPEN_ROOT, L"打开格子根目录");
    }
    SetForegroundWindow(window_);
    UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, window_, nullptr);
    DestroyMenu(menu);
    PostMessageW(window_, WM_NULL, 0, 0);
    if (command) OnCommand(command);
}

void DesktopGrid::ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, CMD_NEW_TOP, L"新建格子");
    AppendMenuW(menu, MF_STRING, CMD_DRAW_CELL, L"画新格子");
    AppendMenuW(menu, MF_STRING, CMD_SHOW_HIDE, showAll_ ? L"隐藏全部格子" : L"显示全部格子");
    AppendMenuW(menu, MF_STRING, CMD_OPEN_ROOT, L"打开格子根目录");
    AppendMenuW(menu, MF_STRING, CMD_BORDER_COLOR, L"修改边框颜色...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (IsStartupEnabled() ? MF_CHECKED : 0), CMD_STARTUP,
        IsStartupEnabled() ? L"关闭开机自启" : L"开启开机自启（延迟 10 秒）");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_EXIT, L"退出");
    POINT point{};
    GetCursorPos(&point);
    SetForegroundWindow(window_);
    UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, window_, nullptr);
    DestroyMenu(menu);
    PostMessageW(window_, WM_NULL, 0, 0);
    if (command) OnCommand(command);
}

void DesktopGrid::OnCommand(WPARAM command) {
    switch (command) {
    case CMD_NEW_TOP: NewCell(L""); break;
    case CMD_DRAW_CELL: StartDrawCell(); break;
    case CMD_NEW_CHILD: if (!contextCellId_.empty()) NewCell(contextCellId_); break;
    case CMD_OPEN_FOLDER: if (auto* cell = store_.Find(contextCellId_)) OpenFolder(cell->folder); break;
    case CMD_TOGGLE_COLLAPSE: ToggleCollapse(contextCellId_); break;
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
    case CMD_OPEN_ROOT: OpenFolder(store_.RootPath()); break;
    case CMD_STARTUP: {
        bool enabled = !IsStartupEnabled();
        if (!SetStartupEnabled(enabled)) MessageBoxW(window_, L"更新开机自启设置失败。", L"格子收纳", MB_OK | MB_ICONWARNING);
        break;
    }
    case CMD_EXIT: PostQuitMessage(0); break;
    default: break;
    }
}

bool DesktopGrid::PromptName(const std::wstring& title, const std::wstring& initial, std::wstring& result) {
    WNDCLASSEXW dialogClass{};
    dialogClass.cbSize = sizeof(dialogClass);
    dialogClass.lpfnWndProc = &DesktopGrid::InputDialogProc;
    dialogClass.hInstance = instance_;
    dialogClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    dialogClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    dialogClass.lpszClassName = L"DeskIconToolInputDialog";
    if (!GetClassInfoExW(instance_, dialogClass.lpszClassName, &dialogClass)) RegisterClassExW(&dialogClass);

    InputDialogContext context;
    context.initial = initial;
    RECT owner{};
    GetWindowRect(window_, &owner);
    int width = 380;
    int height = 150;
    int x = owner.left + (owner.right - owner.left - width) / 2;
    int y = owner.top + (owner.bottom - owner.top - height) / 2;
    HWND dialog = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_TOPMOST, dialogClass.lpszClassName,
        title.c_str(), WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, width, height,
        window_, nullptr, instance_, &context);
    if (!dialog) return false;
    HWND edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", initial.c_str(),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        18, 48, width - 36, 28, dialog, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_NAME_EDIT)), instance_, nullptr);
    CreateWindowExW(0, L"BUTTON", L"确定", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        width - 190, 94, 78, 30, dialog, reinterpret_cast<HMENU>(IDOK), instance_, nullptr);
    CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        width - 102, 94, 78, 30, dialog, reinterpret_cast<HMENU>(IDCANCEL), instance_, nullptr);
    EnableWindow(window_, FALSE);
    ShowWindow(dialog, SW_SHOW);
    UpdateWindow(dialog);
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
    EnableWindow(window_, TRUE);
    SetForegroundWindow(window_);
    if (context.confirmed) result = context.result;
    return context.confirmed;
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
    if (!target || !IsVisible(*target)) return false;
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
        if (MoveFileExW(source.c_str(), destination.c_str(), MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH)) {
            ++moved;
        } else {
            errors.push_back(FileName(source) + L"：" + ErrorText(GetLastError()));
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
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    wchar_t buffer[1024]{};
    DWORD size = sizeof(buffer);
    DWORD type = 0;
    LONG result = RegQueryValueExW(key, L"DeskIconTool", nullptr, &type, reinterpret_cast<LPBYTE>(buffer), &size);
    RegCloseKey(key);
    return result == ERROR_SUCCESS && type == REG_SZ && buffer[0] != L'\0';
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
    return result == ERROR_SUCCESS;
}

void DesktopGrid::ToggleVisibility() {
    showAll_ = !showAll_;
    if (window_) ShowWindow(window_, showAll_ ? SW_SHOWNOACTIVATE : SW_HIDE);
    if (showAll_) Redraw();
}

LRESULT CALLBACK DesktopGrid::InputDialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* context = reinterpret_cast<InputDialogContext*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        context = reinterpret_cast<InputDialogContext*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(context));
    }
    if (!context) return DefWindowProcW(window, message, wParam, lParam);
    switch (message) {
    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK) {
            wchar_t buffer[256]{};
            GetWindowTextW(GetDlgItem(window, IDC_NAME_EDIT), buffer, 256);
            context->result = buffer;
            context->confirmed = true;
            DestroyWindow(window);
            return 0;
        }
        if (LOWORD(wParam) == IDCANCEL) {
            DestroyWindow(window);
            return 0;
        }
        break;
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
            GridCell* cell = hookApp_->showAll_ ? hookApp_->CellAtPoint(point) : nullptr;
            if (!cell && hookApp_->moveCellId_.empty() && hookApp_->resizeCellId_.empty() &&
                (!hookApp_->selectedCellId_.empty() || hookApp_->selectedFile_ != static_cast<size_t>(-1))) {
                PostMessageW(hookApp_->window_, WM_CLEAR_SELECTION, 0, 0);
            }
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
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
            for (const auto& id : dirty) app->RefreshCell(id);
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
        if (hit.area == DesktopGrid::HitArea::Fold) {
            app->ToggleFold(hit.cell->id);
            return 0;
        }
        if (hit.area == DesktopGrid::HitArea::Children) {
            app->ToggleCollapse(hit.cell->id);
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
        if (hit.area == DesktopGrid::HitArea::File) {
            auto view = app->views_.find(hit.cell->id);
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
            if ((wParam & MK_LBUTTON) && DragDetect(window, app->trackedDragStart_)) {
                app->pendingDragPath_ = std::move(app->trackedDragPath_);
                app->trackedDragPath_.clear();
                ReleaseCapture();
                PostMessageW(window, WM_BEGIN_FILE_DRAG, 0, 0);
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
        if (hover != app->hoverCellId_) {
            app->hoverCellId_ = hover;
            app->Redraw();
        }
        if (hit.area == DesktopGrid::HitArea::Title && !hit.cell->locked) SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
        else if (hit.area == DesktopGrid::HitArea::Resize && !hit.cell->locked) SetCursor(LoadCursorW(nullptr, IDC_SIZENWSE));
        else if (hit.area == DesktopGrid::HitArea::Fold || hit.area == DesktopGrid::HitArea::Children ||
            hit.area == DesktopGrid::HitArea::File) SetCursor(LoadCursorW(nullptr, IDC_HAND));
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
        if (!app->moveCellId_.empty() || !app->resizeCellId_.empty()) app->store_.Save();
        app->moveCellId_.clear();
        app->resizeCellId_.clear();
        app->snapXActive_ = false;
        app->snapYActive_ = false;
        ReleaseCapture();
        return 0;
    case WM_LBUTTONDBLCLK: {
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
        if (hit.area == DesktopGrid::HitArea::File) {
            auto view = app->views_.find(hit.cell->id);
            if (view != app->views_.end() && hit.file < view->second->files.size()) app->OpenPath(view->second->files[hit.file]);
        } else if (hit.area == DesktopGrid::HitArea::Title) {
            if (app->HasChildren(hit.cell->id)) app->ToggleCollapse(hit.cell->id);
            else app->OpenFolder(hit.cell->folder);
        }
        return 0;
    }
    case WM_RBUTTONDOWN: {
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
        if (!app->hoverCellId_.empty()) {
            app->hoverCellId_.clear();
            app->Redraw();
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (app->drawDragging_) {
            app->CancelDrawCell();
            return 0;
        }
        if (!app->moveCellId_.empty() || !app->resizeCellId_.empty()) app->store_.Save();
        app->moveCellId_.clear();
        app->resizeCellId_.clear();
        app->snapXActive_ = false;
        app->snapYActive_ = false;
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE && app->drawingCell_) {
            app->CancelDrawCell();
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
