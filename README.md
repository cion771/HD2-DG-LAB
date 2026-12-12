# HD2 × DG-LAB

**《绝地潜兵 2》× 郊狼 DG-LAB：将游戏内受伤、异常状态、倒地、肢体损伤与阵亡转换为实时设备反馈。**

自 **v0.9.0** 起，项目采用**纯原生 C++20 独立单文件桌面端**（Win32 + DirectX 11 + Dear ImGui，约 2.7 MB，无需 Python、Rust、WebView2 或任何第三方 DLL），游戏内后端基于 **[MDL3 3.0.0-dev.70 & HD2 Data Hub 0.7.5](https://github.com/Zer0TheObserver/MDL3-preview)**（向下兼容 `dev.47+` / `0.6.0+`）的官方只读 `HD2Data` 接口重写，无需硬编码内存偏移，不再依赖已失效的 Bingus Shared Loader。

[下载最新版 Release](https://github.com/cion771/HD2-DG-LAB/releases/latest) · [快速开始](#快速开始) · [安装 MDL3 游戏内桥](#安装-mdl3-游戏内桥) · [事件与安全限幅](#事件与安全限幅) · [从源码构建](#从源码构建) · [常见问题](#常见问题) · [更新记录](CHANGELOG.md) · [反馈问题](https://github.com/cion771/HD2-DG-LAB/issues)

> [!WARNING]
> 本项目控制人体接触式电刺激设备。使用前请完整阅读 [安全须知](SAFETY.md) 与设备说明书，**务必先使用 Mock 模式完成无硬件自测，再考虑连接真实设备**。
> 严禁将电极贴于头部、颈部或跨胸位置；有心脏起搏器等体内电子植入物或禁忌症者不得使用。软件限幅不能替代人体安全判断。
> 游戏内桥属于实验性社区 Mod，**只读不等于零风险**，不保证反作弊兼容性、账号安全或游戏更新后的稳定性。

---

## 核心特性（v0.9.0）

| 模块 | 说明 |
| --- | --- |
| **原生 C++20 桌面端** | 单文件 EXE（2.7 MB），仅依赖 Windows 10/11 系统 DLL；支持 DPI 感知、系统深浅色标题栏同步、单实例互斥锁与 8 个完整功能页 |
| **MDL3 + HD2Data 后端** | 优先读取官方只读 `HD2Data`（`player`、`buffs`、`zones`、`entity_damaged`/`entity_zone_damaged`/`entity_died`，并在 0.6.5+ 启用 30 Hz `buffs` 刷新率），无需内存偏移；支持延迟自动挂载与回退兼容 |
| **丰富的游戏事件** | 受伤（固定窗口合并）、异常状态（流血/燃烧/腐蚀/毒气/触电/辐射）、倒地（`downed`）、肢体损伤、阵亡、低血量（默认关闭） |
| **双传输自动适配** | 默认同时监听 `bridge_state.json`（MDL3 无 FFI 默认出口）与 UDP `127.0.0.1:47777`，严格保持「心跳不续命」安全不变量 |
| **内置 DG-LAB 服务端** | 纯 C++ RFC 6455 WebSocket 服务端 + 矢量二维码渲染，支持真实郊狼 3.0（Socket v3）与 Mock 模拟设备 |
| **一键部署游戏桥** | 桌面端「游戏桥」页自动检测 `C:\ProgramData\MDL3` 与 `Mods` 目录，支持一键部署/更新 `hd2coyote` 与配置写入（自动 `.bak` 备份） |
| **多重安全保护** | 启动默认**未武装**且不自动检测；全局 **F12** 急停、**F11** 暂停/恢复、单次百分比 + 绝对强度双重硬上限、失焦静音、会话时长上限 |
| **波形库与惩罚累积** | 7 种内置预设 + 自定义 16 位 HEX 波形编辑器与实时柱状预览 + JSON 导入/导出；可选惩罚累积（Ramp）与回落 |

---

## 工作原理

```text
《绝地潜兵 2》+ MDL3 3.0.0-dev.70 + HD2 Data Hub 0.7.5（HD2Data 只读接口）
        │
        │  %LOCALAPPDATA%\hd2coyote\bridge_state.json（默认无 FFI 出口）
        │  或 UDP 127.0.0.1:47777
        ▼
HD2-DG-LAB-0.9.0-cpp.exe（纯原生 C++20 引擎 + DirectX 11 Dear ImGui 界面）
        │  事件判定（伤害合并 / 状态上升沿）→ 规则与波形 → 惩罚累积 → 双重安全限幅
        ▼
内置 RFC 6455 WebSocket 服务端（默认端口 9999，本机矢量二维码）
        │  同一可信局域网内，手机 DG-LAB App 扫码连接
        ▼
DG-LAB App ── 蓝牙 ── 郊狼 Coyote 3.0
```

---

## 快速开始

### 1. 下载与启动桌面端

1. 前往 [Releases](https://github.com/cion771/HD2-DG-LAB/releases/latest) 下载 `HD2-DG-LAB-0.9.0-cpp.exe`（Windows 10/11 x64，双击即用，无需安装任何运行环境）。
2. 首次启动默认**未武装、未开始检测、不输出**。
3. 先在 **「设备」** 页将设备类型切为 **Mock（不连接硬件）** 并保存，点击 **「启动设备服务」**，回到 **「概览」** 页点击 **「开始检测」** 与 **「重新武装」**，并在 **「事件源」** 页使用手动注入器（受伤 / 异常状态 / 倒地 / 阵亡）确认模拟输出与急停（**F12**）正常。

### 2. 安装 MDL3 游戏内桥

前置依赖：**[MDL3 3.0.0-dev.70+（含 HD2 Data Hub 0.7.5）](https://github.com/Zer0TheObserver/MDL3-preview)**（向下兼容 `dev.47+` / `0.6.0+`，但真实肢体部位检测需 `Data Hub 0.7.0+`）。请先按 MDL3 官方说明安装并确认游戏内按 `ESC` 可看到 **MDL3 设置**（如曾装过旧版 Bingus Shared Loader，请先卸载/禁用）。

以下两种安装方式**任选其一**：

- **方式 A（推荐，本地散装 Mod）**
  - 从 Release 下载 `HD2-Coyote-0.9.0-local.zip`，将解压出的 `hd2coyote/` 文件夹放入 `C:\ProgramData\MDL\Helldivers2\Mods\`（旧版 `%LOCALAPPDATA%\MDL\Helldivers2\Mods\` 同样兼容）。
  - 如果你从源码目录运行桌面端，也可直接在 **「游戏桥」** 页点击 **「一键部署 / 更新到 MDL3 Mods 目录」**。
  - 启动游戏后可在 `ESC → MDL3 设置` 中直接调整 `mode`、`source` 与 `transport`。
- **方式 B（Arsenal 导入包）**
  - 从 Release 下载 `HD2-Coyote-0.9.0.zip`，在 Arsenal 中导入、勾选并点击 **Deploy**（确保 MDL3 本身位于最高优先级 / 最后部署）。

**逐级验证建议（保持 Mock 且未武装）**：
1. 桥默认档位为 `safe`（只写日志、不读游戏、不发包）。
2. 按 `safe → net → recon → live` 顺序验证：在桌面端 **「游戏桥」** 页将档位改为 `live`、`source = auto`、`transport = auto` 并写入配置，重启游戏进入任务。
3. 在桌面端 **「概览」** 与 **「诊断」** 页确认血量、`alive/downed/dead`、异常状态与 `bridge_state.json` 实时更新后再连接真机。

### 3. 连接手机 App 与郊狼 3.0

1. 手机与电脑接入同一可信局域网，在 DG-LAB App 中通过蓝牙连接郊狼主机，先把 App 通道上限与桌面端安全上限均调至低档。
2. 在桌面端 **「设备」** 页将设备类型改为 **DG-LAB Socket** 并保存（多网卡时可在「手机可访问的电脑 IP」中手动指定局域网 IP）。
3. 点击 **「启动设备服务」**，使用 DG-LAB App 扫描界面二维码，确认状态变为 **App 已绑定**。
4. 核对 **「概览」** 页的 **启动检查向导** 各项就绪后，按顺序点击 **「开始检测」→「重新武装」**，先用极低强度短脉冲确认体感与 **F12 急停** 响应正常。

---

## 事件与安全限幅

下表为默认规则的**请求强度**（实际输出始终经过双重安全限幅，未武装时恒为 `0`）：

| 事件 | 来源 | 默认请求强度 | 默认波形 / 时长 | 通道 | 冷却 |
| --- | --- | --- | --- | --- | --- |
| **受伤 (`damage`)** | 血量下降（固定窗口合并，默认 250ms） | `16% + 每掉 10% 血 +7%` | `pinch` / 400ms | A | 400ms |
| **异常状态 (`status_effect`)** | HD2Data `buffs`（流血/燃烧/腐蚀/毒气/触电/辐射） | `20%` | `sting` / 800ms | B | 2000ms |
| **倒地 (`downed`)** | HD2Data `life == "downed"` | `35%` | `breath` / 1500ms | A+B | 3000ms |
| **肢体损伤 (`limb_injury`)** | 桥接肢体槽位（带流血 ×1.2） | `30%` | `ramp_up` / 1200ms | A+B | 1500ms |
| **阵亡 (`death`)** | HD2Data `life == "dead"` / `entity_died` | `45%` | `death` / 4000ms | A+B | 5000ms |
| **低血量 (`low_health`)** | 血量低于 35%（默认关闭） | `12%` | `heartbeat` / 1200ms | A+B | 周期 1500ms |

### 双重硬上限

```text
通道最终百分比 = min(请求百分比 × 总倍率 × 通道倍率, safety.max_pct)
设备最终强度   = min(round(App 通道上限 × 通道最终百分比 / 100), App 通道上限, safety.max_absolute)
```

- 默认 `max_pct = 30%`、`max_absolute = 40`（App 单位 `0~200`）、总倍率及 A/B 通道倍率均为 `1.0`。
- **全局热键**：**F12** 立即请求归零并解除武装；**F11** 后台暂停/恢复检测（不改变武装状态）。
- **安全关闭**：点击顶栏「关闭程序」、窗口 `×` 或 `Alt+F4` 均会先执行急停归零与断开设备再退出；如遇强杀、断网或异常，请直接在手机 App 停止输出或关闭硬件电源。

---

## 从源码构建

### 1. 构建独立 C++20 桌面端

环境要求：Windows 10/11 x64 + MinGW-w64 GCC（推荐 `winget install BrechtSanders.WinLibs.POSIX.UCRT`）或 MSVC + CMake + Ninja。

```powershell
git clone https://github.com/cion771/HD2-DG-LAB.git
cd HD2-DG-LAB
.\build-cpp.ps1
```

产物位于 `dist/HD2-DG-LAB-<VERSION>-cpp.exe`，可运行内置无界面冒烟测试验证安全不变量与 MDL3 协议解析：

```powershell
.\dist\HD2-DG-LAB-0.9.0-cpp.exe --smoke-test --data-dir build/smoke-data --bridge-dir build/smoke-bridge
```

支持的命令行参数：
- `--config <路径>`：显式指定配置文件（默认 `%LOCALAPPDATA%\hd2-DG-LAB\config.json`）
- `--data-dir <路径>`：指定日志与数据目录（默认 `%LOCALAPPDATA%\hd2-DG-LAB\`）
- `--bridge-dir <路径>`：指定游戏内桥配置/状态目录（默认 `%LOCALAPPDATA%\hd2coyote\`）
- `--smoke-test`：运行离线冒烟测试并退出

### 2. 打包 MDL3 游戏内桥

```powershell
py -3 tools/build_addon_mdl3.py --both --output dist/mdl3
py -3 -m unittest tests.test_version tests.test_bridge_file_source -v
```

产物位于 `dist/mdl3/`：`HD2-Coyote-<VERSION>.zip`（Arsenal 包）与 `HD2-Coyote-<VERSION>-local.zip`（本地 Mod 包）。

---

## 配置、网络与隐私

| 项目 | 默认路径 / 端口 | 说明 |
| --- | --- | --- |
| 桌面配置与日志 | `%LOCALAPPDATA%\hd2-DG-LAB\` | `config.json` 与轮转日志 `desktop.log`（单文件上限 2 MB） |
| 游戏内桥配置与状态 | `%LOCALAPPDATA%\hd2coyote\` | `bridge_config.lua`、`bridge_state.json`、`STATUS`、`bridge.log` |
| MDL3 本地 Mod 目录 | `C:\ProgramData\MDL\Helldivers2\Mods\hd2coyote\` | MDL3 3.0.0-dev.47+ 默认路径 |
| 游戏桥 UDP | `127.0.0.1:47777` | 仅本机回环 |
| 本地 HTTP 事件源 | `127.0.0.1:47778` (`POST /event`) | 仅本机回环（需在事件源页手动启用） |
| DG-LAB WebSocket | `0.0.0.0:9999` | 供同一可信局域网内手机扫码连接，切勿映射到公网 |

- 仅在用户主动点击「检查更新」时通过 WinHTTP 访问 GitHub Releases API，绝不自动下载或覆盖文件，无遥测、无 CDN。
- 分享截图或反馈问题前，请先遮挡连接二维码、局域网 IP 与本机用户名路径。

---

## 常见问题

| 现象 | 排查方法 |
| --- | --- |
| 游戏内没有 MDL3 设置页 | 按 [MDL3-preview](https://github.com/Zer0TheObserver/MDL3-preview) 说明确认 MDL3 处于 Arsenal 最高优先级，或运行 `MDL3Setup.exe` 修复 EAC 证书 |
| 已开始检测但一直「等待数据」 | 检查「游戏桥」档位是否为 `live`（`safe` 不发状态）；确认游戏已进入任务（飞船上 `HD2Data.player()` 为空）；查看「诊断」页 `bridge_state.json` 与 `bridge.log` |
| 手机扫码连不上 | 确认手机与电脑在同一局域网且关闭 AP 隔离；放行 TCP 9999；多网卡/VPN 环境下在「设备」页填写本机真实局域网 IP |
| 收到事件但设备无输出 | 确认已点击 **「重新武装」**、规则已启用、未命中冷却、且 App 通道上限与桌面端上限均大于 0 |
| 修改桥配置后未生效 | 写入 `bridge_config.lua` 后需重启游戏（本地散装 Mod 也可在游戏内 `ESC → MDL3 设置` 调整） |

---

## 仓库结构

| 目录 / 文件 | 说明 |
| --- | --- |
| [cpp/](cpp/) & [build-cpp.ps1](build-cpp.ps1) | 原生 C++20 独立桌面端与后端引擎源码（CMake + Dear ImGui + DX11 + RFC 6455 WS） |
| [addon/](addon/) | MDL3 游戏内桥 Lua 模块（含 `sources/hd2data.lua`、`mod.lua`、`entry.lua`） |
| [tools/](tools/) | MDL3 打包工具（`build_addon_mdl3.py`）、模拟桥（`fake_addon.py`）与验收脚本 |
| [docs/](docs/) | 详细文档：[安全须知](SAFETY.md)、[Hook 文档](docs/HOOK.md)、[事件源](docs/SOURCES.md)、[EAC 与视觉源](docs/EAC.md)、[更新与回滚](docs/UPGRADE.md) |
| [hd2coyote/](hd2coyote/) & [crates/](crates/) | 历史 Python / Rust 参考实现与回归测试基线（[tests/](tests/)） |

---

## 致谢与许可

- **[Zer0TheObserver / MDL3-preview](https://github.com/Zer0TheObserver/MDL3-preview)**：MDL3 3.0.0-dev.70 加载器与 HD2 Data Hub 0.7.5（`HD2Data` 只读接口）。本项目仅按其公开接口对接，不分发也不内嵌其二进制组件。
- **[DG-LAB 官方开源协议](https://github.com/DG-LAB-OPENSOURCE/DG-LAB-OPENSOURCE)**：郊狼 Socket 控制协议规范。
- **[Dear ImGui](https://github.com/ocornut/imgui)**、[nlohmann/json](https://github.com/nlohmann/json)、[QR-Code-generator](https://github.com/nayuki/QR-Code-generator)：C++ 桌面端界面、JSON 与二维码依赖（完整署名见 [THIRD_PARTY.md](THIRD_PARTY.md)）。
- **[YingXIAmour / DG-Lab-Punishment](https://github.com/YingXIAmour/DG-Lab-Punishment)** & **[LYQBING / DG-Lab-Game-Controller](https://github.com/LYQBING/DG-Lab-Game-Controller)**：信息层次、波形库与分层安全控制思路参考。

本项目采用 [MIT License](LICENSE)。与 Arrowhead Game Studios、Sony、DG-LAB 均无关联或官方背书。软件按现状提供，使用者须自行遵守游戏条款、当地法规与设备安全规范。
