# DeskIconTool

桌面图标工具-整理，归类，快捷点击，菜单化点击

## 功能说明
- 自由新建多个收纳格子,
- 自定义格子名称;
- 图标拖拽进格子分组,
- 格子可拖动调整位置、支持锁定，防止误移动;
- 不改动原始文件实际存储位置，只是视觉收纳;
- 支持将格子设为壁纸文件夹，按顺序/随机/固定方式定时切换桌面壁纸，支持上一个、下一个与壁纸刷新；
- 可选图片缩略图预览（默认关闭），仅对图片文件按需异步加载，并限制缩略图缓存数量；

## 优势
- 占用内存小;
- 开机启动，在电脑启动10s后自启动，不占用启动资源-cpu,硬盘;
- 文件大小1M;
- 没有乱七八糟的其他功能

## 目录结构

- `src/`：C++ 源文件和头文件
- `img/`：资源图片
- `DeskIconTool.rc`：Windows 资源脚本
- `DeskIconTool.sln` / `DeskIconTool.vcxproj`：Visual Studio 工程
- `CMakeLists.txt`：CMake 工程，可用于 Visual Studio、CLion、VS Code 等环境

## 构建

### Visual Studio

打开 `DeskIconTool.sln`，选择 `x64` / `Release` 构建。

### CMake

```cmake
cmake -S . -B build
cmake --build build --config Release
```

要求：Windows、C++17 编译器（MSVC 2019 及以上）及 Windows SDK。
