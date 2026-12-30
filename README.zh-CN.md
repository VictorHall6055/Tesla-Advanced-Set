# Tesla Advanced Set

[English](README.md) · [简体中文](README.zh-CN.md)

**面向 Intel Atom（MCU2）特斯拉车机的原生高级设置与小米 CarWith（ICCOA CarLink）增强套件——零只读根分区写入、全功能可逆，集成硬件 AES-NI 加速投屏、5 GHz 无线自愈热点、Atom 原生全屏 UI、哨兵模式远程查看、5 项纯内存 OTA 屏蔽、QtCar 防重启补丁与 Atom 浏览器多挡位优化。**

<p>
  <img alt="平台：Tesla Intel Atom / MCU2" src="https://img.shields.io/badge/%E5%B9%B3%E5%8F%B0-Tesla%20Intel%20Atom%20(MCU2)-d97706">
  <img alt="实测车机版本：2026.2.11" src="https://img.shields.io/badge/%E5%AE%9E%E6%B5%8B%E8%BD%A6%E6%9C%BA%E7%89%88%E6%9C%AC-2026.2.11-2563eb">
  <img alt="参考车型：2021 款 Model 3" src="https://img.shields.io/badge/%E5%8F%82%E8%80%83%E8%BD%A6%E5%9E%8B-2021%20Model%203-b91c1c">
  <img alt="许可证：GPL-3.0" src="https://img.shields.io/badge/%E8%AE%B8%E5%8F%AF%E8%AF%81-GPL--3.0-16a34a">
  <img alt="不提供 root 方法" src="https://img.shields.io/badge/root%20%E6%96%B9%E6%B3%95-%E4%B8%8D%E6%8F%90%E4%BE%9B-475569">
</p>

> [!IMPORTANT]
> **已验证的参考环境：2021 款特斯拉 Model 3，Intel Atom（MCU2）车机芯片，车机固件版本 `2026.2.11`。**
> 其他年款、车型、硬件版本、车机固件、手机或地区均**未验证，请自行测试并自负风险**。AMD Ryzen（MCU3）车机二进制与偏移量完全不同，不适用本项目。
>
> **关于 root：** 本项目仅面向你本人车辆已经具备合法授权 root/SSH 环境的场景，**不提供任何 root 方法**——没有漏洞利用、没有提权教程、没有私钥、也没有开启 root 服务的步骤。
>
> **安全与可逆设计：** **零写入只读根分区（`/`、`/usr`、`/etc`）**、**不关闭 `dm-verity`**、`QtCar` 全程保持 **AppArmor `enforce`**，所有编译产物自动校验 **`0 YMM/ZMM`**（严格 Goldmont 兼容，零 AVX/AVX2），全部增强功能**默认关闭且支持随时一键还原原厂**。

---

## 核心功能一览

项目通过原生 QtCar 插件在车机应用栏提供 **`CarWith`** 与 **`高级设置`（`CW Settings`）** 两个入口。高级设置采用特斯拉原生 V12 风格的 **6 分栏界面**（`状态`、`画面与音频`、`全屏与哨兵`、`OTA 屏蔽`、`车机增强`、`系统与维护`），支持日间/夜间模式自适应与车机大字号排版。

### 1. 车机硬件实时监控与 5 GHz 无线自愈热点（`状态`）
- **纵向三行硬件监控**（每 2 秒自动刷新）：实时显示 **CPU**（核数/占用/温度）、**内存**（已用/总量/温度）、**磁盘 `/home`**（已用/总量/温度）及状态色进度条。
- **一键优化加速（`立即优化`）**：安全清理运行日志并释放 Linux PageCache 缓存。
- **协同 BSA 蓝牙广播（`0xFCFB`）自动接管**：监听 `/var/run/bsa_server/bt-daemon-socket` 的创建与重启，即使冷启动时 `bsa_server` 尚未就绪或后续重启，也会在 1.5 秒内自动接管并恢复蓝牙弹窗广播。
- **5 GHz 自愈热点（`TeslaCW-5G`，信道 149 / 5745 MHz）**：车机原厂 Wi-Fi 开关切换时原地重置 `cw0` 接口（避免 `bcmdhd` 驱动 `Multi p2p not supported` 槽位泄漏），3 秒内自动恢复热点与 DHCP；支持屏幕数字键盘修改密码（开源版默认占位密码 **`246813579`**，使用前请修改）；支持车载 4G 流量共享并严格隔离 `192.168.90.0/24` 车辆内网。

### 2. 小米 CarWith 原生投屏：有线 USB + 5 GHz 无线（`画面与音频`）
- **Intel Atom 硬件 AES-NI + PCLMULQDQ 加速**（[`src/stage4/mbedtls_aesni_atom.c`](src/stage4/mbedtls_aesni_atom.c)）：使用 128 位 XMM 硬件指令（`0 YMM/ZMM`，通过 NIST SP 800-38D 官方测试向量校验）加速 ICCOA AES-128-GCM 音视频流解密，吞吐提升约 **20 倍**，实测 `carwith-link` CPU 占用从 ~25% 降至 **~3.9%**。
- **Intel VAAPI（`iHD`）零拷贝硬解 + `FilterGood` 高清缩放**：直绘窗口 XRender 硬件双线性滤波，并对缩放全屏裁剪 4 px 宏块边缘白线。
- **三种原生比例画布模式（均不强制拉伸）**：
  - **全屏优先**（`1280×734` → `1536×876`，严格匹配 `1920:1100` 全屏比例）
  - **分屏优先**（`1024×888`，严格匹配 `1180:1020` 分屏比例）
  - **自适应铺满**：分屏与全屏切换停留 450 ms 后自动快速重连协商对应铺满分辨率。
- **零阻塞异步音频通路**：FAAD2 48 kHz 立体声 ALSA 输出（支持 `app_out_chromium` / `app_out_media` 切换及 10%~100% 音量调节），仅在音频切入播放时异步同步一次车机媒体通道（`audioctl source-select 0`），播放期间零 `fork()` 阻塞与丢帧。
- **精准多指触控与特斯拉原生体验**：原生 `QtCarTouch` 多指透传（自动屏蔽重复 X11/XTest 鼠标注入）、边缘滑动手势、左方向盘滚轮切歌/播放暂停、倒车/盲区/泊车辅助自动让出与恢复、连接成功自动弹出 CarWith。

### 3. Atom 原生全屏 UI 与哨兵模式远程查看（`全屏与哨兵`）
- **Atom 车机原生全屏 UI（免重启）**：纯内存解锁左侧可视化车模栏拖动展开全屏，**不修改原厂 3D 车模**，挂挡行驶自动收起，关闭开关即刻还原。
- **哨兵模式远程查看摄像头（CN 解锁，P 挡联锁）**：精确 MD5 校验 fail-closed，通过纯 `/tmp` bind mount 启用 `QtCarServer` + `hermes-livestream` + `libQtCarGUI` 远程摄像头能力（本仓库仅包含车机端脚本与源码，不附带第三方手机 APK/Bundle）。

### 4. 五项纯内存 OTA 屏蔽与弹窗拦截（`OTA 屏蔽`）
5 个开关均支持**零写盘、免重启、纯内存实时生效与撤销**，带 Atom `2026.2.11` 字节特征校验（fail-closed）：
1. **屏蔽 OTA 域名与弹窗 (`va.tesla.cn`)**：抑制更新弹窗 DV + 私有 `/etc/hosts` bind mount + `SoftwareUpdateManager::schedulerPopup()`
2. **关闭 OTA 更新检查**：`SoftwareInstallPopup::canUpdate()`
3. **屏蔽状态栏更新项**：`ScheduleStatusBarItem::updateAvailableChanged()`
4. **屏蔽更新弹窗图标**：`SoftwareUpdateStatusItem::updateIcon()`
5. **屏蔽软件更新管理**：`SoftwareUpdateManager::gearChanged()`

### 5. QtCar 防重启补丁与可选车机增强（`车机增强`）
- **QtCar 防重启补丁**：纯内存拦截 `CarConfigChangeProcessRestarter::restartProcess()`，解决加装外设模块或配置变更触发的车机概率重启（带字节校验，随时可关）。
- **可选增强开关**（全部默认关闭、独立可逆，底部提供 **一键撤销全部车机增强**）：行驶中观看剧场（仅限副驾）、行驶中个性喇叭（不影响原厂喇叭）、屏幕座椅调节入口。

### 6. Atom 浏览器深度优化、维护模式与软重启（`系统与维护`）
参考特斯拉 `2026.44.25.2` Atom 浏览器优化思路，以**零写只读根分区**方式通过 cgroup v1 与 `/tmp` bind mount 实现（[`scripts/browser_boost.sh`](scripts/browser_boost.sh)）：
- **浏览器内存上限三挡可选**：**`1G` / `1.5G（原厂）` / `2G（推荐）`**，实时动态调节 `chromium`、`chromium-gpu`、`chromium-app`、`chromium-fullscreen` 内存配额。
- **1.22× 缩放与会话恢复**：`--force-device-scale-factor=1.22` + Chromium 策略 `RestoreOnStartup=1`（最小化或重开浏览器保留标签页）。
- **浏览器缓存扩容（512MB）**：磁盘缓存 `512MB` + 媒体缓存 `256MB`，加快网页二次加载。
- **浏览器广告与追踪拦截**：通过 Chromium 原生 `URLBlocklist` 策略拦截常见网页广告与追踪域名。
- **维护模式（Service Mode）与软重启中控界面（QtCar）**：置于页面最下方，均带 **P 挡安全联锁**（软重启需二次点击确认；重启后 `carwith-rootd` 自动检测新 `QtCar` 并恢复所有图标与功能）。

---

## 界面预览

> **预览说明：** 以下为界面绘制源码的离线文档预览图（非实车拍照），设备名等均为通用占位符。

<table>
  <tr>
    <td width="50%" align="center"><img src="docs/images/preview-home-dark.png" alt="CarWith 等待连接界面（夜间模式）"></td>
    <td width="50%" align="center"><img src="docs/images/preview-settings-dark.png" alt="高级设置预览（夜间模式）"></td>
  </tr>
  <tr>
    <td align="center"><sub>CarWith 等待连接主页（有线 USB / 5 GHz 无线）</sub></td>
    <td align="center"><sub>连接与热点设置预览</sub></td>
  </tr>
  <tr>
    <td width="50%" align="center"><img src="docs/images/preview-settings-advanced.png" alt="高级设置预览（日间模式）"></td>
    <td width="50%" align="center"><img src="docs/images/preview-settings-keypad.png" alt="热点密码屏幕数字键盘"></td>
  </tr>
  <tr>
    <td align="center"><sub>日间模式增强选项与一键撤销</sub></td>
    <td align="center"><sub>修改热点密码的屏幕数字键盘</sub></td>
  </tr>
</table>

更多预览：[主页 · 日间模式](docs/images/preview-home-light.png)。

---

## 工作原理与持久化说明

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
   │      └─ AAC   → FAAD2 → ALSA 48kHz（异步 DSP 通道切换）               │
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

### 持久化与重启恢复
- **日常休眠唤醒 / 软重启中控（`QtCar`）**：`carwith-rootd` 常驻后台，**自动重注入并恢复所有功能与图标**。
- **双滚轮硬重启 / 整车冷启动**：安装包、全部开关配置 `settings.conf` 与手机配对密钥均持久保存在 `/opt/games/var/carwith/`（每 30 秒自动同步落盘）。因车机根分区为只读 `dm-verity`（零修改），冷启动获取 root 后执行一行：
  ```sh
  [ -f /opt/games/var/carwith/boot.sh ] && sh /opt/games/var/carwith/boot.sh >/tmp/carwith-boot.log 2>&1 &
  ```
  即可在 5 秒内免重启自动恢复全部功能与设置。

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

## 兼容性、隐私脱敏与免责声明

| 项目 | 已验证的参考环境 |
| --- | --- |
| 车型 | **2021 款特斯拉 Model 3** |
| 车机芯片 | **Intel Atom（MCU2）** — Intel Atom A3950 @ 1.60 GHz（Goldmont，支持 AES-NI / PCLMULQDQ，Intel HD 505 `iHD`） |
| 车机版本 | **2026.2.11**（Qt 4.8.7 `QtCar`，Buildroot Linux，X11） |

- **其他车型、年款、芯片（如 AMD Ryzen / MCU3）或其他车机版本均未验证，请自行测试。**
- 本仓库为完全独立的脱敏导出树：**不含个人热点密码、MAC 地址、VIN、手机序列号、SSH 私钥、原厂固件转储、APK/Bundle、运行日志或本机目录路径**。开源版默认热点密码为公开占位值 `246813579`，启用前请在高级设置中修改。
- **不提供任何 root 方法。** 本项目为独立爱好者研究项目，与特斯拉、小米、博通无任何关联。源码基于 **GNU GPL v3.0** 开源（见 [LICENSE](LICENSE)），第三方致谢与声明见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。请务必在停车挂 P 挡时测试，行车安全第一。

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
