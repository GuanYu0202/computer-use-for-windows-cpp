# Paint, SDL2/SDL3, Qt and Electron

- Focus and confirm the process and monitor. If `capture_window` reports `likely_blank: true`, use `take_screenshot` on the visible window. If still blank, stop and report the limitation.
- For sparse UIA, crop to the canvas in PNG with `draw_grid: true`. Exclude menus, scrollbars and resize handles. Confirm tool and color before drawing.
- Plan short `drag_at` segments. Start each at the previous endpoint. Each segment releases the button. Verify the first stroke and each turn before continuing. Stop on drift or focus loss.
- If a virtual key was ignored, recheck focus and state before trying `press_keys` with `use_scancode: true` once. Never replay an ambiguous action. Leave drawings unsaved unless requested.
