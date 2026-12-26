#pragma once

#include <windows.h>

#pragma warning(push, 0)
#include <objbase.h>
#include <oleauto.h>
#include <uiautomation.h>
#pragma warning(pop)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "safety.hpp"
#include "utf_util.hpp"
#include "win_dpi_monitor.hpp"
#include "win_window.hpp"

namespace win_cua {

using json = nlohmann::json;

template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    explicit ComPtr(T* ptr) : p_(ptr) {}
    ~ComPtr() { reset(); }

    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    ComPtr(ComPtr&& other) noexcept : p_(other.p_) { other.p_ = nullptr; }
    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            reset();
            p_ = other.p_;
            other.p_ = nullptr;
        }
        return *this;
    }

    void reset() {
        if (p_ != nullptr) {
            p_->Release();
            p_ = nullptr;
        }
    }

    T** put() {
        reset();
        return &p_;
    }

    T* get() const { return p_; }
    T* operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }

private:
    T* p_ = nullptr;
};

class BstrGuard {
public:
    BstrGuard() = default;
    ~BstrGuard() { reset(); }

    void reset() {
        if (b_ != nullptr) {
            SysFreeString(b_);
            b_ = nullptr;
        }
    }

    BSTR* put() {
        reset();
        return &b_;
    }

    std::string to_utf8() const {
        if (b_ == nullptr) {
            return {};
        }
        return wide_to_utf8({b_, static_cast<std::size_t>(SysStringLen(b_))});
    }

    BstrGuard(const BstrGuard&) = delete;
    BstrGuard& operator=(const BstrGuard&) = delete;

private:
    BSTR b_ = nullptr;
};

class CoMtaGuard {
public:
    CoMtaGuard() {
        hr_ = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        should_uninit_ = SUCCEEDED(hr_);
    }
    ~CoMtaGuard() {
        if (should_uninit_) {
            CoUninitialize();
        }
    }
    bool ok() const { return SUCCEEDED(hr_) || hr_ == RPC_E_CHANGED_MODE; }
    HRESULT hr() const { return hr_; }

    CoMtaGuard(const CoMtaGuard&) = delete;
    CoMtaGuard& operator=(const CoMtaGuard&) = delete;

private:
    HRESULT hr_ = E_FAIL;
    bool should_uninit_ = false;
};

inline std::atomic<int>& active_uia_workers() {
    static std::atomic<int> counter{0};
    return counter;
}

inline const char* control_type_name(CONTROLTYPEID ct) {
    switch (ct) {
        case UIA_ButtonControlTypeId: return "Button";
        case UIA_CalendarControlTypeId: return "Calendar";
        case UIA_CheckBoxControlTypeId: return "CheckBox";
        case UIA_ComboBoxControlTypeId: return "ComboBox";
        case UIA_EditControlTypeId: return "Edit";
        case UIA_HyperlinkControlTypeId: return "Hyperlink";
        case UIA_ImageControlTypeId: return "Image";
        case UIA_ListItemControlTypeId: return "ListItem";
        case UIA_ListControlTypeId: return "List";
        case UIA_MenuControlTypeId: return "Menu";
        case UIA_MenuBarControlTypeId: return "MenuBar";
        case UIA_MenuItemControlTypeId: return "MenuItem";
        case UIA_ProgressBarControlTypeId: return "ProgressBar";
        case UIA_RadioButtonControlTypeId: return "RadioButton";
        case UIA_ScrollBarControlTypeId: return "ScrollBar";
        case UIA_SliderControlTypeId: return "Slider";
        case UIA_SpinnerControlTypeId: return "Spinner";
        case UIA_StatusBarControlTypeId: return "StatusBar";
        case UIA_TabControlTypeId: return "Tab";
        case UIA_TabItemControlTypeId: return "TabItem";
        case UIA_TextControlTypeId: return "Text";
        case UIA_ToolBarControlTypeId: return "ToolBar";
        case UIA_ToolTipControlTypeId: return "ToolTip";
        case UIA_TreeControlTypeId: return "Tree";
        case UIA_TreeItemControlTypeId: return "TreeItem";
        case UIA_CustomControlTypeId: return "Custom";
        case UIA_GroupControlTypeId: return "Group";
        case UIA_ThumbControlTypeId: return "Thumb";
        case UIA_DataGridControlTypeId: return "DataGrid";
        case UIA_DataItemControlTypeId: return "DataItem";
        case UIA_DocumentControlTypeId: return "Document";
        case UIA_SplitButtonControlTypeId: return "SplitButton";
        case UIA_WindowControlTypeId: return "Window";
        case UIA_PaneControlTypeId: return "Pane";
        case UIA_HeaderControlTypeId: return "Header";
        case UIA_HeaderItemControlTypeId: return "HeaderItem";
        case UIA_TableControlTypeId: return "Table";
        case UIA_TitleBarControlTypeId: return "TitleBar";
        case UIA_SeparatorControlTypeId: return "Separator";
        default: return "Other";
    }
}

inline bool is_interactive_control_type(CONTROLTYPEID ct) {
    switch (ct) {
        case UIA_ButtonControlTypeId:
        case UIA_CheckBoxControlTypeId:
        case UIA_ComboBoxControlTypeId:
        case UIA_EditControlTypeId:
        case UIA_HyperlinkControlTypeId:
        case UIA_ListItemControlTypeId:
        case UIA_MenuItemControlTypeId:
        case UIA_RadioButtonControlTypeId:
        case UIA_SliderControlTypeId:
        case UIA_SpinnerControlTypeId:
        case UIA_TabItemControlTypeId:
        case UIA_TreeItemControlTypeId:
        case UIA_DocumentControlTypeId:
        case UIA_SplitButtonControlTypeId:
        case UIA_DataItemControlTypeId:
        case UIA_HeaderItemControlTypeId:
            return true;
        default:
            return false;
    }
}

struct UiaInspectRequest {
    std::uint64_t hwnd = 0;  // 0 = active foreground window
    int max_depth = 5;
    int max_nodes = 80;
    int timeout_ms = 1500;
    bool interactive_only = false;
    bool include_offscreen = false;
    std::string name_contains;
};

inline void add_uia_hint(json& out) {
    if (out.at("returned_count") <= 6) {
        out["hint"] = "Possible custom/GPU canvas. Use take_screenshot with PNG crop and draw_grid:true, then paste_text for editors.";
    }
}

inline std::optional<json> inspect_ui_tree_watchdog(
    const UiaInspectRequest& req,
    const MonitorSnapshot& snap,
    std::string& error_out
) {
    if (!safety::check_abort(error_out)) {
        return std::nullopt;
    }
    if (req.max_depth < 1 || req.max_depth > 10) {
        error_out = "max_depth must be in 1..10.";
        return std::nullopt;
    }
    if (req.max_nodes < 1 || req.max_nodes > 200) {
        error_out = "max_nodes must be in 1..200.";
        return std::nullopt;
    }
    if (req.timeout_ms < 200 || req.timeout_ms > 5000) {
        error_out = "timeout_ms must be in 200..5000.";
        return std::nullopt;
    }

    HWND target = (req.hwnd == 0)
        ? GetForegroundWindow()
        : reinterpret_cast<HWND>(static_cast<std::uintptr_t>(req.hwnd));
    if (target == nullptr || !IsWindow(target)) {
        error_out = (req.hwnd == 0)
            ? "No active foreground window available to inspect."
            : ("Window hwnd=" + std::to_string(req.hwnd) + " does not exist.");
        return std::nullopt;
    }
    const std::uint64_t original_hwnd = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(target));
    {
        DWORD pid = 0;
        GetWindowThreadProcessId(target, &pid);
        RECT rc_chk{};
        const bool zero_rect = !GetWindowRect(target, &rc_chk) ||
                               (rc_chk.right - rc_chk.left <= 0) ||
                               (rc_chk.bottom - rc_chk.top <= 0);
        if (is_delphi_wrapper_class(get_window_class_utf8(target)) || (!IsIconic(target) && zero_rect)) {
            HWND real_h = resolve_real_window_for_pid(pid, target);
            if (real_h != nullptr && real_h != target) {
                target = real_h;
            }
        }
    }
    if (IsIconic(target)) {
        error_out = "Target window is minimized; call focus_window before inspect_ui_tree.";
        return std::nullopt;
    }

    constexpr int kMaxPendingWorkers = 3;
    if (active_uia_workers().load() >= kMaxPendingWorkers) {
        error_out = "UIA watchdog busy: too many previously timed-out UIA calls are still pending. Fall back to take_screenshot/capture_window.";
        return std::nullopt;
    }

    const std::string fallback_monitor_id = find_monitor_id_for_hwnd(snap, target);
    const auto win_info = query_window_info(target, snap, false);

    struct UiaJob {
        HWND target = nullptr;
        UiaInspectRequest req;
        MonitorSnapshot snap;
        std::string fallback_monitor_id;
        ULONGLONG start_ms = 0;
        ULONGLONG deadline_ms = 0;

        std::atomic<bool> cancelled{false};
        std::mutex mtx;
        std::condition_variable cv;
        bool done = false;
        bool ok = false;
        json payload;
        std::string error;
    };

    auto job = std::make_shared<UiaJob>();
    job->target = target;
    job->req = req;
    job->snap = snap;
    job->fallback_monitor_id = fallback_monitor_id;
    job->start_ms = GetTickCount64();
    job->deadline_ms = job->start_ms + static_cast<ULONGLONG>(req.timeout_ms);

    active_uia_workers().fetch_add(1);

    std::thread([job]() {
        struct ActiveGuard {
            ~ActiveGuard() { active_uia_workers().fetch_sub(1); }
        } active_guard;

        std::string local_err;
        json nodes = json::array();
        std::size_t visited = 0;
        bool truncated = false;
        bool ok = false;

        do {
            CoMtaGuard com;
            if (!com.ok()) {
                local_err = "CoInitializeEx(COINIT_MULTITHREADED) failed (hr=" + std::to_string(com.hr()) + ").";
                break;
            }

            ComPtr<IUIAutomation> uia;
            HRESULT hr = CoCreateInstance(
                CLSID_CUIAutomation,
                nullptr,
                CLSCTX_INPROC_SERVER,
                IID_IUIAutomation,
                reinterpret_cast<void**>(uia.put())
            );
            if (FAILED(hr) || !uia) {
                local_err = "CoCreateInstance(CUIAutomation) failed (hr=" + std::to_string(hr) + ").";
                break;
            }

            ComPtr<IUIAutomationElement> root;
            hr = uia->ElementFromHandle(job->target, root.put());
            if (FAILED(hr) || !root) {
                local_err = "IUIAutomation::ElementFromHandle failed (hr=" + std::to_string(hr) + ").";
                break;
            }

            ComPtr<IUIAutomationTreeWalker> walker;
            hr = uia->get_ControlViewWalker(walker.put());
            if (FAILED(hr) || !walker) {
                local_err = "IUIAutomation::get_ControlViewWalker failed (hr=" + std::to_string(hr) + ").";
                break;
            }

            struct QueueEntry {
                ComPtr<IUIAutomationElement> el;
                int depth = 0;
            };

            std::deque<QueueEntry> q;
            q.push_back({std::move(root), 0});

            const std::size_t max_nodes = static_cast<std::size_t>(job->req.max_nodes);
            const std::size_t max_visited = std::max<std::size_t>(max_nodes * 5, 300);
            constexpr std::size_t kMaxChildrenPerNode = 100;

            while (!q.empty()) {
                if (job->cancelled.load() || GetTickCount64() >= job->deadline_ms) {
                    truncated = true;
                    break;
                }
                if (nodes.size() >= max_nodes || visited >= max_visited) {
                    truncated = true;
                    break;
                }

                QueueEntry cur = std::move(q.front());
                q.pop_front();
                ++visited;

                CONTROLTYPEID ct = 0;
                cur.el->get_CurrentControlType(&ct);
                BOOL enabled = TRUE;
                cur.el->get_CurrentIsEnabled(&enabled);
                BOOL offscreen = FALSE;
                cur.el->get_CurrentIsOffscreen(&offscreen);
                RECT rc{};
                const bool has_rect = SUCCEEDED(cur.el->get_CurrentBoundingRectangle(&rc));
                const int w = has_rect ? (rc.right - rc.left) : 0;
                const int h = has_rect ? (rc.bottom - rc.top) : 0;

                BstrGuard name_bstr;
                cur.el->get_CurrentName(name_bstr.put());
                const std::string name = truncate_utf8(trim_ascii(name_bstr.to_utf8()), 120);

                BstrGuard aid_bstr;
                cur.el->get_CurrentAutomationId(aid_bstr.put());
                const std::string auto_id = truncate_utf8(trim_ascii(aid_bstr.to_utf8()), 80);

                BstrGuard cls_bstr;
                cur.el->get_CurrentClassName(cls_bstr.put());
                const std::string cls_name = truncate_utf8(trim_ascii(cls_bstr.to_utf8()), 80);

                bool keep = true;
                if (!job->req.include_offscreen && offscreen != FALSE) {
                    keep = false;
                }
                if (keep && cur.depth > 0 && (w <= 0 || h <= 0)) {
                    keep = false;
                }
                if (keep && job->req.interactive_only && !is_interactive_control_type(ct)) {
                    keep = false;
                }
                if (keep && !trim_ascii(job->req.name_contains).empty()) {
                    const bool match_name = safety::contains_icase_utf8(name, job->req.name_contains);
                    const bool match_aid = safety::contains_icase_utf8(auto_id, job->req.name_contains);
                    if (!match_name && !match_aid) {
                        keep = false;
                    }
                }
                if (keep && cur.depth > 0 && name.empty() && auto_id.empty() && !is_interactive_control_type(ct)) {
                    keep = false;
                }

                if (keep) {
                    json node = {
                        {"depth", cur.depth},
                        {"control_type", control_type_name(ct)},
                        {"name", name},
                        {"enabled", enabled != FALSE},
                        {"offscreen", offscreen != FALSE},
                    };
                    if (!auto_id.empty()) node["automation_id"] = auto_id;
                    if (!cls_name.empty()) node["class_name"] = cls_name;

                    if (w > 0 && h > 0) {
                        const int cx = rc.left + w / 2;
                        const int cy = rc.top + h / 2;
                        node["rect_px"] = {
                            {"left", static_cast<int>(rc.left)},
                            {"top", static_cast<int>(rc.top)},
                            {"width", w},
                            {"height", h},
                        };

                        const MonitorInfo* owner_mon = nullptr;
                        for (const auto& m : job->snap.monitors) {
                            if (m.rect_px.contains(cx, cy)) {
                                owner_mon = &m;
                                break;
                            }
                        }
                        if (owner_mon == nullptr) {
                            for (const auto& m : job->snap.monitors) {
                                if (m.id == job->fallback_monitor_id) {
                                    owner_mon = &m;
                                    break;
                                }
                            }
                        }
                        if (owner_mon != nullptr && owner_mon->rect_px.contains(cx, cy)) {
                            node["monitor_id"] = owner_mon->id;
                            node["center_norm"] = {
                                {"x", pixel_to_norm(cx, owner_mon->rect_px.left, owner_mon->rect_px.width())},
                                {"y", pixel_to_norm(cy, owner_mon->rect_px.top, owner_mon->rect_px.height())},
                            };
                        }
                    }

                    nodes.push_back(std::move(node));
                }

                if (cur.depth < job->req.max_depth && nodes.size() < max_nodes && visited + q.size() < max_visited) {
                    ComPtr<IUIAutomationElement> child;
                    if (SUCCEEDED(walker->GetFirstChildElement(cur.el.get(), child.put())) && child) {
                        std::size_t child_count = 0;
                        while (child && child_count < kMaxChildrenPerNode) {
                            if (job->cancelled.load() || GetTickCount64() >= job->deadline_ms) {
                                truncated = true;
                                break;
                            }
                            ComPtr<IUIAutomationElement> next;
                            walker->GetNextSiblingElement(child.get(), next.put());
                            q.push_back({std::move(child), cur.depth + 1});
                            child = std::move(next);
                            ++child_count;
                        }
                        if (child) {
                            truncated = true;
                        }
                    }
                }
            }

            ok = true;
        } while (false);

        const ULONGLONG elapsed = GetTickCount64() - job->start_ms;
        {
            std::lock_guard<std::mutex> lk(job->mtx);
            job->ok = ok;
            job->error = std::move(local_err);
            job->payload = {
                {"elapsed_ms", static_cast<std::uint64_t>(elapsed)},
                {"visited_count", visited},
                {"returned_count", nodes.size()},
                {"truncated", truncated},
                {"nodes", std::move(nodes)},
            };
            job->done = true;
        }
        job->cv.notify_one();
    }).detach();

    {
        std::unique_lock<std::mutex> lk(job->mtx);
        while (!job->done) {
            if (safety::is_f12_held()) {
                job->cancelled.store(true);
                error_out = "Aborted: F12 kill-switch key is currently held down.";
                return std::nullopt;
            }
            const ULONGLONG now = GetTickCount64();
            if (now >= job->deadline_ms) {
                job->cancelled.store(true);
                error_out = "UIA inspect_ui_tree timed out after " + std::to_string(req.timeout_ms) +
                            "ms (target window may be unresponsive or COM-blocked). Fall back to take_screenshot/capture_window.";
                return std::nullopt;
            }
            const ULONGLONG wait_ms = std::min<ULONGLONG>(50ULL, job->deadline_ms - now);
            job->cv.wait_for(lk, std::chrono::milliseconds(wait_ms), [&] { return job->done; });
        }

        if (!job->ok) {
            error_out = job->error.empty() ? "UIA inspection failed." : job->error;
            return std::nullopt;
        }

        json out = std::move(job->payload);
        out["hwnd"] = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(target));
        const std::uint64_t resolved_hwnd = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(target));
        if (resolved_hwnd != original_hwnd) {
            out["redirected_from_hwnd"] = original_hwnd;
        }
        out["title"] = win_info.has_value() ? (*win_info)["title"] : json(nullptr);
        out["process_name"] = win_info.has_value() ? (*win_info)["process_name"] : json(nullptr);
        out["monitor_id"] = fallback_monitor_id;
        out["note"] = "Use node.monitor_id + node.center_norm directly with click_at/run_steps.";
        add_uia_hint(out);
        return out;
    }
}

}  // namespace win_cua