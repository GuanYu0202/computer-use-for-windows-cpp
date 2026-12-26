# Recovery state machine

After every action inspect the result. Apply the first matching branch.

1. F12 or UIPI blocked → halt, report cancellation or elevation mismatch to the user. No retry or elevation.
2. Unexpected modal → suspend batch, inspect dialog owner, title and buttons. Stop for confirmation on destructive, external or privileged actions. Never dismiss blindly.
3. Wrong foreground or policy block → list windows, check process and monitor, focus and verify resolved HWND. Keep policy intact. If focus fails, request manual activation.
4. Miss or drift → inspect for side effects first. If safe, take a PNG crop with `draw_grid: true`, setting max_width/max_height at least as large as the crop (up to 3840 each) for 1:1. Recompute the full-monitor point and try one action.
5. Verify visually → resume only on the expected state. After two misses switch to UIA or a shortcut. After three failures halt and report evidence.
