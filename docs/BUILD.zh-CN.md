# 构建指南

[English](BUILD.md) · [简体中文](BUILD.zh-CN.md)

本文说明如何从源码重新构建两个交付物：

- `build/carwith-stage4-0.1.0.tar.gz` —— 车机端运行包（ELF 二进制、Qt 服务插件与脚本）；
- `dist/TeslaCarWith-Manager.exe` —— 内嵌该运行包的 Windows 图形化安装/卸载工具。

仓库**不包含**任何编译产物、固件镜像或原厂 SDK。构建所需的闭源/第三方材料由**你自己**提供。

## 1. 环境要求

| 组件 | 用途 / 验证值 |
| --- | --- |
| 构建主机 | Windows 10/11 x64。脚本按 Python 3.10+ 编写，能在可运行 Zig 的主机上执行；管理器是 Windows exe。 |
| Python | 发布前重新构建使用 3.13。执行 `py -3.13 -m pip install -r requirements-build.txt` 安装依赖（`capstone`、`pyelftools`、`Pillow`）。 |
| Zig | **0.14.1**。把 `ZIG` 指向 `zig.exe`，或把 `zig` 加入 `PATH`。仓库不附带 Zig。 |
| Git | 用于克隆 ICCOA 依赖（也可以下载源码压缩包后放到同一路径）。 |
| 车机固件材料 | 你本人合法获得的 2026.2.11 Atom/QtCar 头文件与链接期库（见 §2）。 |

发布前，这份清理后的源码已用 Zig 0.14.1 重新交叉编译。所有 ELF 均检查为 x86-64、无 `ymm`/`zmm` AVX 指令，且 `LoadPlugin`、`carwith_schedule` 导出符号存在。该检查验证的是构建产物，不代表重新进行了实车测试。

## 2. 依赖目录结构

默认情况下，构建脚本期望以下相对仓库根目录的结构：

```text
CarWith-to-Tesla/
├─ build_stage4.py
├─ build_manager_exe.py
├─ deps/                              # 被 .gitignore 忽略；由你提供
│  ├─ sdk/usr/include/                 # Linux/glibc/X11/ALSA/FFmpeg/libva/cairo 等用户态头文件
│  ├─ qt4/usr/include/qt4/             # Qt 4.8.7 头文件（QtCore 等）
│  └─ syslibs/usr/lib/                 # 针对目标车机的链接期库
└─ third_party/
   └─ touareg-iccoa/                   # 忽略；从上游克隆
      ├─ src/                         # iccoa_*.c / *.h
      └─ third_party/
         ├─ mbedtls/                  # touareg-iccoa 已自带
         └─ faad2/
```

### 2.1 ICCOA 源码

```powershell
git clone https://github.com/luanqibazao0123-bot/touareg-iccoa.git third_party/touareg-iccoa
git -C third_party/touareg-iccoa checkout 5c1d5f93759938e4ccda8a80a41ca8118ae99966
```

该提交是与本源码一起验证的版本。上游使用 GPL-2.0，再分发前请阅读其许可证。构建脚本会编译 `third_party/touareg-iccoa` 内的 ICCOA 源文件以及 mbedTLS/FAAD2，并静态链接进车机守护进程；上游源码本身没有复制到本仓库。

### 2.2 车机 SDK 头文件与链接桩

把你自己的文件放到 `deps/`，或用环境变量覆盖路径。

链接阶段需要 `deps/syslibs/usr/lib/` 中按名称存在以下库文件：

```text
libusb-1.0.so.0
libX11.so.6
libva.so.2
libva-x11.so.2
libavcodec.so.60
libavutil.so.58
libasound.so.2
libXrender.so.1
libcairo.so.2
```

头文件目录至少需要满足源码的 include：Linux/glibc 头文件、`libusb-1.0`、X11/XRender、ALSA、FFmpeg `libavcodec`/`libavutil` VAAPI 头文件、`libva`、Cairo，以及 QtCar 插件使用的 Qt 4.8.7 Core 头文件。原作者从特斯拉固件提取的文件、Qt 库、头文件和工具链**不在仓库中**；除非你拥有再分发权，否则不要把它们加入公开 fork。

> 如果你的目录结构已经存在但名字不同，可以不用复制整个目录，直接设置下表中的变量。

| 环境变量 | 默认值 |
| --- | --- |
| `ZIG` | `PATH` 中的 `zig`，否则 `tools/zig-x86_64-windows-0.14.1/zig.exe` |
| `CARWITH_DEPS` | `./deps` |
| `CARWITH_SDK_INCLUDE` | `%CARWITH_DEPS%\sdk\usr\include` |
| `CARWITH_QT4_INCLUDE` | `%CARWITH_DEPS%\qt4\usr\include\qt4` |
| `CARWITH_SYSLIB_DIR` | `%CARWITH_DEPS%\syslibs\usr\lib` |
| `CARWITH_ICCOA_DIR` | `./third_party/touareg-iccoa` |

## 3. 构建步骤

在仓库根目录的 PowerShell 中：

```powershell
py -3.13 -m pip install -r requirements-build.txt

git clone https://github.com/luanqibazao0123-bot/touareg-iccoa.git third_party/touareg-iccoa
git -C third_party/touareg-iccoa checkout 5c1d5f93759938e4ccda8a80a41ca8118ae99966

# 必需：把 ZIG 指向本机的 Zig 0.14.1（或让 zig 在 PATH 中）
$env:ZIG = "C:\path\to\zig.exe"

# 把准备好的车机头文件/库放到 .\deps（默认），或者显式指定：
# $env:CARWITH_SDK_INCLUDE = "C:\sdk\usr\include"
# $env:CARWITH_QT4_INCLUDE = "C:\qt4\usr\include\qt4"
# $env:CARWITH_SYSLIB_DIR   = "C:\car_syslibs\usr\lib"
# $env:CARWITH_ICCOA_DIR    = "C:\path\to\touareg-iccoa"

py -3.13 .\build_stage4.py
py -3.13 .\build_manager_exe.py
```

第一个脚本执行的步骤：

1. 检查 Zig 与上述依赖目录是否存在；
2. 用 `assets/tesla-carwith-icon-160.png` 生成 `build/carwith_hero_argb.h`；
3. 使用 `-target x86_64-linux-gnu.2.38 -march=goldmont -mno-avx -mno-avx2 -O2` 交叉编译：
   - 诊断探针（`build/bin/carwith-aoa-probe`、`vaapi-smoke`、`alsa-smoke`）；
   - 车机二进制：`carwith-link`、`carwith-view`、`carwith-rootd`、`carwith-ctl`、`ptrace_call`；
   - 插件：`libCarWithView.so`、`libCarWithSettings.so`、`carwith_sched4.so`；
4. 检查 ELF 为 x86-64、没有 YMM/ZMM 指令、具备必需导出符号；
5. 复制图标与描述文件、把脚本规范化为 LF，并生成 `build/carwith-stage4-0.1.0.tar.gz`。

第二个脚本把上面生成的 tarball 和 LF 规范化后的 `boot_persist.sh`、`uninstall.sh`、`uninstall_persist.sh` 嵌入 Windows GUI，输出 `dist/TeslaCarWith-Manager.exe` 和 `.sha256`。

## 4. 产物位置

```text
build/
├─ bin/                             诊断探针（不会安装到车机）
├─ obj/                             目标文件
├─ carwith-0.1.0/                   暂存运行包
│  ├─ bin/{carwith-link,carwith-view,carwith-rootd,carwith-ctl,ptrace_call}
│  ├─ plugin/{libCarWithView.so,libCarWithSettings.so,carwith_sched4.so,app.conf,...}
│  └─ scripts/{deploy.sh,uninstall.sh}
└─ carwith-stage4-0.1.0.tar.gz
dist/
├─ TeslaCarWith-Manager.exe
└─ TeslaCarWith-Manager.exe.sha256
```

`build/` 和 `dist/` 都不会被 Git 跟踪。不要把专有依赖、日志、备份或含个人信息的配置上传到公开 fork。

## 5. 只构建 Windows 管理器

如果你已经在别处生成了车机运行包，只想要 Windows 图形界面：

```powershell
$env:ZIG = "C:\path\to\zig.exe"
py -3.13 .\build_manager_exe.py
```

`build_manager_exe.py` 只需要 Python、Zig 和生成好的 tarball，不需要车机 SDK 头文件。

## 6. 常见问题

| 现象 | 处理 |
| --- | --- |
| `[ERROR] Missing dependency directory` | 把头文件/库放到 `deps/`，或设置上面的 `CARWITH_*` 环境变量。 |
| `Missing link library` | 检查 `CARWITH_SYSLIB_DIR` 中是否存在 §2.2 列出的精确 `.so` 文件名。 |
| `Missing ICCOA source` / mbedTLS 报错 | `third_party/touareg-iccoa` 未克隆、不完整或提交不对。 |
| 找不到 Zig | 把 `ZIG` 设置为 `zig.exe` 的绝对路径（0.14.1）。 |
| Python 无法导入 `capstone`/`elftools`/`PIL` | 用与构建相同的 Python 执行依赖安装（`py -3.13`）。 |
| 管理器构建提示缺少 tarball | 先成功执行 `build_stage4.py`。 |
| 插件在车机上拒绝加载 | 属于预期的 fail-closed 校验：Build ID/ABI 与已验证的 2026.2.11 Atom 基线不匹配。不要删掉这个检查；这些偏移量不适用于其它固件。 |

## 7. 合规与安全提醒

- 不要上传你提取的车机头文件、库、固件转储、备份、SSH 密钥、日志或配置。`.gitignore` 排除了常见路径，但不能代替你自己检查 `git status` 与暂存内容。
- 本指南不解释如何获取 root 或 SSH 访问。在车机上安装任何东西都需要你自己已有的合法授权。
- 仅在停车状态下构建、测试与部署。错误的二进制或依赖可能影响车机启动；安装前先理解卸载恢复路径。
