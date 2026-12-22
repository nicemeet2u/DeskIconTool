#pragma once

#include "DirectoryWatcher.h"
#include "LayoutStore.h"

#include <windows.h>
#include <gdiplus.h>
#include <oleidl.h>

#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

struct IContextMenu2;
struct IContextMenu3;

enum FileKey {
    FILE_KEY_RENAME = 1,
    FILE_KEY_HIDE,
    FILE_KEY_DELETE,
    FILE_KEY_DELETE_PERMANENT,
    FILE_KEY_COPY,
    FILE_KEY_CUT,
    FILE_KEY_PASTE,
    FILE_KEY_OPEN,
    FILE_KEY_PROPERTIES
};

class DesktopGrid {
public:
    DesktopGrid();
    ~DesktopGrid();

    DesktopGrid(const DesktopGrid&) = delete;
    DesktopGrid& operator=(const DesktopGrid&) = delete;

    bool Initialize(bool delayedStartup);
    int Run();
    void Shutdown();

private:
    struct CellView {
        std::vector<std::wstring> files;
        std::vector<std::shared_ptr<Gdiplus::Bitmap>> icons;
        std::vector<char> iconLoaded;
        std::vector<std::wstring> sizes;
        std::vector<std::wstring> dates;
        std::vector<ULONGLONG> versions;
        std::vector<int> listWidths;
    };

    struct ThumbnailRequest {
        std::wstring key;
        std::wstring path;
        int size = 0;
    };

    struct ThumbnailResult {
        std::wstring key;
        int size = 0;
        int width = 0;
        int height = 0;
        std::vector<BYTE> pixels;
    };

    struct DrawObjects {
        Gdiplus::FontFamily family{ L"Segoe UI" };
        Gdiplus::Font titleFont{ &family, 14.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel };
        Gdiplus::Font fileFont{ &family, 11.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel };
        Gdiplus::Font menuFont{ &family, 12.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel };
        Gdiplus::StringFormat titleFormat;
        Gdiplus::StringFormat nearFormat;
        Gdiplus::StringFormat farFormat;
        Gdiplus::StringFormat centerNearFormat;
        Gdiplus::StringFormat centerCenterFormat;
        Gdiplus::SolidBrush titleBrush{ Gdiplus::Color(255, 245, 245, 245) };
        Gdiplus::SolidBrush textBrush{ Gdiplus::Color(242, 242, 243, 246) };
        Gdiplus::SolidBrush mutedBrush{ Gdiplus::Color(190, 204, 207, 214) };
        Gdiplus::SolidBrush hintBrush{ Gdiplus::Color(125, 214, 217, 224) };
        Gdiplus::SolidBrush sideBrush{ Gdiplus::Color(48, 0, 0, 0) };
        Gdiplus::SolidBrush highlightBrush{ Gdiplus::Color(72, 246, 162, 198) };
        Gdiplus::SolidBrush menuActiveBrush{ Gdiplus::Color(255, 255, 255, 255) };
        Gdiplus::SolidBrush menuInactiveBrush{ Gdiplus::Color(225, 224, 226, 232) };
        Gdiplus::SolidBrush selectionBrush{ Gdiplus::Color(48, 255, 255, 255) };
        Gdiplus::SolidBrush trackBrush{ Gdiplus::Color(35, 255, 255, 255) };
        Gdiplus::SolidBrush thumbBrush{ Gdiplus::Color(150, 225, 228, 234) };
        Gdiplus::Pen separatorPen{ Gdiplus::Color(52, 255, 255, 255), 1.0f };
        Gdiplus::Pen headerLinePen{ Gdiplus::Color(40, 255, 255, 255), 1.0f };
        Gdiplus::Pen dividerPen{ Gdiplus::Color(42, 255, 255, 255), 1.0f };
        Gdiplus::Pen dividerActivePen{ Gdiplus::Color(140, 246, 162, 198), 1.4f };
        Gdiplus::Pen dropBorderPen{ Gdiplus::Color(235, 105, 205, 155), 1.8f };
        Gdiplus::Pen handlePen{ Gdiplus::Color(100, 220, 222, 228), 1.0f };

        DrawObjects() {
            titleFormat.SetAlignment(Gdiplus::StringAlignmentNear);
            titleFormat.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            titleFormat.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
            nearFormat.SetAlignment(Gdiplus::StringAlignmentNear);
            nearFormat.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            nearFormat.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
            nearFormat.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
            farFormat.SetAlignment(Gdiplus::StringAlignmentFar);
            farFormat.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            farFormat.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
            farFormat.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
            centerNearFormat.SetAlignment(Gdiplus::StringAlignmentCenter);
            centerNearFormat.SetLineAlignment(Gdiplus::StringAlignmentNear);
            centerNearFormat.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
            centerNearFormat.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
            centerCenterFormat.SetAlignment(Gdiplus::StringAlignmentCenter);
            centerCenterFormat.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        }
    };

    enum class HitArea { None, Fold, Children, Lock, Title, Resize, File, Client, ChildItem, SidebarDivider, MenuScroll, ContentScroll };
    struct HitResult {
        GridCell* cell = nullptr;
        GridCell* target = nullptr;
        size_t file = static_cast<size_t>(-1);
        HitArea area = HitArea::None;
    };

    friend class DropTarget;

    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK MouseHookProc(int code, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK KeyboardHookProc(int code, WPARAM wParam, LPARAM lParam);

    void StartGrid();
    void CreateSurface();
    void DestroySurface();
    void Redraw();
    void RebuildRegion();
    void UpdateVirtualScreen();

    void StartWatcher(const GridCell& cell);
    void StopWatcher(const std::wstring& id);
    void StopAllWatchers();
    void RefreshCell(const std::wstring& id);
    void RefreshAllCells();
    void ClearView(const std::wstring& id);
    std::shared_ptr<Gdiplus::Bitmap> GetIcon(const std::wstring& path, int size);
    void ReleaseIcons(const std::set<std::wstring>& keepViews);

    void StartThumbnailWorker();
    void StopThumbnailWorker();
    void ThumbnailWorkerLoop();
    bool RequestThumbnail(const std::wstring& path, ULONGLONG version, int size);
    std::shared_ptr<Gdiplus::Bitmap> FindThumbnail(const std::wstring& path, ULONGLONG version, int size) const;
    void StoreThumbnail(const std::wstring& key, std::shared_ptr<Gdiplus::Bitmap> bitmap);
    void ApplyThumbnailResults();
    void ToggleImagePreview();

    bool IsVisible(const GridCell& cell) const;
    int Depth(const GridCell& cell) const;
    bool HasChildren(const std::wstring& id) const;
    bool IsSelfOrDescendant(const std::wstring& id, const std::wstring& ancestorId) const;
    bool HasChildMenu(const GridCell& cell) const;
    int SidebarWidth(const GridCell& cell) const;
    RECT SidebarRect(const GridCell& cell) const;
    RECT MenuItemRect(const GridCell& cell, size_t index) const;
    int MaxMenuScroll(const GridCell& root) const;
    int MenuScrollValue(const GridCell& root) const;
    RECT MenuScrollTrackRect(const GridCell& root) const;
    RECT MenuScrollThumbRect(const GridCell& root) const;
    void UpdateMenuScrollFromPoint(const std::wstring& rootId, POINT point);
    std::vector<const GridCell*> MenuCells(const GridCell& root) const;
    const GridCell* ActiveViewCell(const GridCell& root) const;
    void SelectActiveView(const std::wstring& rootId, const std::wstring& viewId);
    RECT ViewRect(const GridCell& cell) const;
    std::vector<GridCell*> VisibleCells();
    GridCell* CellAtPoint(POINT point);
    GridCell* TargetCellAtPoint(POINT point);
    HitResult HitTest(POINT point);
    RECT FileRect(const GridCell& root, CellViewMode mode, size_t index, size_t total) const;
    int MaxContentScroll(const GridCell& root) const;
    int ContentScrollValue(const GridCell& root) const;
    RECT ContentScrollTrackRect(const GridCell& root) const;
    RECT ContentScrollThumbRect(const GridCell& root) const;
    void UpdateContentScrollFromPoint(const std::wstring& rootId, POINT point);
    RECT ClientRect(const GridCell& root) const;
    void SetViewMode(const std::wstring& id, CellViewMode mode, bool includeDescendants = false);
    void SetSortMode(const std::wstring& id, CellSortMode mode, bool ascending, bool includeDescendants = false);
    void SnapResize(GridCell& cell, int& width, int& height);
    void SnapMove(RECT& rect);

    void DrawCell(Gdiplus::Graphics& graphics, const GridCell& cell);
    void DrawLock(Gdiplus::Graphics& graphics, const Gdiplus::RectF& rect, bool locked);
    void DrawArrow(Gdiplus::Graphics& graphics, const Gdiplus::RectF& rect, bool collapsed);
    void DrawMenuIcon(Gdiplus::Graphics& graphics, const Gdiplus::RectF& rect, bool collapsed);

    void NewCell(const std::wstring& parentId);
    void StartDrawCell();
    void CancelDrawCell();
    void FinishDrawCell();
    RECT DrawRect();
    void RenameCell(const std::wstring& id);
    void FinishInlineRename(bool commit);
    static LRESULT CALLBACK RenameEditProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void DeleteCell(const std::wstring& id);
    void ToggleLock(const std::wstring& id);
    void ToggleCollapse(const std::wstring& id);
    void ToggleFold(const std::wstring& id);
    void ChooseBorderColors();
    void CollectDescendants(const std::wstring& id, std::vector<std::wstring>& ids) const;

    void ShowGridMenu(POINT point);
    void ShowFileMenu(const std::wstring& path, POINT point);
    void HandleFileKey(WPARAM key);
    void DeleteFile(const std::wstring& path, bool permanent);
    void CopyFileToClipboard(const std::wstring& path, bool cut);
    void PasteToFolder(const std::wstring& folder);
    void ShowProperties(const std::wstring& path);
    void CreateNewItem(WPARAM command);
    void ShowTrayMenu();
    void OnCommand(WPARAM command);
    void OpenPath(const std::wstring& path);
    void OpenFolder(const std::wstring& path);
    void ShowInFolder(const std::wstring& path);
    void CopyPath(const std::wstring& path);
    bool PromptFolder(const std::wstring& title, const std::wstring& initial, std::wstring& result);
    void ChangeRootFolder();
    void RenameRootFolder();
    void StartRootWatcher();
    void StopRootWatcher();
    void AcquireRootLock();
    void ReleaseRootLock();
    void OnRootFolderRenamed(const std::wstring& newName);

    void BeginFileDrag(const std::wstring& path);
    bool CanDrop(const std::vector<std::wstring>& paths, const std::wstring& targetId) const;
    void DropPaths(const std::vector<std::wstring>& paths, const std::wstring& targetId);
    void SetDropCell(const std::wstring& id) {
        if (dropCellId_ != id) {
            dropCellId_ = id;
            Redraw();
        }
    }

    bool IsStartupEnabled() const;
    bool SetStartupEnabled(bool enabled);
    void ToggleVisibility();
    void AddTray();
    void ShowHelp();
    void ChooseStartupDelay();
    void OpenConfigFile();

    void SetWallpaperFolder(const std::wstring& id);
    void SetWallpaperMode(const std::wstring& id, WallpaperMode mode);
    void CancelWallpaperFolder(const std::wstring& id);
    void ChooseWallpaperInterval();
    void ToggleAllowMultipleWallpaperCells();
    void EnforceWallpaperLimit();
    void RebuildWallpaper(bool preserveCurrent = false, bool reapply = false);
    void RestartWallpaperTimer();
    void OnWallpaperTimer();
    bool ApplyWallpaperImage(const std::wstring& path);
    void CollectWallpaperImages(const std::wstring& id, std::vector<std::wstring>& images) const;
    bool BuildWallpaperPlaylist(std::vector<std::wstring>& playlist, bool& allFixed, bool& hasRandom) const;
    bool IsWallpaperAffected(const std::wstring& id) const;

    LayoutStore store_;
    HWND window_ = nullptr;
    HWND desktopHost_ = nullptr;
    HINSTANCE instance_ = nullptr;
    ULONG_PTR gdiplusToken_ = 0;
    bool started_ = false;
    bool showAll_ = true;
    bool trayAdded_ = false;
    UINT taskbarCreated_ = 0;

    RECT virtualScreen_{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    HDC memoryDc_ = nullptr;
    HBITMAP surfaceBitmap_ = nullptr;
    HGDIOBJ oldBitmap_ = nullptr;
    Gdiplus::Bitmap* surface_ = nullptr;

    std::map<std::wstring, std::unique_ptr<CellView>> views_;
    std::map<std::wstring, std::weak_ptr<Gdiplus::Bitmap>> iconCache_;
    static constexpr size_t MaxThumbnailCacheEntries = 64;
    static constexpr size_t MaxPendingThumbnails = 128;
    std::map<std::wstring, std::shared_ptr<Gdiplus::Bitmap>> thumbnailCache_;
    std::deque<std::wstring> thumbnailCacheOrder_;
    std::set<std::wstring> thumbnailPending_;
    std::set<std::wstring> thumbnailFailed_;
    std::thread thumbnailWorker_;
    std::mutex thumbnailMutex_;
    std::condition_variable thumbnailCv_;
    std::deque<ThumbnailRequest> thumbnailRequests_;
    std::vector<ThumbnailResult> thumbnailResults_;
    bool thumbnailStop_ = false;
    bool thumbnailRedrawPending_ = false;
    std::unique_ptr<DrawObjects> drawObjects_;
    std::map<std::wstring, std::wstring> activeViews_;
    std::map<std::wstring, std::unique_ptr<DirectoryWatcher>> watchers_;
    std::map<std::wstring, WPARAM> watcherIds_;
    std::map<WPARAM, std::wstring> watcherCells_;
    WPARAM nextWatcherId_ = 1;
    std::set<std::wstring> dirtyCells_;
    std::set<std::wstring> hiddenCells_;
    std::vector<std::wstring> wallpaperPlaylist_;
    size_t wallpaperIndex_ = 0;
    bool wallpaperAllFixed_ = false;
    bool wallpaperHasRandom_ = false;
    std::wstring currentWallpaperPath_;
    std::wstring lastWallpaperCellId_;

    std::wstring selectedCellId_;
    size_t selectedFile_ = static_cast<size_t>(-1);
    std::wstring pendingRenameCellId_;
    std::wstring hoverCellId_;
    std::wstring hoverTitleCellId_;
    std::unique_ptr<ParentRenameWatcher> rootWatcher_;
    HANDLE rootLock_ = INVALID_HANDLE_VALUE;
    std::wstring dropCellId_;
    std::wstring contextCellId_;
    std::wstring contextViewCellId_;
    bool contextViewUniform_ = false;
    size_t contextFile_ = static_cast<size_t>(-1);
    std::map<std::wstring, int> menuScroll_;
    std::map<std::wstring, int> contentScroll_;
    std::wstring sidebarDragId_;
    std::wstring menuScrollDragId_;
    std::wstring contentScrollDragId_;
    HWND renameEdit_ = nullptr;
    WNDPROC renameEditProc_ = nullptr;
    HFONT renameEditFont_ = nullptr;
    HBRUSH renameEditBrush_ = nullptr;
    std::wstring renameCellId_;
    std::wstring renameFilePath_;
    size_t renameFile_ = static_cast<size_t>(-1);
    std::wstring keyViewId_;
    std::wstring keyPath_;
    size_t keyFile_ = static_cast<size_t>(-1);
    IContextMenu2* shellMenu2_ = nullptr;
    IContextMenu3* shellMenu3_ = nullptr;

    std::wstring moveCellId_;
    std::wstring resizeCellId_;
    std::wstring trackedDragPath_;
    POINT trackedDragStart_{};
    std::wstring pendingDragPath_;
    RECT dragStartRect_{};
    POINT dragStartPoint_{};
    bool snapXActive_ = false;
    bool snapYActive_ = false;
    int snapX_ = 0;
    int snapY_ = 0;
    bool drawingCell_ = false;
    bool drawDragging_ = false;
    POINT drawStart_{};
    POINT drawEnd_{};
    ULONGLONG suppressRightClickUntil_ = 0;

    std::unique_ptr<IDropTarget> dropTarget_;
    static HHOOK mouseHook_;
    static HHOOK keyboardHook_;
    static DesktopGrid* hookApp_;
};
