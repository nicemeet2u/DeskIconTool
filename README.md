# DeskIconTool

桌面图标工具-整理，归类，快捷点击，菜单化点击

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
