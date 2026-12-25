# Dittosd（Ditto 快贴增强定制版 / Ditto QuickTap Enhanced Fork）

[简体中文](#简体中文) | [English](#english)

---

<a id="简体中文"></a>
## 简体中文

基于 [Ditto](https://github.com/sabrogden/Ditto) 的轻量定制分支：在完整保留 Ditto 原生快捷键、主窗口与使用习惯的基础上，新增类似输入法候选框的 **快贴模式（原 VV 模式）**，并修复分辨率/DPI 切换导致主窗口异常放大的问题。

### ✨ 主要更新内容

1. **新增「快贴模式」（无焦点轻量候选窗）**
   - **双击呼出**：在任意输入框快速双击触发键即可在输入光标旁弹出候选窗，不抢占焦点，默认双击 `;`（分号），特别适配五笔等中文输入习惯。
   - **多触发键可切换**：支持双击 `;`（默认）、`CapsLock`、`,`（逗号）、`` ` ``（反引号）、`v`。
   - **自动清理残留字符**：选中上屏时，符号/字母键自动处理输入框残留字符（中文输入法组词中自动发 `Esc`，否则自动退格 2 次）；`CapsLock` 触发不退格且自动保持大小写原状态；按 `Esc` 或点击外部取消时不退格。
   - **高效键盘/鼠标交互**：
     - 默认每页显示 **9 行**（支持在托盘菜单自定义 **5~9 行**，最多 5 页共 45 条）；
     - 支持 `1-9`（含小键盘）、`空格`、`回车`、鼠标点击直接上屏；
     - 支持 `↑ / ↓` 选择，`- / =`、`PgUp / PgDn`、鼠标滚轮翻页，`Esc` 或继续打字自动关闭；
     - 按 **`Tab`** 或点击底部 **「搜索 (Tab)」** 按钮可自动清理残留字符并一键转入 Ditto 原生搜索主窗口；
     - 区分「文 / 图 / 件」类型徽标，剪贴板截图直接显示缩略图与尺寸，已粘贴过的记录左侧显示蓝色竖条标志（与 Ditto 主窗口一致）。
   - **智能过滤与纯文本粘贴**（均可在托盘菜单随时开关）：
     - **只显示文字和图片**（默认开启）：保留文字、剪贴板截图及纯图片文件，过滤其他文件记录；
     - **粘贴为纯文本（图片除外）**（默认开启）：文字去格式粘贴，剪贴板截图原样粘贴，普通文件粘贴文件路径；
     - **图片文件粘贴方式**（默认粘贴图片）：可自由切换「粘贴图片」或「粘贴路径」。
2. **系统托盘快捷菜单**
   - 右键点击系统托盘 Ditto 图标 → **快贴模式**，可一站式开关快贴、切换触发键、调整过滤/纯文本/图片文件粘贴方式及每页显示 **5~9 行**；
   - 托盘最外层菜单精简为仅新增 **「快贴模式 >」** 与 **「Dittosd 选项」** 两项；点开 **「Dittosd 选项」** 可在 Mica 现代圆角卡片窗口中一站式管理管理员权限重启、免 UAC 管理员开机自启、GitHub 自动更新与启动自动检查。
3. **修复分辨率 / DPI 变化与远程桌面兼容问题**
   - 在分辨率变更与跨屏 DPI 切换时主动刷新目标显示器实时 DPI（Per-Monitor DPI）并自动重建快贴字体，避免二次放大或沿用旧缩放倍率；
   - 增加当前显示器工作区安全尺寸上限钳位，切换任何分辨率都不会再撑爆屏幕；
   - 兼容 RustDesk / mstsc / ToDesk / AnyDesk 等远程桌面客户端：退格清理补齐硬件扫描码 `wScan` 与按键节拍缓冲（解决远程连接残留两个 `;` 未删问题），远程窗口及伪左上角光标自动跟随鼠标指针弹出。
4. **直接下载发布版（最新 `v3.25.14`）**
   - **便携版 ZIP（推荐免安装）**：[DittosdPortable_3_25_14_0.zip](https://github.com/yefire8411/Dittosd/releases/download/v3.25.14/DittosdPortable_3_25_14_0.zip)
   - **64 位安装包**：[DittoSetup_3_25_14_0.exe](https://github.com/yefire8411/Dittosd/releases/download/v3.25.14/DittoSetup_3_25_14_0.exe)
   - **独立主程序（直接覆盖）**：[Ditto.exe](https://github.com/yefire8411/Dittosd/releases/download/v3.25.14/Ditto.exe)
   - 查看全部版本：[GitHub Releases](https://github.com/yefire8411/Dittosd/releases/latest)

---

<a id="english"></a>
## English

A lightweight custom fork of [Ditto](https://github.com/sabrogden/Ditto) that keeps Ditto's native hotkeys, main window, and workflow intact, while adding an IME-style non-activating **QuickTap Mode (VV-style popup)** and fixing oversized window scaling on resolution/DPI changes.

### ✨ What's New

1. **QuickTap Mode (Non-Activating Lightweight Popup)**
   - **Double-Tap to Open**: Quickly double-tap the trigger key in any text field to pop up a non-activating candidate list right next to the caret (defaults to double-tapping `;`, ideal for Wubi and other IME workflows).
   - **Configurable Trigger Keys**: Switch between double-tap `;` (default), `CapsLock`, `,`, `` ` ``, or `v`.
   - **Smart Residual Cleanup**: When pasting, symbol/letter trigger keys automatically clear residual characters (sends `Esc` if an IME composition is active, otherwise 2× `Backspace`). `CapsLock` never sends `Backspace`/`Esc` and preserves the original Caps Lock state. Canceling with `Esc` or clicking outside never sends `Backspace`.
   - **Fast Keyboard & Mouse Navigation**:
     - Shows **9 rows per page** by default (configurable **5–9 rows**, up to 5 pages / 45 items);
     - Paste directly with `1–9` (including Numpad), `Space`, `Enter`, or mouse click;
     - Navigate with `↑ / ↓`, turn pages with `- / =`, `PgUp / PgDn`, or mouse wheel; dismiss with `Esc` or by continuing to type;
     - Press **`Tab`** or click **搜索 (Tab)** in the footer to clear residual characters and jump straight into Ditto's native search window;
     - Visual type badges (Text / Image / File) with inline thumbnails and dimensions for clipboard images, plus a left blue vertical bar for previously pasted items (matching Ditto's main window).
   - **Filtering & Plain-Text Pasting** (all toggleable from the tray menu):
     - **Text & Images Only** (on by default): Keeps text, clipboard images, and image files while filtering out other file entries;
     - **Paste as Plain Text (except images)** (on by default): Strips rich formatting for text, keeps clipboard images intact, and pastes file paths for regular files;
     - **Image File Paste Mode** (default: paste image): Choose between pasting image files as images or as file paths.
2. **System Tray Menus**
   - Right-click the Ditto tray icon → **快贴模式 (QuickTap Mode)** to toggle QuickTap, change the trigger key, configure filtering/plain-text/image-file behavior, and choose **5–9 rows per page**;
   - Top-level tray menu stays minimal with only **QuickTap Mode** and **Dittosd Options**; opening **Dittosd Options** provides a modern Mica-style card window for admin restart, elevated auto-start (no UAC), GitHub auto-updater, and startup update check.
3. **Resolution/DPI Window Size Fix & Remote Desktop Compatibility**
   - Refreshes the target monitor's real-time Per-Monitor DPI and rebuilds QuickTap fonts on resolution/DPI changes, clamping both the main window and QuickTap popup safely to the monitor work area.
   - Full remote desktop compatibility (RustDesk, mstsc, ToDesk, AnyDesk, etc.): includes hardware scan codes (`wScan`) with proper key timing to reliably clear residual `;` characters, and automatically falls back to cursor position when remote/self-drawn windows report bogus top-left carets.
4. **Direct Release Downloads (Latest `v3.25.14`)**
   - **Portable ZIP (Recommended, no install)**: [DittosdPortable_3_25_14_0.zip](https://github.com/yefire8411/Dittosd/releases/download/v3.25.14/DittosdPortable_3_25_14_0.zip)
   - **64-bit Installer**: [DittoSetup_3_25_14_0.exe](https://github.com/yefire8411/Dittosd/releases/download/v3.25.14/DittoSetup_3_25_14_0.exe)
   - **Standalone Executable (Drop-in replacement)**: [Ditto.exe](https://github.com/yefire8411/Dittosd/releases/download/v3.25.14/Ditto.exe)
   - All releases: [GitHub Releases](https://github.com/yefire8411/Dittosd/releases/latest)

---

# [Ditto - Clipboard Manager](https://github.com/sabrogden/Ditto/releases/download/3.25.113.0/DittoSetup_3_25_113_0.exe)

![GitHub Downloads (all assets, latest release)](https://img.shields.io/github/downloads/sabrogden/Ditto/latest/total) ![GitHub commits since latest release](https://img.shields.io/github/commits-since/sabrogden/Ditto/latest) ![GitHub contributors](https://img.shields.io/github/contributors/sabrogden/Ditto)



[Help/Wiki](https://github.com/sabrogden/Ditto/wiki)&nbsp; &nbsp; &nbsp; &nbsp; &nbsp;&nbsp; &nbsp; &nbsp; &nbsp; &nbsp;[Forums](https://github.com/sabrogden/Ditto/issues)&nbsp; &nbsp; &nbsp; &nbsp; &nbsp;&nbsp; &nbsp; &nbsp; &nbsp; &nbsp;[Donate](https://www.paypal.com/donate/?item_name=Donation+to+Ditto&cmd=_donations&business=sabrogden%40gmail.com&Z3JncnB0=)&nbsp; &nbsp; &nbsp; &nbsp; &nbsp;&nbsp; &nbsp; &nbsp; &nbsp; &nbsp;[Beta](https://ditto-cp.sourceforge.io/beta/)&nbsp; &nbsp; &nbsp; &nbsp; &nbsp;&nbsp; &nbsp; &nbsp; &nbsp; &nbsp;[Source](https://github.com/sabrogden/Ditto)&nbsp; &nbsp; &nbsp; &nbsp; &nbsp;&nbsp; &nbsp; &nbsp; &nbsp; &nbsp;[History](https://github.com/sabrogden/Ditto/releases)

Ditto is an extension to the standard windows clipboard. It saves each item placed on the clipboard allowing you access to any of those items at a later time. Ditto allows you to save any type of information that can be put on the clipboard, text, images, html, custom formats.


1. [Installer](https://github.com/sabrogden/Ditto/releases/download/3.25.113.0/DittoSetup_3_25_113_0.exe)
2. [Portable](https://github.com/sabrogden/Ditto/releases/download/3.25.113.0/DittoPortable_3_25_113_0.zip)
3. [Chocolatey](https://chocolatey.org/packages/ditto/3.23.124.0) choco install ditto
4. [Chocolatey Portable](https://chocolatey.org/packages/ditto.portable/3.23.124.0) choco install ditto.portable
5. [Winget](https://winget.run/pkg/Ditto/Ditto) winget install -e --id Ditto.Ditto
6. [Windows Store App](https://www.microsoft.com/en-us/store/p/ditto-cp/9nblggh3zbjq)  


## Basic Usage

1. Run Ditto
2. Copy things to the clipboard, e.g. using Ctrl-C with text selected in a text editor.
3. Open Ditto by clicking its icon in the system tray or by pressing its Hot Key which defaults to Ctrl + ` – i.e. hold down Ctrl and press the back-quote (tilde ~) key.
4. Double click or press enter on the item to paste it to the previous window.

## Local First
- No login
- No cloud
- No telemetry

## Windows Code-Signing Policy
Free code signing on Windows binaries provided by SignPath.io, certificate by SignPath Foundation.
<br>
<br>

<img src="ditto.gif">

