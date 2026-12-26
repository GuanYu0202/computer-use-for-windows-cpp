# Legacy GUI & Dev-C++ 5.11 Reference

## Win32, MFC and Delphi VCL

Focus the listed HWND. A minimized Delphi TApplication may resolve to TMainForm. Require focused=true and carry resolved_hwnd through UIA and capture. For standard MFC dialogs inspect interactive controls first. For TSynEdit, click inside the verified editor and paste Unicode text. Confirm content before compiling. End each batch before switching processes.

## Dev-C++ 5.11 (Delphi VCL / `TSynEdit`) Runbook
When the user asks to write, compile, and verify a C/C++ program in Dev-C++ 5.11:

1. **Locate & Focus**:
   - Call `list_windows` and find `process_name == "devcpp.exe"`.
   - Call `focus_window(hwnd)` and capture `resolved_hwnd`.
2. **Create New Source & Paste Code**:
   - Run a batch (`allowed_windows: ["exe:devcpp.exe"]`, `capture_after: true`):
     - `press_keys(["ctrl", "n"])` -> `wait(0.4)` -> `paste_text(code)` -> `wait(0.3)`
   - Inspect the screenshot to confirm the code landed inside `TSynEdit` with no missing characters. (If the editor did not have focus, click inside the white editor canvas first, then `paste_text`.)
3. **Compile & Run (`F11`) + Handle Save As Dialog**:
   - Dev-C++ requires saving an untitled file before compiling.
   - Trigger `press_keys(["f11"], use_scancode=true)` (or `F9` compile then `F10` run), `wait(0.8)`, and capture screenshot.
   - If a **Save As** dialog appears:
     - Use a brand-new unique path inside the temp folder (e.g. `C:\Users\<User>\AppData\Local\Temp\agy_hello_01.cpp`) so you never overwrite existing user files.
     - Click the File name box (or press `Alt+N`), `press_keys(["ctrl", "a"])`, `paste_text("C:\\Temp\\agy_hello_01.cpp")` (or a valid existing temp path), then `press_keys(["enter"])`.
     - If an **"Already exists / Replace?"** prompt appears, **stop and ask the user** instead of overwriting.
4. **Verify Compilation & Output**:
   - Wait `2.0`-`3.0` seconds and capture the screen (`take_screenshot`).
   - Check two things visually:
     1. **Console output window** (`ConsolePauser.exe` / program output showing e.g. `Hello, World!` and `Process exited after ... with return value 0`).
     2. **Bottom Compile Log tab** in Dev-C++ (`Errors: 0, Warnings: 0`) if no console popped up. A clean build alone does not verify execution. Read errors via PNG crop and correct only the new test source.
   - Report the exact observed output and saved file path to the user.

## Troubleshooting Matrix
| Symptom | Likely Cause | Action |
| :--- | :--- | :--- |
| `inspect_ui_tree` returns 0 nodes | Self-drawn canvas (`TSynEdit`), Chromium/Electron view, or Delphi wrapper | Confirm `resolved_hwnd`, then use `take_screenshot(..., format="png")` crop + `paste_text` + shortcuts |
| `capture_window` returns `likely_blank: true` | GPU/DRM overlay | Call `focus_window` then `take_screenshot` on the window's `monitor_id` |
| `Window policy blocked` citing Antigravity IDE | Coordinates hit IDE window whose title mentions the target app | Re-check `list_windows` rect, bring target app to front, and use `allowed_windows: ["exe:<app>.exe"]` |
| `type_text` drops chars or triggers IME | Legacy Win32/Delphi control | Switch to `paste_text` |
| Shortcut ignored | DirectInput / legacy scan-code listener | Retry `press_keys` with `use_scancode: true` |