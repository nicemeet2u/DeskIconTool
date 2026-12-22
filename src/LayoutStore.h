#pragma once

#include <windows.h>

#include <string>
#include <vector>

enum class CellViewMode {
    LargeIcon = 0,
    MediumIcon = 1,
    SmallIcon = 2,
    List = 3,
    Details = 4
};

enum class CellSortMode {
    Name = 0,
    ModifiedDate = 1,
    Type = 2,
    Size = 3
};

enum class WallpaperMode {
    Sequential = 0,
    Random = 1,
    Fixed = 2
};

struct GridCell {
    std::wstring id;
    std::wstring name;
    std::wstring folder;
    RECT rect{ 0, 0, 420, 300 };
    bool locked = false;
    std::wstring parentId;
    bool collapsed = true;
    bool folded = false;
    CellViewMode viewMode = CellViewMode::SmallIcon;
    CellSortMode sortMode = CellSortMode::Name;
    bool sortAscending = true;
    bool wallpaper = false;
    WallpaperMode wallpaperMode = WallpaperMode::Sequential;
    int sidebarWidth = 0;
};

class LayoutStore {
public:
    LayoutStore();

    bool Load();
    bool Save() const;

    std::wstring RootPath() const { return root_; }
    std::wstring LayoutPath() const { return layoutPath_; }
    std::wstring ConfigPath() const { return configPath_; }
    static constexpr int DefaultStartupDelaySeconds = 10;
    static constexpr int MaxStartupDelaySeconds = 3600;
    int StartupDelaySeconds() const { return startupDelaySeconds_; }
    void SetStartupDelaySeconds(int value) {
        if (value < 0) value = 0;
        if (value > MaxStartupDelaySeconds) value = MaxStartupDelaySeconds;
        startupDelaySeconds_ = value;
    }
    bool SaveConfig(std::wstring& error) const;
    bool StartupEnabled() const { return startupEnabled_; }
    void SetStartupEnabled(bool value) { startupEnabled_ = value; }
    static constexpr int DefaultWallpaperIntervalMinutes = 30;
    static constexpr int MaxWallpaperIntervalMinutes = 1440;
    int WallpaperIntervalMinutes() const { return wallpaperIntervalMinutes_; }
    void SetWallpaperIntervalMinutes(int value) {
        if (value < 1) value = 1;
        if (value > MaxWallpaperIntervalMinutes) value = MaxWallpaperIntervalMinutes;
        wallpaperIntervalMinutes_ = value;
    }
    bool AllowMultipleWallpaperCells() const { return allowMultipleWallpaperCells_; }
    void SetAllowMultipleWallpaperCells(bool value) { allowMultipleWallpaperCells_ = value; }
    bool PreviewImagesEnabled() const { return previewImages_; }
    void SetPreviewImagesEnabled(bool value) { previewImages_ = value; }
    COLORREF BorderStart() const { return borderStart_; }
    COLORREF BorderEnd() const { return borderEnd_; }
    int BackgroundTransparency() const { return backgroundTransparency_; }
    void SetBackgroundTransparency(int value) {
        if (value < 0) value = 0;
        if (value > 100) value = 100;
        backgroundTransparency_ = value;
    }
    void SetBorderColors(COLORREF start, COLORREF end) {
        borderStart_ = start;
        borderEnd_ = end;
    }

    GridCell* Find(const std::wstring& id);
    const GridCell* Find(const std::wstring& id) const;

    bool CreateCell(GridCell& cell, const std::wstring& parentId = L"");
    bool RenameCell(const std::wstring& id, const std::wstring& newName, std::wstring& error);
    bool DeleteCells(const std::vector<std::wstring>& ids, bool removeEmptyFolders);

    bool ChangeRootPath(const std::wstring& destinationParent, std::wstring& error);
    bool RenameRoot(const std::wstring& newName, std::wstring& error);
    bool AdoptRenamedRoot(const std::wstring& newRoot, std::wstring& error);
    std::wstring PreviewRootPath(const std::wstring& destinationParent) const;
    bool LegacyRootExists(std::wstring& legacyRoot) const;
    bool MigrateLegacyRoot(const std::wstring& legacyRoot, std::wstring& error);
    static std::wstring NormalizeRootPath(const std::wstring& path);

    static std::wstring NewId();
    static std::wstring UniqueFolderName(const std::wstring& root, const std::wstring& name);
    static bool IsValidName(const std::wstring& name);
    std::wstring NextCellName(const std::wstring& base) const;

private:
    bool SaveTo(const std::wstring& path) const;
    bool WriteConfigTo(const std::wstring& root, std::wstring& error) const;

    std::wstring root_;
    std::wstring layoutPath_;
    std::wstring configPath_;
    COLORREF borderStart_ = RGB(255, 200, 222);
    COLORREF borderEnd_ = RGB(246, 162, 198);
    int backgroundTransparency_ = 90;
    int startupDelaySeconds_ = DefaultStartupDelaySeconds;
    bool startupEnabled_ = false;
    int wallpaperIntervalMinutes_ = DefaultWallpaperIntervalMinutes;
    bool allowMultipleWallpaperCells_ = false;
    bool previewImages_ = false;
    unsigned configAppearanceMask_ = 0;
    std::vector<GridCell> cells_;

public:
    std::vector<GridCell>& Cells() { return cells_; }
    const std::vector<GridCell>& Cells() const { return cells_; }
};
