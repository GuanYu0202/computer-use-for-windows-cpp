# Calculator, Settings and dense XAML controls

1. Focus the app and inspect the visible mode. Run `inspect_ui_tree(interactive_only=true)` on its resolved HWND first.
2. Match the visible, enabled control by name and context. Use its exact `monitor_id` and `center_norm`. Re-query after switching Calculator modes or changing Settings pages.
3. If names collide or coordinates are absent, use `take_screenshot` with a PNG crop and `draw_grid: true`. Keep the crop within the output limits for 1:1 pixels. Read the ticks in monitor coordinates.
4. Click once. Verify the expression and display, or the visible Settings page. Stop before changing system settings without approval.
