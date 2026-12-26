#include "settings_window.h"

#include "dpi_helper.h"
#include "window_layout.h"

#include <windowsx.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdlib>

#include "edit_focus_helper.h"
#include "logger.h"
#include "ui_controls.h"
#include "utils/string_util.h"

using namespace DuiLib;
using namespace launcher::constants::layout;

namespace {
std::wstring SizeRange(int low, int high) {
    return std::to_wstring(low) + L"–" + std::to_wstring(high);
}


// Switch axes without rebuilding controls: keep draft edits, focus and page
// selection intact when PlaceDialog clips the popup on a smaller monitor.
class SettingsNav final : public CContainerUI {
public:
    void SetPos(CDuiRect rc, bool invalidate = true) override {
        if (GetFixedWidth()) SetPosVerticalLayout(rc, invalidate);
        else SetPosHorizontalLayout(rc, invalidate);
    }
};

class SettingsTab final : public appui::ButtonUI {
    void PaintStatusImage(UIRender* render) override {
        ButtonUI::PaintStatusImage(render);
        if (!IsActive()) return;
        auto marker = m_rcItem;
        const int stroke = m_pManager->GetDPIObj()->ScaleInt(2);
        if (GetParent()->GetFixedWidth()) marker.right = marker.left + stroke;
        else marker.top = marker.bottom - stroke;
        render->DrawColor(marker, CDuiSize(0, 0), GetTextColor());
    }
};

class SettingsBody final : public CContainerUI {
public:
    explicit SettingsBody(SettingsNav* nav) : nav_(nav) { Add(nav); }

    void SetPos(CDuiRect rc, bool invalidate = true) override {
        const bool side = appui::UseSettingsSidebar(rc.GetWidth(), rc.GetHeight(), m_pManager->GetDPIObj()->GetDPI());
        if (side != (nav_->GetFixedWidth() != 0)) {
            nav_->SetFixedWidth(side ? 112 : 0);
            nav_->SetFixedHeight(side ? 0 : 34);
            for (int i = 0; i < nav_->GetCount(); ++i)
                nav_->GetItemAt(i)->SetFixedHeight(side ? 40 : 0);
        }
        if (side) SetPosHorizontalLayout(rc, invalidate);
        else SetPosVerticalLayout(rc, invalidate);
    }

private:
    SettingsNav* nav_;
};

std::string TrimCopy(const std::string& value) {
    auto out = value;
    out.erase(out.begin(), std::find_if(out.begin(), out.end(), [](unsigned char ch) { return !std::isspace(ch); }));
    while (!out.empty() && std::isspace(static_cast<unsigned char>(out.back()))) {
        out.pop_back();
    }
    return out;
}

CEditUI* MakeInput(LPCTSTR name) {
    auto* input = new CEditUI();
    input->SetName(name);
    input->SetFixedHeight(26);
    input->SetAttribute(_T("bordercolor"), _T("0xFFD2D2D2"));
    input->SetAttribute(_T("bordersize"), _T("1"));
    input->SetAttribute(_T("bkcolor"), _T("0xFFFFFFFF"));
    input->SetAttribute(_T("textpadding"), _T("6,2,6,2"));
    return input;
}

CLabelUI* MakeFieldLabel(LPCTSTR text, int width) {
    auto* label = new CLabelUI();
    label->SetText(text);
    label->SetFixedWidth(width);
    label->SetTextColor(0xFF1A1A1A);
    label->SetTextStyle(DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    return label;
}

CLabelUI* MakeHint(LPCTSTR text) {
    auto* hint = new CLabelUI();
    hint->SetText(text);
    hint->SetFixedHeight(21);
    hint->SetTextColor(0xFF586575);
    hint->SetFont(1);
    hint->SetTextStyle(DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
    return hint;
}

int ParseIntText(const CDuiString& text, bool* ok) {
    const std::string narrow = TrimCopy(launcher::util::WideToUtf8(text.GetData()));
    if (narrow.empty()) {
        *ok = false;
        return 0;
    }
    char* end = nullptr;
    errno = 0;
    const long value = std::strtol(narrow.c_str(), &end, 10);
    *ok = (end != nullptr && *end == '\0' && errno != ERANGE && value >= INT_MIN && value <= INT_MAX);
    return *ok ? static_cast<int>(value) : 0;
}

// 数值输入实时校验：越界/非整数时边框变红，恢复灰框表示有效。
// 只做视觉反馈不改写文本（改写会打断输入），钳制在 Confirm 统一执行。
void ValidateRangeInput(CEditUI* input, int min_value, int max_value) {
    if (input == nullptr) {
        return;
    }
    bool ok = false;
    const int value = ParseIntText(input->GetText(), &ok);
    const bool valid = ok && value >= min_value && value <= max_value;
    input->SetAttribute(_T("bordercolor"), valid ? _T("0xFFD2D2D2") : _T("0xFFD5303A"));
    input->NeedUpdate();
}

// —— 热键捕获 ——

bool IsModifierKey(WPARAM vk) {
    return vk == VK_CONTROL || vk == VK_MENU || vk == VK_SHIFT || vk == VK_LWIN || vk == VK_RWIN;
}

UINT CollectModifiers() {
    UINT mods = 0;
    if ((::GetKeyState(VK_CONTROL) & 0x8000) != 0) mods |= MOD_CONTROL;
    if ((::GetKeyState(VK_MENU) & 0x8000) != 0) mods |= MOD_ALT;
    if ((::GetKeyState(VK_SHIFT) & 0x8000) != 0) mods |= MOD_SHIFT;
    if (((::GetKeyState(VK_LWIN) & 0x8000) != 0) || ((::GetKeyState(VK_RWIN) & 0x8000) != 0)) mods |= MOD_WIN;
    return mods;
}

std::wstring ModifierPrefix(UINT mods) {
    std::wstring out;
    if (mods & MOD_CONTROL) out += L"Ctrl+";
    if (mods & MOD_SHIFT) out += L"Shift+";
    if (mods & MOD_ALT) out += L"Alt+";
    if (mods & MOD_WIN) out += L"Win+";
    return out;
}

// 与 AppWindow::ParseHotkeyString 的词表保持一致（Ctrl/Alt/Shift/Win + 主键）。
std::wstring VirtualKeyName(WPARAM vk) {
    wchar_t buf[8] = {};
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        return std::wstring(1, static_cast<wchar_t>(vk));
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        swprintf_s(buf, L"F%d", static_cast<int>(vk - VK_F1 + 1));
        return buf;
    }
    switch (vk) {
    case VK_SPACE: return L"Space";
    case VK_TAB: return L"Tab";
    case VK_ESCAPE: return L"Esc";
    case VK_RETURN: return L"Enter";
    case VK_BACK: return L"Back";
    case VK_PRIOR: return L"PgUp";
    case VK_NEXT: return L"PgDn";
    case VK_HOME: return L"Home";
    case VK_END: return L"End";
    case VK_INSERT: return L"Ins";
    case VK_DELETE: return L"Del";
    case VK_PAUSE: return L"Pause";
    case VK_CAPITAL: return L"CapsLock";
    case VK_NUMLOCK: return L"NumLock";
    case VK_SCROLL: return L"ScrollLock";
    case VK_SNAPSHOT: return L"PrintScreen";
    case VK_OEM_3: return L"`";
    case VK_OEM_MINUS: return L"-";
    case VK_OEM_PLUS: return L"=";
    case VK_OEM_4: return L"[";
    case VK_OEM_6: return L"]";
    case VK_OEM_5: return L"\\";
    case VK_OEM_1: return L";";
    case VK_OEM_7: return L"'";
    case VK_OEM_COMMA: return L",";
    case VK_OEM_PERIOD: return L".";
    case VK_OEM_2: return L"/";
    default: return L"";
    }
}

} // namespace

SettingsWindow::SettingsWindow(const core::Settings& initial, DoneCallback on_done)
    : on_done_(std::move(on_done)),
      draft_(initial) {
    draft_.hotkey = TrimCopy(draft_.hotkey);
}

LRESULT SettingsWindow::OnCreate(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) {
    m_pm.Init(m_hWnd, GetManagerName(), this);
    appui::SetPaintManagerDpi(m_pm, appui::QueryWindowDpi(m_hWnd));
    appui::SetInterfaceFont(m_pm, draft_.font_size);

    auto* root = BuildFrame(draft_.theme);
    const auto& colors = appui::Colors(draft_.theme);
    accent_ = colors.accent;
    auto* nav = new SettingsNav();
    nav->SetName(_T("settings_nav"));
    nav->SetFixedHeight(34);
    nav->SetBkColor(0xFFF6F7F9);
    auto make_nav_button = [&](LPCTSTR name, LPCTSTR text) {
        auto* button = new SettingsTab();
        button->SetName(name);
        button->SetText(text);
        button->SetStateColors(0, colors.item_hot, 0xFFFFFFFF);
        button->SetTextColor(0xFF485465);
        button->SetTextStyle(DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        nav->Add(button);
        return button;
    };
    auto* content = new CVerticalLayoutUI();
    content->SetName(_T("settings_content"));
    content->SetAttribute(_T("inset"), _T("18,12,16,8"));

    // —— 分页内容工厂 ——
    auto make_check_row = [&](CVerticalLayoutUI* page, LPCTSTR name, LPCTSTR text, bool checked) -> appui::CheckBoxUI* {
        auto* row = new CHorizontalLayoutUI();
        row->SetFixedHeight(26);
        row->SetAttribute(_T("childpadding"), _T("4"));
        auto* box = new appui::CheckBoxUI();
        box->SetName(name);
        box->SetText(text);
        box->SetFixedHeight(26);
        box->SetAccent(colors.accent);
        box->SetChecked(checked);
        row->Add(box);
        page->Add(row);
        return box;
    };
    auto make_num_row = [&](CVerticalLayoutUI* page, LPCTSTR label_text, CEditUI*& input, LPCTSTR name) {
        auto* row = new CHorizontalLayoutUI();
        row->SetFixedHeight(26);
        row->SetAttribute(_T("childpadding"), _T("4"));
        row->Add(MakeFieldLabel(label_text, 132));
        input = MakeInput(name);
        input->SetFixedWidth(70);
        input->SetNumberOnly(true);
        row->Add(input);
        page->Add(row);
    };

    // 标签与选项分行，窄窗口下也能完整显示；分页已有纵向滚动。
    auto make_options = [&](CVerticalLayoutUI* page, LPCTSTR label, const std::vector<LPCTSTR>& names,
                            const std::vector<LPCTSTR>& texts,
                            std::vector<appui::ButtonUI*>& buttons, int selected) {
        auto* caption = MakeHint(label);
        caption->SetAttribute(_T("padding"), _T("0,8,0,0"));
        caption->SetTextColor(0xFF49596D);
        page->Add(caption);
        auto* row = new CHorizontalLayoutUI();
        row->SetFixedHeight(28);
        row->SetAttribute(_T("childpadding"), _T("4"));
        for (std::size_t i = 0; i < names.size(); ++i) {
            auto* button = new appui::ButtonUI();
            button->SetName(names[i]);
            button->SetText(texts[i]);
            button->SetFixedHeight(28);
            button->SetStateColors(0xFFE6E6E6, 0xFFD5D5D5, draft_.theme ? colors.group_selected : 0xFFCEE3FF);
            button->SetTextColor(0xFF1A1A1A);
            button->SetTextStyle(DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            button->SetActive(static_cast<int>(i) == selected);
            row->Add(button);
            buttons.push_back(button);
        }
        page->Add(row);
    };

    // —— 行为页 ——
    auto* page_behavior = new CVerticalLayoutUI();
    page_behavior->SetName(_T("settings_behavior"));
    page_behavior->EnableScrollBar(true, false);
    appui::StyleScrollbars(page_behavior);
    content->Add(page_behavior);
    auto section = [&](LPCTSTR text) {
        auto* label = MakeHint(text);
        label->SetTextColor(colors.accent);
        page_behavior->Add(label);
    };
    section(_T("启动与隐藏"));
    dblclick_check_ = make_check_row(page_behavior, _T("settings_dblclick_check"), _T("双击启动条目（未勾选时单击）"), draft_.double_click_launch);
    after_launch_ = !draft_.execute_hide ? 0 : (draft_.execute_to_tray ? 2 : 1);
    make_options(page_behavior, _T("启动条目成功后（收至托盘不占任务栏）"),
                 {_T("settings_launch_keep"), _T("settings_launch_taskbar"), _T("settings_launch_tray")},
                 {_T("不收起"), _T("最小化到任务栏"), _T("收至托盘")}, after_launch_buttons_, after_launch_);
    closemin_check_ = make_check_row(page_behavior, _T("settings_closemin_check"), _T("点 × 时收至托盘，不退出"), draft_.close_minimize);
    page_behavior->Add(MakeHint(_T("右下角托盘图标：左键打开，右键选「退出」。")));
    autohide_check_ = make_check_row(page_behavior, _T("settings_autohide_check"), _T("失焦隐藏（桌面、资源管理器除外）"), draft_.auto_hide);
    tray_check_ = make_check_row(page_behavior, _T("settings_tray_check"), _T("始终显示托盘图标"), draft_.tray_icon);
    auto* gap = new CControlUI();
    gap->SetFixedHeight(8);
    page_behavior->Add(gap);
    section(_T("提示与分组"));
    notifications_check_ = make_check_row(page_behavior, _T("settings_notifications_check"), _T("显示操作提示"), draft_.show_notifications);
    recycle_bin_check_ = make_check_row(page_behavior, _T("settings_recycle_bin_check"), _T("在分组栏显示回收站"), draft_.show_recycle_bin);
    confirm_reorder_check_ = make_check_row(page_behavior, _T("settings_confirm_reorder_check"), _T("调整顺序前确认"), draft_.confirm_reorder);
    rename_group_check_ = make_check_row(page_behavior, _T("settings_rename_group_check"), _T("双击分组重命名"), draft_.double_click_rename_group);
    lock_order_check_ = make_check_row(page_behavior, _T("settings_lock_order_check"), _T("锁定分组和条目顺序"), draft_.locked || draft_.lock_order);
    make_num_row(page_behavior, _T("悬停切组（毫秒）"), hover_delay_input_, _T("settings_hover_delay_input"));
    page_behavior->Add(MakeHint(_T("填 0 关闭，或填 100–1500，建议 350。")));

    // —— 启动页 ——
    auto* page_startup = new CVerticalLayoutUI();
    page_startup->EnableScrollBar(true, false);
    appui::StyleScrollbars(page_startup);
    page_startup->SetChildPadding(6);
    page_startup->SetVisible(false);
    content->Add(page_startup);
    single_instance_check_ = make_check_row(page_startup, _T("settings_single_instance_check"),
        _T("同一账户只运行一个启动器"), draft_.single_instance);
    page_startup->Add(MakeHint(_T("再次启动时唤出已有窗口。")));
    autorun_check_ = make_check_row(page_startup, _T("settings_autorun_check"), _T("开机自动启动"), draft_.autorun);
    starthidden_check_ = make_check_row(page_startup, _T("settings_starthidden_check"), _T("启动时隐藏主窗（热键或托盘唤出）"), draft_.start_hidden);
    {
        auto* hotkey_row = new CHorizontalLayoutUI();
        hotkey_row->SetFixedHeight(26);
        hotkey_row->SetAttribute(_T("childpadding"), _T("4"));
        hotkey_row->Add(MakeFieldLabel(_T("全局热键"), 100));
        hotkey_input_ = MakeInput(_T("settings_hotkey_input"));
        hotkey_input_->SetReadOnly(true);
        hotkey_row->Add(hotkey_input_);
        page_startup->Add(hotkey_row);
        page_startup->Add(MakeHint(_T("点击输入框后按组合键，例如 Alt+1。")));
        page_startup->Add(MakeHint(_T("按 Esc 取消录制，确定后启用新热键。")));
    }

    // —— 窗口页 ——
    auto* page_window = new CVerticalLayoutUI();
    page_window->EnableScrollBar(true, false);
    appui::StyleScrollbars(page_window);
    page_window->SetChildPadding(2);
    page_window->SetVisible(false);
    content->Add(page_window);
    lock_position_check_ = make_check_row(page_window, _T("settings_lock_position_check"), _T("锁定窗口位置"), draft_.locked || draft_.lock_position);
    lock_size_check_ = make_check_row(page_window, _T("settings_lock_size_check"), _T("锁定窗口大小"), draft_.locked || draft_.lock_size);
    follow_cursor_check_ = make_check_row(page_window, _T("settings_follow_cursor_check"), _T("唤出时跟随鼠标所在屏幕"), draft_.follow_cursor);
    {
        auto* row = new CHorizontalLayoutUI();
        row->SetFixedHeight(26);
        row->SetAttribute(_T("childpadding"), _T("4"));
        row->Add(MakeFieldLabel(_T("默认宽高"), 132));
        width_input_ = MakeInput(_T("settings_width_input"));
        width_input_->SetFixedWidth(60);
        width_input_->SetNumberOnly(true);
        row->Add(width_input_);
        height_input_ = MakeInput(_T("settings_height_input"));
        height_input_->SetFixedWidth(60);
        height_input_->SetNumberOnly(true);
        row->Add(height_input_);
        page_window->Add(row);
    }
    make_num_row(page_window, _T("分组栏宽度"), panel_input_, _T("settings_panel_input"));
    const auto limits = L"宽 " + SizeRange(kMinWindowWidth, kMaxWindowWidth) +
        L"，高 " + SizeRange(kMinWindowHeight, kMaxWindowHeight) +
        L"，分组栏 " + SizeRange(kMinGroupPanelWidth, kMaxGroupPanelWidth);
    page_window->Add(MakeHint(limits.c_str()));

    const int icon_sizes[] = {16, 20, 24, 32};
    int icon_index = 1;
    for (int i = 0; i < 4; ++i) if (draft_.icon_size == icon_sizes[i]) icon_index = i;
    draft_.icon_size = icon_sizes[icon_index];
    draft_.list_density = std::clamp(draft_.list_density, 0, 2);
    make_options(page_window, _T("图标大小（逻辑像素）"),
                 {_T("settings_icon_16"), _T("settings_icon_20"), _T("settings_icon_24"), _T("settings_icon_32")},
                 {_T("16"), _T("20"), _T("24"), _T("32")}, icon_size_buttons_, icon_index);
    make_options(page_window, _T("列表密度"),
                 {_T("settings_density_0"), _T("settings_density_1"), _T("settings_density_2")},
                 {_T("紧凑"), _T("标准"), _T("宽松")}, density_buttons_, draft_.list_density);

    // —— 备份页 ——
    auto* page_backup = new CVerticalLayoutUI();
    page_backup->EnableScrollBar(true, false);
    appui::StyleScrollbars(page_backup);
    page_backup->SetChildPadding(8);
    page_backup->SetVisible(false);
    content->Add(page_backup);
    make_num_row(page_backup, _T("滚动快照保留份数"), backup_rolling_input_, _T("settings_rolling_input"));
    make_num_row(page_backup, _T("每日快照保留天数"), backup_daily_input_, _T("settings_daily_input"));
    page_backup->Add(MakeHint(_T("滚动 2–20 份，每日 3–90 天。")));
    page_backup->Add(MakeHint(_T("换电脑前，请从主菜单导出数据。")));

    // 原有四个分页索引保持不变，新分页追加在后面。
    auto* page_appearance = new CVerticalLayoutUI();
    page_appearance->EnableScrollBar(true, false);
    appui::StyleScrollbars(page_appearance);
    page_appearance->SetVisible(false);
    content->Add(page_appearance);
    auto* title_row = new CHorizontalLayoutUI();
    title_row->SetFixedHeight(28);
    title_row->Add(MakeFieldLabel(_T("窗口标题"), 82));
    title_input_ = MakeInput(_T("settings_title_input"));
    title_input_->SetMaxChar(48);
    title_input_->SetTextStyle(title_input_->GetTextStyle() | DT_NOPREFIX);
    title_input_->SetTipValue(_T("留空使用 Poner"));
    title_row->Add(title_input_);
    page_appearance->Add(title_row);
    groups_on_right_check_ = make_check_row(page_appearance, _T("settings_groups_on_right_check"), _T("分组栏显示在右侧"), draft_.groups_on_right);
    snap_edges_check_ = make_check_row(page_appearance, _T("settings_snap_edges_check"), _T("窗口吸附屏幕边缘"), draft_.snap_edges);
    const int font_sizes[] = {12, 14, 16};
    int font_index = 1;
    for (int i = 0; i < 3; ++i) if (draft_.font_size == font_sizes[i]) font_index = i;
    draft_.font_size = font_sizes[font_index];
    const int opacities[] = {80, 90, 100};
    int opacity_index = 2;
    for (int i = 0; i < 3; ++i) if (draft_.opacity_percent == opacities[i]) opacity_index = i;
    draft_.opacity_percent = opacities[opacity_index];
    if (draft_.theme < 0 || draft_.theme > 2) draft_.theme = 0;
    make_options(page_appearance, _T("字体大小"),
                 {_T("settings_font_12"), _T("settings_font_14"), _T("settings_font_16")},
                 {_T("12"), _T("14"), _T("16")}, font_size_buttons_, font_index);
    make_options(page_appearance, _T("窗口不透明度"),
                 {_T("settings_opacity_80"), _T("settings_opacity_90"), _T("settings_opacity_100")},
                 {_T("80%"), _T("90%"), _T("100%")}, opacity_buttons_, opacity_index);
    make_options(page_appearance, _T("主题"),
                 {_T("settings_theme_0"), _T("settings_theme_1"), _T("settings_theme_2")},
                 {_T("经典"), _T("海蓝"), _T("青绿")}, theme_buttons_, draft_.theme);

    auto* page_search = new CVerticalLayoutUI();
    page_search->EnableScrollBar(true, false);
    appui::StyleScrollbars(page_search);
    page_search->SetVisible(false);
    content->Add(page_search);
    command_mode_check_ = make_check_row(page_search, _T("settings_command_mode_check"), _T("启用搜索框命令模式"), draft_.command_mode);
    page_search->Add(MakeHint(_T("开启后：< 运行，> 命令，执行前确认。")));
    page_search->Add(MakeHint(_T("示例：< notepad.exe 或 > echo hello")));
    page_search->Add(MakeHint(_T("关闭时本地命令只作为文字搜索。")));
    auto* web_hint = MakeHint(_T(": 或 / 搜网页，例：: 电路设计"));
    web_hint->SetAttribute(_T("padding"), _T("0,12,0,0"));
    page_search->Add(web_hint);
    page_search->Add(MakeHint(_T(":b 百度、:bing 必应、:g 谷歌。")));
    if (draft_.search_engine < 0 || draft_.search_engine > 2) draft_.search_engine = 0;
    make_options(page_search, _T("默认搜索引擎"),
                 {_T("settings_search_engine_0"), _T("settings_search_engine_1"), _T("settings_search_engine_2")},
                 {_T("百度"), _T("必应"), _T("谷歌")}, search_engine_buttons_, draft_.search_engine);

    auto* body = new SettingsBody(nav);
    body->Add(content);
    root->Add(body);
    root->Add(appui::MakeDialogActions(_T("settings_ok"), _T("settings_cancel"), draft_.theme));

    nav_buttons_ = {make_nav_button(_T("settings_nav_0"), _T("行为")),
                    make_nav_button(_T("settings_nav_1"), _T("启动")),
                    make_nav_button(_T("settings_nav_2"), _T("窗口")),
                    make_nav_button(_T("settings_nav_3"), _T("备份")),
                    make_nav_button(_T("settings_nav_4"), _T("外观")),
                    make_nav_button(_T("settings_nav_5"), _T("搜索"))};
    pages_ = {page_behavior, page_startup, page_window, page_backup, page_appearance, page_search};
    m_pm.AttachDialog(root);
    current_page_ = -1;
    SelectPage(0);
    m_pm.AddNotifier(this);
    m_pm.AddTranslateAccelerator(this);

    title_input_->SetText(launcher::util::Utf8ToWide(draft_.window_title).c_str());
    hotkey_input_->SetText(launcher::util::Utf8ToWide(draft_.hotkey).c_str());
    width_input_->SetText(std::to_wstring(static_cast<int>(draft_.main_window_width)).c_str());
    height_input_->SetText(std::to_wstring(static_cast<int>(draft_.main_window_height)).c_str());
    panel_input_->SetText(std::to_wstring(static_cast<int>(draft_.group_panel_width)).c_str());
    backup_rolling_input_->SetText(std::to_wstring(draft_.backup_rolling_count).c_str());
    backup_daily_input_->SetText(std::to_wstring(draft_.backup_daily_days).c_str());
    hover_delay_input_->SetText(std::to_wstring(draft_.hover_delay_ms).c_str());

    bHandled = TRUE;
    return 0;
}

void SettingsWindow::CreateAndShow(HWND owner_hwnd) {
    ShowPopup(owner_hwnd, _T("设置"), 416, 584);
}

void SettingsWindow::StartHotkeyCapture() {
    capturing_ = true;
    capture_prev_ = hotkey_input_->GetText();
    // 焦点收归顶层窗口：Tab 轮换留下的原生 EDIT 子窗口仍持有键盘焦点时，
    // 按键会进 EDIT 而非顶层消息链，捕获就收不到 KEYDOWN；置顶层焦点后
    // 旧 EDIT 失焦自毁（fork 行为），不影响后续编辑（点击字段会重建）。
    ::SetFocus(m_hWnd);
    hotkey_input_->SetAttribute(_T("bordercolor"), _T("0xFF1A73E8"));
    hotkey_input_->SetText(_T("按下组合键，Esc 取消"));
    m_pm.NeedUpdate();
}

void SettingsWindow::CancelHotkeyCapture() {
    capturing_ = false;
    hotkey_input_->SetAttribute(_T("bordercolor"), _T("0xFFD2D2D2"));
    hotkey_input_->SetText(capture_prev_.GetData());
    m_pm.NeedUpdate();
}

void SettingsWindow::SelectPage(int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= pages_.size() || index == current_page_) {
        return;
    }
    if (current_page_ >= 0) m_pm.SetFocus(nullptr);
    current_page_ = index;
    for (std::size_t i = 0; i < pages_.size(); ++i) {
        pages_[i]->SetVisible(static_cast<int>(i) == index);
        const bool current = static_cast<int>(i) == index;
        auto* button = nav_buttons_[i];
        button->SetActive(current);
        button->SetTextColor(current ? accent_ : 0xFF485465);
    }
    if (m_pm.GetRoot()) m_pm.GetRoot()->NeedUpdate();
    m_pm.NeedUpdate();
}

void SettingsWindow::Confirm() {
    bool ok = false;
    auto reveal = [&](int page, CEditUI* input) {
        SelectPage(page);
        ::UpdateWindow(m_hWnd);
        appui::RevealControl(pages_[page], input);
    };

    // 捕获未完成就点确定：放弃录制，恢复原文本。
    if (capturing_) {
        CancelHotkeyCapture();
    }

    core::Settings next = draft_;
    next.window_title = launcher::util::WideToUtf8(title_input_->GetText().GetData());
    next.hotkey = TrimCopy(launcher::util::WideToUtf8(hotkey_input_->GetText().GetData()));
    // 控件状态在确认时统一读取；CheckBoxUI::Activate 先通知后翻转，
    // CLICK 通知里读 IsChecked 拿到的是旧值（与其它字段同风格）。
    next.execute_hide = after_launch_ != 0;
    next.execute_to_tray = after_launch_ == 2;
    next.show_notifications = notifications_check_->IsChecked();
    next.show_recycle_bin = recycle_bin_check_->IsChecked();
    next.confirm_reorder = confirm_reorder_check_->IsChecked();
    next.double_click_rename_group = rename_group_check_->IsChecked();
    next.single_instance = single_instance_check_->IsChecked();
    next.autorun = autorun_check_->IsChecked();
    next.start_hidden = starthidden_check_->IsChecked();
    next.close_minimize = closemin_check_->IsChecked();
    next.double_click_launch = dblclick_check_->IsChecked();
    next.lock_position = lock_position_check_->IsChecked();
    next.lock_size = lock_size_check_->IsChecked();
    next.lock_order = lock_order_check_->IsChecked();
    next.locked = next.lock_position && next.lock_size && next.lock_order;
    next.auto_hide = autohide_check_->IsChecked();
    next.tray_icon = tray_check_->IsChecked();
    next.follow_cursor = follow_cursor_check_->IsChecked();
    next.groups_on_right = groups_on_right_check_->IsChecked();
    next.snap_edges = snap_edges_check_->IsChecked();
    next.command_mode = command_mode_check_->IsChecked();
    const int hover_delay = ParseIntText(hover_delay_input_->GetText(), &ok);
    if (!ok || (hover_delay != 0 && (hover_delay < 100 || hover_delay > 1500))) {
        reveal(0, hover_delay_input_);
        ::MessageBoxW(m_hWnd, L"悬停延迟需为 0（关闭）或 100–1500 毫秒的整数", L"设置", MB_ICONWARNING);
        return;
    }
    next.hover_delay_ms = hover_delay;

    const int width = ParseIntText(width_input_->GetText(), &ok);
    if (!ok || width < kMinWindowWidth || width > kMaxWindowWidth) {
        reveal(2, width_input_);
        ::MessageBoxW(m_hWnd, (L"默认宽度需为 " + SizeRange(kMinWindowWidth, kMaxWindowWidth) + L" 的整数").c_str(), L"设置", MB_ICONWARNING);
        return;
    }
    const int height = ParseIntText(height_input_->GetText(), &ok);
    if (!ok || height < kMinWindowHeight || height > kMaxWindowHeight) {
        reveal(2, height_input_);
        ::MessageBoxW(m_hWnd, (L"默认高度需为 " + SizeRange(kMinWindowHeight, kMaxWindowHeight) + L" 的整数").c_str(), L"设置", MB_ICONWARNING);
        return;
    }
    const int panel = ParseIntText(panel_input_->GetText(), &ok);
    if (!ok || panel < kMinGroupPanelWidth || panel > kMaxGroupPanelWidth) {
        reveal(2, panel_input_);
        ::MessageBoxW(m_hWnd, (L"分组栏宽度需为 " + SizeRange(kMinGroupPanelWidth, kMaxGroupPanelWidth) + L" 的整数").c_str(), L"设置", MB_ICONWARNING);
        return;
    }
    const int rolling = ParseIntText(backup_rolling_input_->GetText(), &ok);
    if (!ok || rolling < 2 || rolling > 20) {
        reveal(3, backup_rolling_input_);
        ::MessageBoxW(m_hWnd, L"滚动快照份数需为 2-20 的整数", L"设置", MB_ICONWARNING);
        return;
    }
    const int daily = ParseIntText(backup_daily_input_->GetText(), &ok);
    if (!ok || daily < 3 || daily > 90) {
        reveal(3, backup_daily_input_);
        ::MessageBoxW(m_hWnd, L"每日快照天数需为 3-90 的整数", L"设置", MB_ICONWARNING);
        return;
    }

    next.main_window_width = static_cast<double>(width);
    next.main_window_height = static_cast<double>(height);
    next.group_panel_width = static_cast<double>(panel);
    next.backup_rolling_count = rolling;
    next.backup_daily_days = daily;

    if (on_done_) {
        auto done = std::move(on_done_);
        on_done_ = nullptr;
        done(true, next);
    }
    Close();
}

void SettingsWindow::CycleInputFocus() {
    // TranslateAccelerator runs before DuiLib's Tab handling. Start at the actual
    // focused field, including when the user switched fields with the mouse.
    const struct {
        DuiLib::CEditUI* input;
        int page;
    } order[] = {{hotkey_input_, 1}, {width_input_, 2}, {height_input_, 2},
                 {panel_input_, 2}, {backup_rolling_input_, 3}, {backup_daily_input_, 3},
                 {hover_delay_input_, 0}, {title_input_, 4}};
    // Tab 只在当前页内轮换（其余页的输入框不可见，聚焦会落到空处）。
    constexpr int count = static_cast<int>(sizeof(order) / sizeof(order[0]));
    const bool backwards = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
    int index = backwards ? 0 : count - 1;
    for (int i = 0; i < count; ++i) {
        if (order[i].page == current_page_ && order[i].input == m_pm.GetFocus()) {
            index = i;
            break;
        }
    }
    for (int step = 0; step < count; ++step) {
        index = (index + (backwards ? count - 1 : 1)) % count;
        if (order[index].page != current_page_) continue;
        auto* input = order[index].input;
        appui::RevealControl(pages_[current_page_], input);
        if (input == hotkey_input_) StartHotkeyCapture();
        else if (appui::FocusNativeEdit(input)) input->SetSelAll();
        return;
    }
}

LRESULT SettingsWindow::HandleCustomMessage(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL& bHandled) {
    if (uMsg == appui::kCycleFocusMsg) {
        CycleInputFocus();
        bHandled = TRUE;
        return 0;
    }

    // 热键捕获模式：拦截全部键盘消息用于录制组合键。
    if (capturing_ && (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN)) {
        const WPARAM vk = wParam;
        if (vk == VK_ESCAPE) {
            CancelHotkeyCapture();
        } else if (vk == VK_TAB) {
            CancelHotkeyCapture();
        } else if (IsModifierKey(vk)) {
            // 只按了修饰键：显示进度提示，继续等待主键。
            hotkey_input_->SetText((ModifierPrefix(CollectModifiers()) + L"…").c_str());
        } else {
            const UINT mods = CollectModifiers();
            const std::wstring key = VirtualKeyName(vk);
            if (mods == 0 || key.empty()) {
                hotkey_input_->SetText(L"需包含 Ctrl/Alt/Shift/Win 修饰键");
            } else {
                hotkey_input_->SetAttribute(_T("bordercolor"), _T("0xFFD2D2D2"));
                hotkey_input_->SetText((ModifierPrefix(mods) + key).c_str());
                capturing_ = false;
            }
        }
        m_pm.NeedUpdate();
        bHandled = TRUE;
        return 0;
    }
    if (capturing_ && (uMsg == WM_CHAR || uMsg == WM_SYSCHAR)) {
        // 组合键由 KEYDOWN 路径录制，字符消息全部吞掉（含 Alt+字母的系统菜单路径）。
        bHandled = TRUE;
        return 0;
    }

    if (uMsg == WM_KEYDOWN) {
        if (wParam == VK_TAB) {
            CycleInputFocus();
            bHandled = TRUE;
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            Close();
            bHandled = TRUE;
            return 0;
        }
        if (wParam == VK_RETURN) {
            Confirm();
            bHandled = TRUE;
            return 0;
        }
    }
    if (uMsg == WM_LBUTTONDOWN) {
        const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        CControlUI* hit = m_pm.FindControl(pt);
        const bool on_hotkey = (hit != nullptr && hit->GetName() == _T("settings_hotkey_input"));
        if (on_hotkey && !capturing_) {
            StartHotkeyCapture();
            bHandled = TRUE;
            return 0;
        }
        if (capturing_) {
            CancelHotkeyCapture();
            if (on_hotkey) {
                bHandled = TRUE;
                return 0;
            }
            // 点到别处：取消捕获后继续处理控件点击。
        }
    }

    return PopupWindow::HandleCustomMessage(uMsg, wParam, lParam, bHandled);
}

void SettingsWindow::Notify(TNotifyUI& msg) {
    appui::InstallEditKeys(msg);
    if (_tcscmp(msg.sType, DUI_MSGTYPE_TEXTCHANGED) == 0 && msg.pSender != nullptr) {
        const CDuiString name = msg.pSender->GetName();
        if (name == _T("settings_width_input")) {
            ValidateRangeInput(width_input_, kMinWindowWidth, kMaxWindowWidth);
        } else if (name == _T("settings_height_input")) {
            ValidateRangeInput(height_input_, kMinWindowHeight, kMaxWindowHeight);
        } else if (name == _T("settings_panel_input")) {
            ValidateRangeInput(panel_input_, kMinGroupPanelWidth, kMaxGroupPanelWidth);
        } else if (name == _T("settings_rolling_input")) {
            ValidateRangeInput(backup_rolling_input_, 2, 20);
        } else if (name == _T("settings_daily_input")) {
            ValidateRangeInput(backup_daily_input_, 3, 90);
        } else if (name == _T("settings_hover_delay_input")) {
            bool ok = false;
            const int value = ParseIntText(hover_delay_input_->GetText(), &ok);
            const bool valid = ok && (value == 0 || (value >= 100 && value <= 1500));
            hover_delay_input_->SetAttribute(_T("bordercolor"), valid ? _T("0xFFD2D2D2") : _T("0xFFD5303A"));
            hover_delay_input_->NeedUpdate();
        }
        return;
    }
    if (_tcscmp(msg.sType, DUI_MSGTYPE_RETURN) == 0) {
        Confirm();
        return;
    }
    if (_tcscmp(msg.sType, DUI_MSGTYPE_CLICK) == 0 && msg.pSender != nullptr) {
        const CDuiString name = msg.pSender->GetName();
        for (std::size_t i = 0; i < nav_buttons_.size(); ++i) {
            if (name == nav_buttons_[i]->GetName()) {
                SelectPage(static_cast<int>(i));
                return;
            }
        }
        const int icon_sizes[] = {16, 20, 24, 32};
        for (std::size_t i = 0; i < icon_size_buttons_.size(); ++i) {
            if (msg.pSender == icon_size_buttons_[i]) {
                draft_.icon_size = icon_sizes[i];
                for (std::size_t j = 0; j < icon_size_buttons_.size(); ++j)
                    icon_size_buttons_[j]->SetActive(i == j);
                return;
            }
        }
        for (std::size_t i = 0; i < density_buttons_.size(); ++i) {
            if (msg.pSender == density_buttons_[i]) {
                draft_.list_density = static_cast<int>(i);
                for (std::size_t j = 0; j < density_buttons_.size(); ++j)
                    density_buttons_[j]->SetActive(i == j);
                return;
            }
        }
        auto select_option = [&](const std::vector<appui::ButtonUI*>& buttons, int& field, const int* values) {
            for (std::size_t i = 0; i < buttons.size(); ++i) {
                if (msg.pSender != buttons[i]) continue;
                field = values[i];
                for (std::size_t j = 0; j < buttons.size(); ++j) buttons[j]->SetActive(i == j);
                return true;
            }
            return false;
        };
        const int fonts[] = {12, 14, 16};
        const int opacity[] = {80, 90, 100};
        const int indices[] = {0, 1, 2};
        if (select_option(after_launch_buttons_, after_launch_, indices) ||
            select_option(font_size_buttons_, draft_.font_size, fonts) ||
            select_option(opacity_buttons_, draft_.opacity_percent, opacity) ||
            select_option(theme_buttons_, draft_.theme, indices) ||
            select_option(search_engine_buttons_, draft_.search_engine, indices)) return;
        if (name == _T("settings_ok")) {
            Confirm();
            return;
        }
        if (name == _T("popup_close") || name == _T("settings_cancel")) {
            Close();
            return;
        }
    }
}

void SettingsWindow::OnFinalMessage(HWND hWnd) {
    m_pm.RemoveTranslateAccelerator(this);
    if (on_done_) on_done_(false, draft_);
    WindowImplBase::OnFinalMessage(hWnd);
    delete this;
}

LRESULT SettingsWindow::TranslateAccelerator(MSG* msg) {
    if (!msg || msg->message != WM_KEYDOWN || ::GetAncestor(msg->hwnd, GA_ROOT) != m_hWnd) return S_FALSE;
    if (msg->wParam == VK_ESCAPE) {
        if (capturing_) CancelHotkeyCapture();
        else Close();
        return S_OK;
    }
    if (msg->wParam == VK_TAB) {
        if (capturing_) CancelHotkeyCapture();
        else if (current_page_ <= 4) CycleInputFocus();
        else return S_FALSE;
        return S_OK;
    }
    return S_FALSE;
}
