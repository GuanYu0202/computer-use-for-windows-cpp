# computer-use-for-windows-cpp

[繁體中文](#繁體中文) | [English](#english)

> Computer Use for Antigravity IDE (Windows 10/11)
> **Author / 作者：** zero_and_zero | **Version / 版本：** v1.0.2 | **License / 授權：** MIT

<p align="center">
  <img src="./plugin_src/assets/icon.jpg" width="128" alt="computer-use-for-windows-cpp icon" />
</p>

---

<a id="繁體中文"></a>
## 繁體中文

這是一套以純 C++20 撰寫的 **Windows 10/11 原生桌面 GUI 自動化外掛與 MCP 伺服器**（專為 Antigravity 設計）。採用單一可執行檔與靜態連結（`/MT`），無需安裝 Python、Node.js 或 Visual C++ 轉散發套件即可運作，能讓 AI Agent 依自然語言目標自主觀測並操作各式原生桌面軟體——包含經典 Win32、Delphi VCL（如 **Dev-C++ 5.11**）、MFC、UWP/XAML、Qt 與 SDL 視窗。

### v1.0.2

同一視窗內已知的操作合併成一次 `run_steps`，只在定位、對話框或等待結果時停下核對。長回覆優先整段複製，省去逐段捲動與截圖。AI 應用工作流手冊 `ai_apps_workflow.md` 說明模型與思考強度核對、附件就緒檢查，以及 Codex 專案路徑確認。

純檔案與建置工作優先用 CLI。多步驟桌面測試可交給 `win-gui-operator`，只回傳摘要與最終驗證畫面。技能依情境讀取 `references/` 下的傳統視窗、XAML、畫布與錯誤復原指南。

`take_screenshot` 可加 `"draw_grid": true`，刻度只畫在輸出影像，裁切後仍採用原螢幕的 0..1000 座標。空白視窗、稀疏 UIA、游標偏移、焦點或權限問題會提供即時 `hint`。原生 PreToolUse 檢查批次與熱鍵，通過時回傳 allow，Stop 通知浮層隱藏。從原始碼可執行 `scripts/install_plugin.ps1`，加 `-DisableHooks` 停用兩個 hook。打包使用 `scripts/package_release.ps1`。

### 核心特色

- **零外部執行期依賴**：以 MSVC `/MT` 靜態連結編譯，僅相依 9 個 Windows 10/11 系統內建 DLL，可直接跨機部署或於 Windows Sandbox 乾淨環境執行。
- **16 個原生 MCP 工具（Server Key：`anti-cu`）**：
  - **觀測與定位**：`list_monitors`（支援多螢幕負座標與 Per-Monitor DPI v2）、`list_windows`、`get_foreground_window`、`take_screenshot`（支援 1:1 PNG 局部裁切）、`capture_window`（`PrintWindow` 可截取被遮擋視窗）、`inspect_ui_tree`（含獨立 COM Watchdog 防卡死）。
  - **操作與老舊 GUI 相容**：`focus_window`（自動穿透還原 Delphi `TApplication` 隱藏視窗至真正 `TMainForm`）、`move_mouse`、`click_at`、`drag_at`、`scroll_at`、`type_text`（支援繁體中文與 Emoji 代理對）、`paste_text`（僅備份還原 `CF_UNICODETEXT` 的安全剪貼簿貼上，解決 `TSynEdit` 掉字）、`press_keys`（支援 `use_scancode` 硬體掃描碼）、`wait`、`run_steps`（預先驗證＋遇錯即停的確定性批次執行引擎）。
- **透明穿透視覺回饋 Overlay**：
  - 執行操作時於目標螢幕外圍顯示 4 px 半透明青色外框（閒置 1.8 秒自動淡出），並依動作類型顯示擴散點擊波紋（左鍵青色、右鍵琥珀色、中鍵／滾輪紫色、拖曳起終點翠綠色），完全不攔截滑鼠、不搶視窗焦點。
  - 操作期間於左上角同步顯示半透明浮動提示「自動操作中 (F12 可介入取消操作)」。
  - 透過 `WDA_EXCLUDEFROMCAPTURE` 將 Overlay 排除於截圖之外（不支援的舊版 Win10 自動啟用截圖暫藏備援），避免 AI 模型誤判自身回饋框。
- **內建安全護欄**：
  - **`F12` 急停開關**：執行期間短暫按住 `F12` 即可立即中止動作、批次流程或等待並釋放按鍵。
  - **UIPI 提權偵測**：自動辨識系統管理員權限視窗並阻擋盲點。
  - **行程級白／黑名單（`exe:`）**：支援以行程名稱限制操作範圍（例如 `exe:devcpp.exe`），防止瀏覽器或 IDE 標題撞名誤觸。
  - **RAII 必釋放與危險熱鍵封鎖**：確保滑鼠與鍵盤按鍵絕不卡死，並封鎖 `Ctrl+Alt+Del` 與 `Win+L`。
  - **防 Prompt Injection 與風險閘門**：內建 `AGENTS.md` 與 `SKILL.md` 規範，刪除資料、覆寫既有檔案或發送外部訊息前會主動停下詢問使用者確認。

### 快速安裝（從 GitHub Releases 下載，免安裝編譯環境）

1. 前往本專案的 **Releases** 頁面下載 `computer-use-for-windows-cpp-1.0.2-win64.zip` 並解壓縮。
2. **完全關閉 Antigravity** 桌面版／IDE。
3. 在解壓縮後的資料夾開啟 PowerShell，執行：
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\install_plugin.ps1
   ```
   - 若要關閉視覺邊框／波紋 Overlay，可加上 `-DisableOverlay` 參數。
   - 若日後要完整移除外掛，可執行：`powershell -ExecutionPolicy Bypass -File .\install_plugin.ps1 -Uninstall`
4. 重新啟動 Antigravity，打開 **Plugins / Customizations** 確認 `computer-use-for-windows-cpp` 已啟用。

### 驗證安裝與測試

先執行內建的非破壞性自我檢測（不會移動滑鼠或輸入文字）：
```powershell
& "$env:USERPROFILE\.gemini\config\plugins\computer-use-for-windows-cpp\bin\computer-use-for-windows-cpp.exe" --self-test
```
預期輸出包含 `"ok": true`、`"version": "1.0.2"`、`"tool_count": 16` 與 `"overlay_wda_exclude_from_capture": true`。

接著在 Antigravity 開啟新對話，直接用自然語言測試（無須撰寫任何操作步驟）：
- 「打開小畫家，選紅色畫筆在畫布中央畫一個三角形和一條橫線，不要存檔，截圖讓我確認。」
- 「在 Dev-C++ 中寫一段 C++ Hello World 執行編譯後確認結果。」

原始碼、外掛與評測檔分別放在 `src/`、`plugin_src/`、`tests/`。建置與打包產物分別寫入 `build/`、`dist/`。

### 從原始碼自行編譯（Windows 10/11 x64）

環境需求：CMake 3.25+、Visual Studio 2022/2026（含「使用 C++ 的桌面開發」MSVC x64 工具組）。

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
.\build\Release\computer-use-for-windows-cpp.exe --self-test
```

建置可分發的 Release 壓縮檔、SHA-256 校驗清單與 Windows Sandbox 驗證檔：
```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\package_release.ps1
```

### 選用環境變數

| 環境變數 | 預設值 | 說明 |
| :--- | :--- | :--- |
| `COMPUTER_USE_FOR_WINDOWS_CPP_OVERLAY` | `1` | 設為 `0` 可關閉透明穿透邊框與點擊波紋回饋。 |
| `COMPUTER_USE_FOR_WINDOWS_CPP_LOG` | *(未設定)* | 指定絕對路徑以啟用附加寫入式除錯紀錄檔。 |
| `COMPUTER_USE_FOR_WINDOWS_CPP_SAVE_RAW` | `0` | 設為 `1` 可將縮放前的原始無損 PNG 截圖留存於本機。 |

---

<a id="english"></a>
## English

A zero-dependency, single-executable C++20 MCP server and native Antigravity plugin that enables AI agents to autonomously inspect and operate native Windows 10/11 desktop applications — including legacy Win32, Delphi VCL (**Dev-C++ 5.11**), MFC, UWP/XAML, Qt, and SDL windows — directly from natural-language prompts.

### v1.0.2

Phase-level macros group predictable actions in one window into a single `run_steps` call. Verify new targets, dialogs and asynchronous results at phase boundaries. Copy long replies in full. The AI app guide (`ai_apps_workflow.md`) covers model and effort checks, upload readiness and Codex project paths.

Prefer CLI for headless tasks. Delegate multi-step desktop tests to `win-gui-operator` for a short result and final evidence. The skill loads legacy, XAML, canvas and recovery playbooks from `references/` on demand.

Set `"draw_grid": true` on `take_screenshot` for image-only ticks in original 0..1000 monitor coordinates, even on crops. JIT `hint` messages cover blank captures, sparse UIA, drift, focus and elevation. Native PreToolUse checks batches and chords and returns allow on success. Stop requests overlay cleanup. Use `scripts/install_plugin.ps1` from source with optional `-DisableHooks` to omit both hooks. Package with `scripts/package_release.ps1`.

### Key Features

- **Zero External Runtime Dependencies**: Statically linked (`/MT`), relying only on 9 built-in Windows 10/11 OS DLLs. No Python, no Node.js, and no Visual C++ Redistributable required.
- **16 Native MCP Tools (Server Key: `anti-cu`)**:
  - **Observation**: `list_monitors` (multi-monitor negative coordinates & Per-Monitor DPI v2), `list_windows`, `get_foreground_window`, `take_screenshot` (with 1:1 PNG sub-region crop), `capture_window` (`PrintWindow` for occluded windows), `inspect_ui_tree` (UI Automation with isolated COM watchdog).
  - **Control & Legacy GUI Support**: `focus_window` (auto-resolves Delphi `TApplication` wrappers to `TMainForm`), `move_mouse`, `click_at`, `drag_at`, `scroll_at`, `type_text` (`KEYEVENTF_UNICODE` with Traditional Chinese & Emoji surrogate pairs), `paste_text` (safe `CF_UNICODETEXT`-only clipboard paste for self-drawn editors like `TSynEdit`), `press_keys` (optional `use_scancode`), `wait`, and `run_steps` (pre-validated fail-fast batch engine).
- **Click-Through Visual Feedback Overlay**:
  - Translucent 4 px cyan border around the active monitor (auto-hides after 1.8s idle) and color-coded click/drag ripples (`left`=cyan, `right`=amber, `middle/scroll`=violet, `drag`=emerald).
  - Displays a translucent top-left status badge ("自動操作中 (F12 可介入取消操作)") during active automation.
  - Excluded from screen capture via `WDA_EXCLUDEFROMCAPTURE` (with automatic hide-before-capture fallback on older Win10 builds) so the agent never sees its own overlay.
- **Built-in Safety Guardrails**:
  - **F12 Kill-Switch**: Hold `F12` briefly to abort any running action, batch, or wait immediately.
  - **UIPI Protection**: Detects elevated (Administrator) target windows and cleanly blocks blind input.
  - **Process-Level Policy (`exe:`)**: Supports `allowed_windows` / `blocked_windows` by executable name (e.g., `exe:devcpp.exe`) to prevent title collisions with browsers or IDEs.
  - **RAII Input Release**: Guarantees all mouse buttons and keyboard chords release on exit/error; blocks `Ctrl+Alt+Del` and `Win+L`.
  - **Prompt Injection & Risk Gates**: Built-in `AGENTS.md` + `SKILL.md` require explicit user confirmation before deleting files, overwriting existing files, or sending external messages.

### Quick Install (From GitHub Releases — No Build Tools Needed)

1. Download `computer-use-for-windows-cpp-1.0.2-win64.zip` from the **Releases** page and extract it.
2. Close **Antigravity** completely.
3. Open PowerShell in the extracted folder and run:
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\install_plugin.ps1
   ```
   - Optional: pass `-DisableOverlay` to disable the visual border/ripple overlay.
   - To uninstall later: `powershell -ExecutionPolicy Bypass -File .\install_plugin.ps1 -Uninstall`
4. Restart Antigravity, open **Plugins / Customizations**, and confirm `computer-use-for-windows-cpp` is enabled.

### Verify Installation

Run the non-destructive built-in self-test (does not move the mouse or type):
```powershell
& "$env:USERPROFILE\.gemini\config\plugins\computer-use-for-windows-cpp\bin\computer-use-for-windows-cpp.exe" --self-test
```
Expected: `"ok": true`, `"version": "1.0.2"`, `"tool_count": 16`, `"overlay_wda_exclude_from_capture": true`.

Try a zero-hint natural-language prompt in a new Antigravity chat:
- `"Open Paint, select a red brush, draw a triangle and a horizontal line in the center of the canvas without saving, and show me a screenshot."`
- `"Write a C++ Hello World program in Dev-C++, compile and run it, and verify the output."`

Source, plugin files and evaluation prompts live in `src/`, `plugin_src/` and `tests/`. Build and release artifacts go to `build/` and `dist/` respectively.

### Build From Source (Windows 10/11 x64)

Prerequisites: CMake 3.25+ and Visual Studio 2022/2026 with **Desktop development with C++** (MSVC x64).

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
.\build\Release\computer-use-for-windows-cpp.exe --self-test
```

Package a redistributable zip + SHA-256 manifest + Windows Sandbox verifier:
```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\package_release.ps1
```

### Optional Environment Variables

| Variable | Default | Description |
| :--- | :--- | :--- |
| `COMPUTER_USE_FOR_WINDOWS_CPP_OVERLAY` | `1` | Set to `0` to disable the click-through border & click ripple overlay. |
| `COMPUTER_USE_FOR_WINDOWS_CPP_LOG` | *(unset)* | Absolute path to an append-only debug log file. |
| `COMPUTER_USE_FOR_WINDOWS_CPP_SAVE_RAW` | `0` | Set to `1` to archive raw pre-scaled PNG captures locally. |

---

## Third-Party Attributions / 第三方開源元件

- [nlohmann/json](https://github.com/nlohmann/json) (MIT License), vendored as a single header in `third_party/nlohmann/json.hpp`.

## License / 授權條款

MIT License © 2026 zero_and_zero