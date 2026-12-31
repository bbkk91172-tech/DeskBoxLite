<div align="center">

<img src="assets/logo.png" alt="DeskBoxLite Logo" width="88" />

# DeskBoxLite

**极轻量、原生渲染的 Windows 10/11 桌面收纳盒**

*C++20 · Win32 · Direct2D · 零 .NET / WinUI 依赖 · 显示 20.7 MB / 隐藏 0.1 MB*

<p>
  <a href="https://github.com/bbkk91172-tech/DeskBoxLite/releases/latest">
    <img src="https://img.shields.io/github/v/release/bbkk91172-tech/DeskBoxLite?style=flat-square&color=6D28D9&label=Release" alt="Latest Release" />
  </a>
  <a href="https://github.com/bbkk91172-tech/DeskBoxLite/releases/latest">
    <img src="https://img.shields.io/github/downloads/bbkk91172-tech/DeskBoxLite/total?style=flat-square&color=0078D4&label=Downloads" alt="Downloads" />
  </a>
  <img src="https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011-0078D4?style=flat-square&logo=windows" alt="Windows 10/11" />
  <img src="https://img.shields.io/badge/C%2B%2B-20%20%2B%20Direct2D-4F46E5?style=flat-square" alt="C++20 + Direct2D" />
  <img src="https://img.shields.io/badge/Memory-20.7%20MB%20%2F%200.1%20MB%20Idle-10B981?style=flat-square" alt="Memory" />
  <a href="LICENSE">
    <img src="https://img.shields.io/badge/License-GPL--3.0-blue?style=flat-square" alt="License" />
  </a>
</p>

<p>
  <a href="#-下载与安装">下载安装</a> ·
  <a href="#-核心特性">核心特性</a> ·
  <a href="#-性能与体量">性能与体量</a> ·
  <a href="#-从源码构建">从源码构建</a> ·
  <a href="#-致谢与协议">致谢与协议</a>
</p>

</div>

---

## 🚀 核心特性

- **原生 Fluent 质感** — 支持 `Mica` / `MicaAlt` / `Acrylic` / `Solid` 四种背景材质，自动跟随系统深浅色与强调色，支持圆角 / 小圆角 / 直角与透明度微调。
- **智能层级与任务栏防遮挡** —
  - `动态桌面层级`：平时常驻桌面，点击格子置顶于普通窗口之上、点击其他软件自动退回桌面层，拒绝“夹心层”乱序。
  - `快速唤出`：全局热键（默认 `F7`）或 **双击桌面空白处** 一键呼入 / 退下。
  - 完美兼容 **常驻任务栏 / 自动隐藏任务栏 / 多显示器任务栏**，绝不遮挡任务栏与开始菜单。
- **Fluent Acrylic 右键菜单与进程隔离系统菜单** — 全自绘半透明右键菜单，支持级联子菜单（视图 / 排序方式）、快捷键提示、键盘导航与 `回收站` 快捷项（自动检测空/非空状态并提供 **清空回收站**）；点击 **「显示更多选项」** 或 `Shift+右键` 时通过独立子进程（`--shell-menu`）加载系统资源管理器右键菜单并内置 10 秒超时保护，防止第三方 Shell 扩展拖慢、卡死或常驻污染主进程内存。
- **单个收纳盒独立隐藏与恢复** — 任意格子右键或「…」菜单可单独选择 **「隐藏此收纳盒」**（自动持久化并释放渲染资源），随时可在 **设置 → 收纳与文件 → 收纳盒显示与隐藏** 中一键重新显示。
- **丝滑文件交互** —
  - 支持拖入 / 拖出、同目录重排（自动切换自定义排序）、框选多选、Ctrl+方向键移动焦点、图标 / 列表双视图。
  - 内联重命名与新建文件夹（与全局深浅色统一），自动隐藏 `.lnk` / `.url` / `.pif` / `.website` 快捷方式扩展名并在重命名时无损保留。
  - 可自由调节 **格子吸附间距** 与 **文件显示间隔**（0–24 DIP）。
- **独立图形化安装向导** — 单文件 `DeskBoxLite_Setup.exe`（仅 **1.99 MB**），内置主程序、应用图标与 `Uninstall.exe`，升级安装自动保留 `data/` 配置与收纳盒数据，卸载可选保留或清除用户数据。

---

## ⚡ 性能与体量

| 指标 | 实测数据 |
| :--- | :--- |
| 安装包体积（`DeskBoxLite_Setup.exe`） | **1.99 MB**（单文件，无外部运行时） |
| 主程序体积（`DeskBoxLite.exe`） | **1.65 MB**（静态链接 libgcc/libstdc++） |
| 任务管理器内存（显示在桌面） | **20.7 MB**（CPU `0%` · 磁盘 `0 MB/s`） |
| 任务管理器内存（隐藏到后台） | **0.1 MB**（自动释放渲染目标与空闲工作集） |
| 真实私有内存（Private Bytes） | **约 32.2 MB**（双格子 120+ 项图标实测峰值；单大格子约 30.5 MB，较初始 95 MB 下降约 68%） |
| 图标缓存策略 | 按渲染像素尺寸区域重采样降采样 + 分桶字节预算 + 性能模式三档可调 |
| 单元测试 | **576 / 576** 全部通过，GCC `-Wall -Wextra` **0 警告** |
| 依赖项 | 仅 Windows 系统自带 DLL，**无 .NET / WinUI / WebView2** |

### 📊 任务管理器实测对比

**显示在桌面（20.7 MB · CPU 0%）**

![DeskBoxLite 显示在桌面内存占用](assets/memory-visible.png)

**隐藏到后台（0.1 MB · CPU 0%）**

![DeskBoxLite 隐藏后内存占用](assets/memory-hidden.png)

---

## 📥 下载与安装

前往 **[GitHub Releases](https://github.com/bbkk91172-tech/DeskBoxLite/releases/latest)** 下载最新版单文件安装程序：

- **`DeskBoxLite_Setup.exe`** — 双击即可打开图形化安装向导，支持自定义安装目录、桌面/开始菜单快捷方式与静默开机自启。
- **覆盖升级**：直接运行新版本安装程序即可自动关闭旧进程并保留原有 `data/` 配置与收纳盒数据。
- **卸载**：在「Windows 设置 → 应用 → 已安装的应用」或开始菜单中选择「卸载 DeskBoxLite」。

---

## ⌨️ 常用快捷键

| 快捷键 | 功能 |
| :--- | :--- |
| `F7`（可自定义） | 全局呼出 / 隐藏所有收纳盒 |
| 双击桌面空白处（可选开启） | 呼出 / 隐藏所有收纳盒 |
| `F2` | 内联重命名当前选中项 |
| `Delete` | 移至回收站（带原生警告提示） |
| `Ctrl+C` / `Ctrl+X` / `Ctrl+V` | 复制 / 剪切 / 粘贴文件 |
| `Alt+Enter` | 打开文件属性 |
| `Shift+右键` | 呼出系统完整右键菜单（显示更多选项） |
| `Esc` | 取消拖拽重排 → 清空选中 → 返回上一级目录 |

---

## 🛠 从源码构建

### 环境要求
- Windows 10 / 11
- MinGW-w64 GCC 14.2+（含 `g++`、`windres`、`mingw32-make`，需加入 `PATH`）
- PowerShell 5.1+

### 编译与测试

```powershell
# 编译主程序与单元测试（默认 0 警告）
mingw32-make all tests

# 运行核心单元测试（576 项）
mingw32-make run-tests

# 打包图形化安装程序（输出至上级目录 安装包\DeskBoxLite_Setup.exe）
powershell -ExecutionPolicy Bypass -File installer\build-installer.ps1
```

也可以直接双击 `编译并运行测试.bat` 进行本地一键编译与测试。

---

## 📁 项目结构

```text
DeskBoxLite/
├── src/
│   ├── app/          # AppController（托盘、热键、动态层级、设置协同）
│   ├── core/         # ConfigStore、JsonUtil、AutoStart、基础类型
│   ├── fs/           # FileOperations、FolderWatcher、IconCache、DragDrop、ShellContextMenu
│   ├── ui/           # BoxWindow、FluentPopupMenu、SettingsWindow / SettingsRender
│   ├── win/          # Backdrop、DesktopLayer、DesktopDoubleClick、SnapCalculator、AnimationDriver、HotkeyTray
│   └── main.cpp      # 入口与单实例保护
├── installer/        # Direct2D 图形化安装与卸载向导源码及打包脚本
├── resources/        # 应用图标、清单与资源脚本
├── tests/            # 核心单元测试（test_core.cpp）
├── assets/           # 应用图标与任务管理器内存实测图
├── Makefile          # MinGW-w64 构建脚本
└── build-and-test.ps1
```

---

## 🙏 致谢与协议

- 界面风格、交互理念与部分视觉配色参数灵感来源于开源项目 **[Tianyu199509/DeskBox](https://github.com/Tianyu199509/DeskBox)**，在此表示感谢。
- DeskBoxLite 为面向极低内存占用的 C++20 + Win32 + Direct2D 独立重写实现，基于 **[GNU General Public License v3.0](LICENSE)** 协议开源。
