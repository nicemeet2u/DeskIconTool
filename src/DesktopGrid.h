#pragma once

#include "DirectoryWatcher.h"
#include "LayoutStore.h"

#include <windows.h>
#include <gdiplus.h>
#include <oleidl.h>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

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
        std::vector<Gdiplus::Bitmap*> icons;
        ~CellView();
    };

    enum class HitArea { None, Fold, Children, Title, Resize, File, Client };
    struct HitResult {
        GridCell* cell = nullptr;
        size_t file = static_cast<size_t>(-1);
        HitArea area = HitArea::None;
    };

    friend class DropTarget;

    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK InputDialogProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK MouseHookProc(int code, WPARAM wParam, LPARAM lParam);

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

    bool IsVisible(const GridCell& cell) const;
    int Depth(const GridCell& cell) const;
    bool HasChildren(const std::wstring& id) const;
    RECT ViewRect(const GridCell& cell) const;
    std::vector<GridCell*> VisibleCells();
    GridCell* CellAtPoint(POINT point);
    HitResult HitTest(POINT point);
    RECT FileRect(const GridCell& cell, size_t index) const;
    RECT ClientRect(const GridCell& cell) const;
    void SnapResize(GridCell& cell, int& width, int& height);
    void SnapMove(RECT& rect);

    void DrawCell(Gdiplus::Graphics& graphics, const GridCell& cell);
    void DrawLock(Gdiplus::Graphics& graphics, const Gdiplus::RectF& rect);
    void DrawArrow(Gdiplus::Graphics& graphics, const Gdiplus::RectF& rect, bool collapsed);

    void NewCell(const std::wstring& parentId);
    void StartDrawCell();
    void CancelDrawCell();
    void FinishDrawCell();
    RECT DrawRect();
    void RenameCell(const std::wstring& id);
    void DeleteCell(const std::wstring& id);
    void ToggleLock(const std::wstring& id);
    void ToggleCollapse(const std::wstring& id);
    void ToggleFold(const std::wstring& id);
    void ChooseBorderColors();
    void CollectDescendants(const std::wstring& id, std::vector<std::wstring>& ids) const;

    void ShowGridMenu(POINT point);
    void ShowTrayMenu();
    void OnCommand(WPARAM command);
    bool PromptName(const std::wstring& title, const std::wstring& initial, std::wstring& result);
    void OpenPath(const std::wstring& path);
    void OpenFolder(const std::wstring& path);
    void ShowInFolder(const std::wstring& path);
    void CopyPath(const std::wstring& path);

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
    std::map<std::wstring, std::unique_ptr<DirectoryWatcher>> watchers_;
    std::map<std::wstring, WPARAM> watcherIds_;
    std::map<WPARAM, std::wstring> watcherCells_;
    WPARAM nextWatcherId_ = 1;
    std::set<std::wstring> dirtyCells_;

    std::wstring selectedCellId_;
    size_t selectedFile_ = static_cast<size_t>(-1);
    std::wstring hoverCellId_;
    std::wstring dropCellId_;
    std::wstring contextCellId_;
    size_t contextFile_ = static_cast<size_t>(-1);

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
    static DesktopGrid* hookApp_;
};
