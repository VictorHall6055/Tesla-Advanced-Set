# Tesla Advanced Set

[English](README.md) · [简体中文](README.zh-CN.md)

**面向 Intel Atom（MCU2）特斯拉车机的原生高级设置与小米 CarWith（ICCOA CarLink）全功能增强套件——零只读根分区写入、全功能可逆，参考特斯拉官方 `2026.44.25.2` OTA 逻辑深度优化 Atom 车机娱乐系统与浏览器流畅度（`1G/1.5G/2G` 内存三挡、`1.22×` 缩放与会话恢复、`512MB` 缓存扩容、广告拦截、一键优化释放内存），并集成硬件 AES-NI 加速投屏、5 GHz 自愈无线热点与有线 USB 投屏、纵向实时硬件监控、Atom 原生全屏 UI、哨兵模式远程查看、5 项纯内存 OTA 屏蔽、QtCar 防重启补丁、维护模式与 P 挡软重启。**

<p>
  <img alt="平台：Tesla Intel Atom / MCU2" src="https://img.shields.io/badge/%E5%B9%B3%E5%8F%B0-Tesla%20Intel%20Atom%20(MCU2)-d97706">
  <img alt="实测车机版本：2026.2.11" src="https://img.shields.io/badge/%E5%AE%9E%E6%B5%8B%E8%BD%A6%E6%9C%BA%E7%89%88%E6%9C%AC-2026.2.11-2563eb">
  <img alt="参考车型：2021 款 Model 3" src="https://img.shields.io/badge/%E5%8F%82%E8%80%83%E8%BD%A6%E5%9E%8B-2021%20Model%203-b91c1c">
  <img alt="许可证：GPL-3.0" src="https://img.shields.io/badge/%E8%AE%B8%E5%8F%AF%E8%AF%81-GPL--3.0-16a34a">
  <img alt="不提供 root 方法" src="https://img.shields.io/badge/root%20%E6%96%B9%E6%B3%95-%E4%B8%8D%E6%8F%90%E4%BE%9B-475569">
</p>

> [!IMPORTANT]
> **仅供 `2026.2.11` Intel Atom（MCU2）车机使用，其他车机系统版本请勿直接使用！**
> **已验证的参考环境：2021 款特斯拉 Model 3，Intel Atom（MCU2）车机芯片，车机版本 `2026.2.11`。**
> 其他年款、车型、硬件版本、车机固件、手机或地区均**未验证，请勿直接在其他系统版本上强行安装**（`deploy.sh` 与二进制插件均带有 GNU Build ID 严格校验，不匹配会拒绝加载）。AMD Ryzen（MCU3）车机二进制与偏移量完全不同，不适用本项目。
>
> **关于 root：** 本项目仅面向你本人车辆已具备合法授权 root/SSH 环境的场景，**不提供任何 root 方法**——没有漏洞利用、没有提权教程、没有私钥、也没有开启 root 服务的步骤。
>
> **安全与可逆设计：** **零写入只读根分区（`/`、`/usr`、`/etc`）**、**不修改 `dm-verity`**、`QtCar` 全程保持 **AppArmor `enforce`**，所有编译产物自动校验 **`0 YMM/ZMM`**（严格 Goldmont 兼容，零 AVX/AVX2），所有车机增强开关**默认关闭且支持随时一键还原原厂**。

---

## 预编译下载（仅限 `2026.2.11` Atom 车机）

> [!WARNING]
> **版本专用警告：** 以下预编译文件**专用于 `2026.2.11` 固件的 Intel Atom（MCU2）车机**，其他车机系统版本请勿直接使用！

| 文件 | 用途 | 适用范围 |
| --- | --- | --- |
| [`releases/TeslaCarWith-Manager.exe`](releases/TeslaCarWith-Manager.exe)（[SHA-256](releases/TeslaCarWith-Manager.exe.sha256)） | Windows 一键安装 / 一键卸载管理工具（内置完整编译包与持久化/还原脚本） | **仅限 2026.2.11 Intel Atom (MCU2)** |
| [`releases/TeslaBundleHook-1.3.apk`](releases/TeslaBundleHook-1.3.apk) | 安卓端 LSPosed 模块（用于配合车机端「哨兵模式远程查看摄像头」开启 Tesla App 入口） | 需安卓手机已安装 LSPosed（作用域勾选 Tesla） |

---

## 最新界面预览（特斯拉原生 V12 风格 · 6 分栏大字号 UI）

> **预览说明：** 以下 6 张主界面预览图按最新 [`src/stage4/carwith_view4.c`](src/stage4/carwith_view4.c) 排版 2× 超采样离线渲染（非实车拍照），已完整脱敏，热点密码使用公开默认占位值 `246813579`，设备名为通用 `Xiaomi Phone`。

<table>
  <tr>
    <td width="50%" align="center"><img src="docs/images/preview-tab0-status-dark.png" alt="状态页：纵向硬件监控、优化加速、蓝牙与 5GHz 自愈热点（夜间模式）"></td>
    <td width="50%" align="center"><img src="docs/images/preview-tab1-display-dark.png" alt="画面与音频页：三模式原生比例画布、音量、音频输出与倒车恢复（夜间模式）"></td>
  </tr>
  <tr>
    <td align="center"><sub><b>分栏 1 · 状态</b>：纵向 CPU/内存/磁盘监控 + 实时温度、一键优化加速、BLE 0xFCFB、5 GHz 自愈热点、4G 流量共享与密码修改</sub></td>
    <td align="center"><sub><b>分栏 2 · 画面与音频</b>：全屏优先 / 分屏优先 / 自适应铺满、音量调节、ALSA 通道、连接自动打开、布局记忆与倒车恢复</sub></td>
  </tr>
  <tr>
    <td width="50%" align="center"><img src="docs/images/preview-tab2-fullscreen-sentry.png" alt="全屏与哨兵页：Atom 原生全屏 UI 与哨兵模式远程查看摄像头"></td>
    <td width="50%" align="center"><img src="docs/images/preview-tab3-ota-dark.png" alt="OTA 屏蔽页：五项纯内存零写盘免重启 OTA 屏蔽与弹窗拦截"></td>
  </tr>
  <tr>
    <td align="center"><sub><b>分栏 3 · 全屏与哨兵</b>：Atom 车机原生全屏 UI（免重启、不改 3D 车模）与哨兵模式远程查看摄像头（CN 解锁）</sub></td>
    <td align="center"><sub><b>分栏 4 · OTA 屏蔽</b>：5 项纯内存实时生效 OTA 屏蔽与弹窗拦截开关（含字节签名校验）</sub></td>
  </tr>
  <tr>
    <td width="50%" align="center"><img src="docs/images/preview-tab4-tweaks-light.png" alt="车机增强页：行驶中剧场、个性喇叭、座椅调节、QtCar 防重启与一键撤销（日间模式）"></td>
    <td width="50%" align="center"><img src="docs/images/preview-tab5-system-browser.png" alt="系统与维护页：Atom 浏览器 1G/1.5G/2G 与多项优化、维护模式与软重启"></td>
  </tr>
  <tr>
    <td align="center"><sub><b>分栏 5 · 车机增强（日间模式）</b>：行驶中观看剧场、行驶中个性喇叭、座椅调节、QtCar 防重启补丁与一键撤销全部增强</sub></td>
    <td align="center"><sub><b>分栏 6 · 系统与维护</b>：顶部 Atom 浏览器 1G/1.5G/2G 内存上限、1.22× 缩放会话恢复、512MB 缓存、广告拦截；底部维护模式与 P 挡软重启</sub></td>
  </tr>
  <tr>
    <td width="50%" align="center"><img src="docs/images/preview-home-dark.png" alt="CarWith 等待连接主页（夜间模式）"></td>
    <td width="50%" align="center"><img src="docs/images/preview-settings-keypad.png" alt="修改热点密码的屏幕数字键盘"></td>
  </tr>
  <tr>
    <td align="center"><sub><b>CarWith 投屏主页</b>：有线 USB / 5 GHz 无线待机连接页（<a href="docs/images/preview-home-light.png">查看日间模式</a>）</sub></td>
    <td align="center"><sub><b>热点密码数字键盘</b>：屏幕内直接修改 5 GHz 热点密码并立即生效（至少 8 位数字）</sub></td>
  </tr>
</table>

---

## 全部功能详表

安装后会在车机应用栏原生接入 **`CarWith`** 与 **`高级设置`（`CW Settings`）** 两个图标，后台由空闲 CPU 仅 `0.0%` 的 `carwith-rootd` 守护托管。

### 1. 小米 CarWith（ICCOA CarLink）原生投屏：有线 USB + 5 GHz 无线

| 模块 | 功能与技术细节 |
| --- | --- |
| **有线 USB AOA 投屏** | 车机端直接通过 `libusb` 运行 USB AOA（[`src/stage4/linux_aoa_usb.c`](src/stage4/linux_aoa_usb.c)），内置 xHCI 端口限流冷却保护；无线待机状态下插线自动无缝切换有线；与无线共用统一 `car_id`（手机端只出现一辆车）。 |
| **5 GHz 自愈车机热点** | 内置 `cw0` 5 GHz SoftAP（`TeslaCW-5G`，信道 149 / 5745 MHz）与内置 DHCPv4 服务（[`src/stage5/carwith_wifi_ap.c`](src/stage5/carwith_wifi_ap.c)）。在车机原厂开关切换 Wi-Fi 时原地重置 `cw0` 接口（彻底避免 `bcmdhd` 驱动 `Multi p2p not supported` 槽位泄漏），3 秒内自动自愈重建热点。 |
| **自动接管 BSA 蓝牙广播（`0xFCFB`）** | 协同 Broadcom BSA 协议栈广播 CarWith UnionShare 服务（[`src/stage5/carwith_bsa_ble.c`](src/stage5/carwith_bsa_ble.c)），持续监听 `/var/run/bsa_server/bt-daemon-socket` 的创建与 inode 变更；即使冷启动时 `bsa_server` 尚未启动或中途重启，1.5 秒内自动接管并恢复手机自动弹窗。首次配对 PIN：`123456`。 |
| **热点共享车载 4G 流量** | 独立 iptables 链（`CARWITH_AP` / `CARWITH_FWD` / `CARWITH_NAT`）为热点设备提供互联网访问，并显式阻断通往车机内部网段 `192.168.90.0/24` 的转发。 |
| **Atom 硬件 AES-NI + PCLMULQDQ 加速** | 原创 Intel Goldmont 128 位 XMM 硬件加密实现（[`src/stage4/mbedtls_aesni_atom.c`](src/stage4/mbedtls_aesni_atom.c) + [`mbedtls_config_atom.h`](src/stage4/mbedtls_config_atom.h)，`0 YMM/ZMM`，通过 NIST SP 800-38D AES-128-GCM/ECB 测试向量校验），将 ICCOA 音视频流解密吞吐提升约 **20 倍**，实测 `carwith-link` CPU 占用从 ~25% 降至 **~3.9%**。 |
| **VAAPI 零拷贝硬解 + 高清缩放** | FFmpeg Intel VAAPI（`iHD`）硬解直出 X11 Pixmap（保留软解回退），直绘窗口 XRender 硬件双线性滤波（`FilterGood`）并裁剪全屏 4 px 宏块边缘白线，画面清晰锐利。 |
| **三种原生比例画布（不强制拉伸）** | **全屏优先**（`1280×734` → `1536×876`，精确匹配 `1920:1100`）、**分屏优先**（`1024×888`，精确匹配 `1180:1020`）、**自适应铺满**（切换分屏/全屏停留 450 ms 后自动快速重连协商精确对应分辨率，过渡期间自动保帧）。 |
| **零卡顿异步 ALSA 音频** | FAAD2 解码输出 48 kHz 立体声 ALSA（可选 `app_out_chromium` 或 `app_out_media`，10%~100% 实时音量调节）；仅在音频由静音切入播放时异步切换一次车机媒体通道（`audioctl source-select 0`），播放期间零 `fork()` 阻塞、零音频丢包。 |
| **精准多指触控与原生交互** | 原生 `QtCarTouch` 多指透传（自动屏蔽 X11/XTest 重复鼠标事件避免拖地图断触与跳变）、极窄边缘手势（`56px / 64px` 左滑全屏/回缩分屏）、原生顶部下拉收起、左方向盘滚轮切歌/播放暂停（卸载自动恢复原厂）、倒车/盲区/泊车辅助/告警自动让出与延时恢复、连接成功自动打开 CarWith、布局记忆与日夜间模式跟随。 |

### 2. 实时硬件监控与连接管理（分栏 1 · `状态`）

| 功能 | 说明 |
| --- | --- |
| **纵向三行硬件监控** | 每 2 秒实时采集车机内核与温控传感器数据，纵向通栏展示 **CPU**（核数 / 占用率 / 温度）、**内存**（已用 / 总量 / 温度）、**磁盘 `/home`**（已用 / 总量 / 温度）与状态色进度条。 |
| **一键优化加速（`立即优化`）** | 安全清空过长运行日志并释放 Linux PageCache（`drop_caches=1`），快速释放可用内存且不影响正常车机服务。 |
| **无线与配对管理** | 独立开关 **CarWith 蓝牙广播**、**5 GHz 车机热点**、**热点共享车载 4G**；屏幕数字键盘实时修改 **热点密码**（开源版默认占位密码 `246813579`，启用前请修改）；底部提供 **一键修复连接**、**配对新手机**、**取消配对**。 |

### 3. Atom 原生全屏 UI 与哨兵模式远程查看（分栏 3 · `全屏与哨兵`）

| 功能开关 | 实车效果（`2026.2.11` Atom） | 如何撤销 |
| --- | --- | --- |
| **Atom 车机原生全屏 UI（免重启）** | 纯内存补丁解锁 `VehicleUtils::supportsExtendedAutopilotViz()` 与 `allowExtendedAutopilotVizForCurrentShiftState()`，左侧可视化车模栏出现原生拖动条向右展开全屏，**不修改原厂 3D 车模**，挂挡行驶自动收起。 | 关闭开关即刻还原原厂字节，无需重启。 |
| **哨兵模式远程查看摄像头（CN 解锁）** | **P 挡安全联锁**；精确 MD5 校验 fail-closed，通过纯 `/tmp` bind mount 启用 `QtCarServer` + `hermes-livestream` 与内存 `libQtCarGUI` 门控（远程实时摄像头与行车记录仪回放）。*（仅含车机端实现；手机端国区客户端需自行配合兼容 LSPosed 模块，本仓库不分发第三方 APK/Bundle。）* | 关闭开关、停止或卸载即卸载挂载并恢复原厂进程。 |

### 4. 五项纯内存 OTA 屏蔽与弹窗拦截（分栏 4 · `OTA 屏蔽`）

全部 5 项均**零写盘、免重启、纯内存实时生效与还原**，带 Atom `2026.2.11` 精确字节签名校验（不匹配自动拒绝加载）：

| 序号 | 开关名称 | 拦截机制 / 内存补丁位置 |
| --- | --- | --- |
| 1 | **屏蔽 OTA 域名与弹窗 (`va.tesla.cn`)** | 设置 `GUI_suppressSoftwareUpdatePopup=true` + 私有 `/etc/hosts` bind mount 黑洞 `va.tesla.cn` + 补丁 `SoftwareUpdateManager::schedulerPopup()`（`ret; nop3`）；切换总开关自动联动下方 4 项。 |
| 2 | **关闭 OTA 更新检查** | `SoftwareInstallPopup::canUpdate()`（`41545553` → `31c0c390`，强制返回 `0` 拒绝安装更新）。 |
| 3 | **屏蔽状态栏更新项** | `ScheduleStatusBarItem::updateAvailableChanged()+0x88`（`400f95c6` → `31f69090`）。 |
| 4 | **屏蔽更新弹窗图标** | `SoftwareUpdateStatusItem::updateIcon()+0x2a`（`400f9fc6` → `31f69090`）。 |
| 5 | **屏蔽软件更新管理** | `SoftwareUpdateManager::gearChanged()`（`41545553` → `c3909090`，杜绝挂 D→P 挡弹出软件更新窗口）。 |

### 5. QtCar 防重启补丁与可选车机增强（分栏 5 · `车机增强`）

所有选项**默认关闭、独立可逆**，页面底部提供 **一键撤销全部车机增强**：

| 功能开关 | 作用说明 |
| --- | --- |
| **QtCar 防重启补丁** | 纯内存拦截 `CarConfigChangeProcessRestarter::restartProcess()`（`41574156` → `c3909090`，字节校验 fail-closed），防止外接 CAN 模块上电或配置变化触发的 QtCar 概率重启。 |
| **行驶中观看剧场** | 启用乘员播放数据值（`FEATURE_disablePassengerPlay=false`、`FEATURE_ignorePassengerPlaySeatSensor=true`、`GUI_arcadePassengerPlayAllowed=true`、`GUI_theaterIsLimitedToAudioOnly=false`、`GUI_browserIsLimitedToAudioOnly=false`）及剧场/浏览器门控（仅供副驾使用）。 |
| **行驶中个性喇叭** | 保持 Boombox 个性喇叭音效在行车挡位可用，**不改动 `GUI_disableHorn`，绝不影响原厂喇叭**。 |
| **座椅调节功能** | 设置 `FEATURE_enableSeatAdjustment=true`，开放屏幕座椅调节入口。 |
| **一键撤销全部车机增强** | 一键关闭全部车机增强、5 项 OTA 补丁、防重启、全屏 UI、哨兵远程与全部浏览器优化，恢复所有原厂值并卸载覆盖层。 |

### 6. 按官方 `2026.44.25.2` OTA 逻辑优化 Atom 娱乐系统流畅度、维护模式与软重启（分栏 6 · `系统与维护`）

针对老款 Intel Atom 车机浏览器易卡顿、切后台重载、内存吃紧的痛点，参考特斯拉官方 **`2026.44.25.2`** 大版本 OTA 对 Atom 浏览器的核心优化思路，在 `2026.2.11` 上通过**零写只读根分区**的 Linux cgroup v1 调优与 `/tmp` bind mount 安全复现（[`scripts/browser_boost.sh`](scripts/browser_boost.sh)），大幅提升 Atom 娱乐系统与网页流畅度：

| 优化与控制项 | 对 Atom 车机娱乐系统流畅度的提升 |
| --- | --- |
| **浏览器内存上限三挡可选（`1G` / `1.5G` / `2G`）** | 突破原厂保守内存限制，支持一键切换至 **`2G`（推荐）**（或 `1G` / 原厂 `1.5G`），按安全 `memsw`/`mem` 顺序实时扩充 `chromium`、`chromium-gpu`、`chromium-app`、`chromium-app-gpu`、`chromium-fullscreen` 内存配额，显著减少标签页频繁重载与系统卡顿。 |
| **1.22× 缩放与会话恢复** | 通过 `/tmp` bind mount `/etc/chromium.env` 注入 `--force-device-scale-factor=1.22` 与 `--renderer-process-limit=4`，降低 Atom HD 505 核显渲染负载并提升页面清晰度；同时通过 Chromium 策略开启 `RestoreOnStartup=1`，最小化或重开浏览器自动保留会话与标签页。 |
| **浏览器缓存扩容（`512MB` + `256MB` 媒体缓存）** | 通过 Chromium 策略将磁盘缓存扩至 `512MB`（`DiskCacheSize`）、媒体缓存扩至 `256MB`（`MediaCacheSize`），减少重复加载与网络卡顿，网页二次开启更顺滑。 |
| **浏览器广告与追踪拦截** | 通过 Chromium 原生 `URLBlocklist` 策略拦截常见网页广告与追踪脚本，减少多余 JS 执行，释放 Atom CPU 与内存占用。 |
| **维护模式（Service Mode）** | 置于页面底部，带 **P 挡安全联锁**，一键进入特斯拉原厂维护诊断界面（`sdv GUI_serviceMode true`）。 |
| **软重启中控界面（QtCar）** | 置于页面底部，带 **P 挡安全联锁 + 二次点击确认**；仅重启中控 UI（约 10 秒），不影响热点与配置，重启后 `carwith-rootd` 自动检测新 `QtCar` 并重新注入全部图标与功能。 |

> **说明**：Chromium 内核版本升级（v140 → v155）与 `/home` 分区储存配额扩容属于系统固件级只读分区改动；本套件在不触碰只读根分区与分区表的前提下，将 **2GB 内存上限、1.22× 缩放与会话保留、缓存扩容、内置广告拦截与一键页缓存释放** 全部以可逆方式落地，兼顾流畅度与车机安全。

### 7. 安全架构、持久化与 Windows 一键管理工具

- **Fail-Closed 严格校验**：所有 QtCar 插件加载前核验 `QtCar` / `libQtCarGUI` / `libQtCarUIFramework` 的精确 GNU Build ID 与 `ExternalInteractiveView` 视图 ABI 大小（`0x900`），不匹配直接拒绝加载。
- **二次熔断保护与回滚账本**：`carwith-rootd`（空闲 `0.0%` CPU）记录全部 PID、bind mount 与防火墙链；若 `QtCar` 在 10 秒稳定窗口内连续异常两次，立即自动回滚并验证 AppArmor `enforce`。
- **零写根分区持久化（`/opt/games/var/carwith/`）**：持久保存带 SHA-256 校验的安装包、`boot.sh`、`uninstall.sh`、`settings.conf` 与手机配对密钥 `link_state/`（每 30 秒自动同步落盘）。
  - **日常休眠唤醒 / 软重启中控**：100% 自动保持与恢复，无需任何干预。
  - **双滚轮硬重启 / 断电冷启动**：因根分区 `/` 为只读 `dm-verity`（零修改），获取 root 权限后在你的启动脚本末尾加入下面这一行即可 5 秒免重启自动恢复全部功能与设置：
    ```sh
    [ -f /opt/games/var/carwith/boot.sh ] && sh /opt/games/var/carwith/boot.sh >/tmp/carwith-boot.log 2>&1 &
    ```
- **Windows 一键安装/卸载工具（`TeslaCarWith-Manager.exe`，[`src/manager_win/`](src/manager_win)）**：内置运行包与脚本，复用 Windows OpenSSH（`ssh.exe` / `scp.exe -O`）连接你已有的合法 SSH，强制确认车辆处于 P 挡静止状态，上传后在车机端校验 SHA-256，支持 **检查状态**、**一键安装/更新**、**仅停止运行**、**彻底卸载恢复原厂**。

---

## 工作原理与源码目录

```text
 小米手机 — 系统自带 CarWith（ICCOA CarLink）
        │
        ├── USB AOA（libusb，带 xHCI 冷却保护）──────────────────┐
        │                                                        │
        └── 5 GHz Wi-Fi ── cw0 SoftAP（信道 149）+ DHCP         │
             ▲ BSA BLE 0xFCFB（自动监听 bsa_server 启动/重启）   │
             │                                                   ▼
   ┌───────────────────────────────────────────────────────────────────────┐
   │  carwith-link（ICCOA 会话 + Atom AES-NI/PCLMULQDQ + UIBC 触控）       │
   │      ├─ H.264 → FFmpeg + Intel VAAPI iHD → X11 Pixmap                 │
   │      └─ AAC   → FAAD2 → ALSA 48 kHz（异步单次 DSP 通道同步）          │
   └───────────────────────────────────────────────────────────────────────┘
        ▲                                                 ▲
   carwith-view（XRender FilterGood + 6 分栏原生高级设置）│
        ▲                                                 │
   QtCar 插件（libCarWithView.so / libCarWithSettings.so / carwith_sched4.so）
        └─ Build ID 严格校验、布局/触控/方向盘、纯内存增强补丁

   carwith-rootd（0.0% 空闲 CPU 托管守护、二次熔断保护、AppArmor enforce）
   持久化存储：/opt/games/var/carwith/（settings.conf、配对密钥、SHA-256 校验 boot.sh）
   Windows 工具：TeslaCarWith-Manager.exe ── 已有授权 SSH ──► 一键部署 / 卸载还原
```

| 目录 / 文件 | 说明 |
| --- | --- |
| [`src/common/`](src/common) | 固件兼容常量（Build ID、ABI 校验）、X11 IPC atoms、`carwith-ctl` 状态查询工具 |
| [`src/stage4/`](src/stage4) | 投屏核心、**Atom AES-NI/PCLMULQDQ 硬件加密**（`mbedtls_aesni_atom.c`、`mbedtls_config_atom.h`）、VAAPI 硬解、异步 ALSA 音频、6 分栏原生高级设置与合成器（`carwith_view4.c`）、诊断探针 |
| [`src/stage5/`](src/stage5) | 自愈 5 GHz SoftAP + DHCP/NAT（`carwith_wifi_ap.c`）、自动接管 BSA BLE 广播（`carwith_bsa_ble.c`） |
| [`src/plugin/`](src/plugin) | QtCar `LoadPlugin` 入口、布局/触控/方向盘桥接、纯内存增强补丁（`carwith_tweaks.cpp`） |
| [`src/inject/`](src/inject) | `ptrace_call` 辅助与进程内 QtTimer 调度插件 |
| [`src/rootd/`](src/rootd) | 托管守护进程、回滚账本、OTA `/etc/hosts` 挂载、浏览器/哨兵/维护模式/软重启 IPC |
| [`src/manager_win/`](src/manager_win) | Windows 一键安装与卸载图形化管理器 |
| [`scripts/`](scripts) | `deploy.sh`、`uninstall.sh`、`boot_persist.sh`、`uninstall_persist.sh`、`sentry_live_cam.sh`、`browser_boost.sh` |
| [`assets/`](assets) | 应用图标与特斯拉原生应用描述文件 |
| [`docs/`](docs) | 中英文构建指南、最新界面预览图、上游补丁与赞赏码原图 |
| [`build_stage4.py`](build_stage4.py) / [`build_manager_exe.py`](build_manager_exe.py) | Zig 0.14.1 交叉编译脚本（自动校验 `0 YMM/ZMM`）与 Windows EXE 打包脚本 |

---

## 从源码构建

详见 **[构建指南（简体中文）](docs/BUILD.zh-CN.md)** · **[Build guide (English)](docs/BUILD.md)**。

```powershell
py -3.13 -m pip install -r requirements-build.txt
# 请自行从合法获取的车机固件中准备 deps/sdk、deps/qt4、deps/syslibs
git clone https://github.com/luanqibazao0123-bot/touareg-iccoa.git third_party/touareg-iccoa
git -C third_party/touareg-iccoa checkout 5c1d5f93759938e4ccda8a80a41ca8118ae99966
git -C third_party/touareg-iccoa apply ../../docs/patches/iccoa_session_idr_gate.patch
$env:ZIG = "C:\path\to\zig.exe"    # Zig 0.14.1
py -3.13 .\build_stage4.py
py -3.13 .\build_manager_exe.py
```

构建产物（已列入 `.gitignore`）：`build/carwith-stage4-0.1.0.tar.gz` 与 `dist/TeslaCarWith-Manager.exe`。

---

## 兼容性、隐私脱敏与开源致谢

| 项目 | 已验证的参考环境 |
| --- | --- |
| 车型 | **2021 款特斯拉 Model 3** |
| 车机计算单元 | **Intel Atom（MCU2）** — Intel Atom A3950 @ 1.60 GHz（Goldmont，支持 AES-NI / PCLMULQDQ，Intel HD Graphics 505 `iHD`） |
| 车机固件 | **2026.2.11**（Qt 4.8.7 `QtCar`，Buildroot Linux，X11） |

- **隐私与脱敏说明**：本公开仓库为独立整理的干净源码树，**不含任何个人热点密码、MAC 地址、VIN、手机序列号、SSH 私钥、原厂固件转储、APK/Bundle、运行日志或作者本机路径**。默认热点密码为公开占位值 `246813579`，启用前请在「状态」页修改。在 Issue 中反馈问题或贴日志前请务必隐去个人隐私信息。
- **许可证与致谢**：本仓库原创代码以 **GNU GPL v3.0** 开源（见 [LICENSE](LICENSE)）；开发过程中参考了 **touareg-iccoa**、**allplay-tesla**、**tesla-apviz-models**、**tesla-cn-live-camera-mod**、**RootSSHCarPlay**、**FAAD2**、**mbedTLS** 等开源项目与社区研究，详细致谢与许可条款见 **[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)**。

---

## ⚠️ 免责声明（Disclaimer）

> [!CAUTION]
> **在编译、安装或使用本软件前，请务必仔细阅读并充分理解以下条款：**
>
> 1. **非官方独立项目**：本项目为独立的非商业爱好者技术研究项目，**与特斯拉（Tesla, Inc.）、小米集团（Xiaomi）、ICCOA/CarLink 联盟、博通（Broadcom）及任何整车或手机厂商均无任何关联，亦未获得其授权、赞助或认可**。所有商标与名称归各自权利人所有。
> 2. **不提供任何 root 方法**：本仓库**不包含、不分发、也不提供**任何车机漏洞利用、提权教程、密钥或绕过车辆访问控制的方法。请仅在你本人拥有或拥有合法修改授权的车辆与设备上使用。
> 3. **“按现状”提供与风险自担**：在汽车中控信息娱乐系统上运行第三方软件可能导致中控重启、界面异常、网络连接中断、OTA 异常或影响原厂质保。本软件按 **“现状（AS IS）”** 提供，**不附带任何明示或默示的担保**；作者不对因使用或无法使用本软件所导致的任何车辆损坏、数据丢失、质保失效、法律纠纷或人身财产损失承担任何责任。
> 4. **行车安全与合规要求**：
>    - **安装、调试、切换实验性车机开关、进入维护模式（Service Mode）以及执行软重启，必须且只能在安全停车并挂入 P 挡的状态下操作。**
>    - **严禁驾驶员在行车过程中观看视频或操作设置/调试界面。** 行驶中观看剧场、个性喇叭、OTA 屏蔽等增强功能均**默认关闭**，部分功能可能受当地交通法规限制或禁止，请务必严格遵守所在地区的法律法规，一切安全与合规责任由使用者自行承担。
>    - OTA 屏蔽仅作尽力而为的弹窗与域名阻断，不会取消已预约或已下载的系统更新。
> 5. **版本限制**：所有二进制偏移与 Build ID 仅在 **2021 款 Model 3 Intel Atom（MCU2）车机版本 `2026.2.11`** 上实车验证，其他车型/固件版本请自行测试，严禁在 AMD Ryzen（MCU3）或未验证固件上强行绕过校验加载。

---

## ❤️ 支持与赞赏

如果 **Tesla Advanced Set** 对你有帮助，欢迎请作者喝一杯咖啡！

<table align="center">
  <tr>
    <td align="center" width="300">
      <a href="https://buymeacoffee.com/victorhall6055" target="_blank">
        <img src="https://img.shields.io/badge/Buy%20Me%20A%20Coffee-Sponsor-FFDD00?style=for-the-badge&logo=buy-me-a-coffee&logoColor=black" alt="Buy Me A Coffee" width="240" />
      </a>
      <br/><br/>
      <a href="https://buymeacoffee.com/victorhall6055">BUY ME A COFFEE</a>
    </td>
    <td align="center" width="300">
      <img src="docs/images/sponsor_qr.png" alt="微信赞赏码 1" width="220" />
    </td>
    <td align="center" width="300">
      <img src="docs/images/sponsor_p4can.jpg" alt="微信赞赏码 2" width="220" />
    </td>
  </tr>
</table>
