#include "ui_builder.h"
#include "constants.h"

#include "ui_controls.h"
#include "popup_window.h"

using namespace DuiLib;

CControlUI* UiBuilder::BuildRootUi() {
    auto* root = new appui::FramedLayout<CVerticalLayoutUI>();
    root->SetAttribute(_T("bkcolor"), _T("0xFFFFFFFF"));
    root->SetAttribute(_T("inset"), _T("0,0,0,0"));
    root->SetAttribute(_T("childpadding"), _T("0"));

    auto* topBar = new appui::TitleBarUI();

    auto* title = new CLabelUI();
    title->SetName(_T("main_window_title"));
    title->SetTextColor(0xFF1A1A1A);
    title->SetFont(0);
    title->SetTextStyle(DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    topBar->Add(title);

    using Glyph = appui::IconButtonUI::Glyph;
    const auto add_button = [topBar](Glyph glyph, LPCTSTR name, LPCTSTR tip) {
        auto* button = new appui::IconButtonUI(glyph);
        button->SetName(name);
        button->SetToolTip(tip);
        topBar->Add(button);
    };
    add_button(Glyph::Search, _T("searchbtn"), _T("搜索"));
    add_button(Glyph::Menu, _T("menubtn"), _T("菜单"));
    add_button(Glyph::Close, _T("closebtn"), _T("关闭"));
    root->Add(topBar);

    auto* searchBar = new CHorizontalLayoutUI();
    searchBar->SetName(_T("search_bar"));
    searchBar->SetVisible(false);
    searchBar->SetFixedHeight(0);
    // VB6 搜索区：灰底 UserControl 容器 + 内缩的白底输入区（34 = 2+30+2）。
    searchBar->SetAttribute(_T("inset"), _T("4,2,4,2"));
    searchBar->SetAttribute(_T("childpadding"), _T("0"));
    searchBar->SetAttribute(_T("bkcolor"), _T("0xFFD2D2D2"));

    auto* searchInput = new appui::SearchBoxUI();
    searchInput->SetName(_T("search_input"));
    searchInput->SetVisible(false);
    searchBar->Add(searchInput);

    root->Add(searchBar);

    auto* body = new CHorizontalLayoutUI();
    body->SetName(_T("body_layout"));
    body->SetAttribute(_T("inset"), _T("0,0,0,0"));
    body->SetAttribute(_T("childpadding"), _T("0"));

    auto* groupPanel = new CVerticalLayoutUI();
    groupPanel->SetName(_T("group_panel"));
    groupPanel->SetFixedWidth(launcher::constants::layout::kDefaultSplitterWidth);
    // 对齐参考图采样：分组区 E6E6E6 灰底（非白）。
    groupPanel->SetAttribute(_T("bkcolor"), _T("0xFFE6E6E6"));
    groupPanel->SetAttribute(_T("bordercolor"), _T("0xFFD2D2D2"));
    groupPanel->SetAttribute(_T("bordersize"), _T("0"));
    groupPanel->SetAttribute(_T("inset"), _T("0,0,0,0"));
    groupPanel->SetAttribute(_T("childpadding"), _T("0"));

    auto* groups = new appui::GroupListUI();
    groups->SetName(_T("groups_list"));
    groupPanel->Add(groups);

    body->Add(groupPanel);

    // 参考图无可见分隔线，但滚轮调宽/拖拽调宽需要一个命中区，放一条 3px 透明条。
    auto* panelSplitter = new CControlUI();
    panelSplitter->SetName(_T("panel_splitter"));
    panelSplitter->SetFixedWidth(launcher::constants::layout::kSplitterWidth);
    body->Add(panelSplitter);

    auto* itemPanel = new CVerticalLayoutUI();
    itemPanel->SetName(_T("item_panel"));
    itemPanel->SetAttribute(_T("bkcolor"), _T("0xFFFFFFFF"));
    itemPanel->SetAttribute(_T("bordercolor"), _T("0xFFB8C3CF"));
    itemPanel->SetAttribute(_T("bordersize"), _T("0"));
    itemPanel->SetAttribute(_T("inset"), _T("0,0,0,0"));
    itemPanel->SetAttribute(_T("childpadding"), _T("0"));

    auto* items = new appui::ItemListUI();
    items->SetName(_T("items_list"));
    itemPanel->Add(items);

    body->Add(itemPanel);
    root->Add(body);

    groups->EnableScrollBar(true, false);
    items->EnableScrollBar(true, false);
    appui::StyleScrollbars(groups, 0xFFE6E6E6);
    appui::StyleScrollbars(items);

    // 状态反馈不再占用常驻状态栏（启动器空间宝贵），改为浮动 Toast：
    // 平时隐藏，有消息时显示，由 StatusPresenter 通过定时器自动隐藏。
    auto* status = new CLabelUI();
    status->SetName(_T("status_line"));
    status->SetVisible(false);
    status->SetFloat(true);
    status->SetFloatAlign(DT_CENTER | DT_BOTTOM);
    status->SetFixedWidth(460);
    status->SetFixedHeight(30);
    status->SetAttribute(_T("bkcolor"), _T("0xFF333333"));
    status->SetTextColor(0xFFFFFFFF);
    status->SetAttribute(_T("inset"), _T("10,4,10,4"));
    status->SetTextStyle(DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    root->Add(status);

    auto* shade = new CControlUI();
    shade->SetName(_T("group_dialog_shade"));
    shade->SetFloat(true);
    shade->SetFloatPercent({0, 0, 1, 1});
    shade->SetBkColor(0x380D1C2A);
    shade->SetVisible(false);
    root->Add(shade);

    auto* groupDialog = new appui::FramedLayout<CVerticalLayoutUI>();
    groupDialog->SetName(_T("group_dialog"));
    groupDialog->SetVisible(false);
    groupDialog->SetFloat(true);
    groupDialog->SetFloatAlign(DT_CENTER | DT_VCENTER);
    groupDialog->SetFixedWidth(360);
    groupDialog->SetFixedHeight(150);
    groupDialog->SetAttribute(_T("bkcolor"), _T("0xFFFFFFFF"));
    groupDialog->Add(appui::MakeDialogTitle(_T("group_dialog_bar"), _T("group_dialog_title"),
                                            _T("新建分组"), _T("group_dialog_close"), 0));
    auto* form = new CVerticalLayoutUI();
    form->SetAttribute(_T("inset"), _T("12,18,12,0"));
    auto* groupDialogInput = new CEditUI();
    groupDialogInput->SetName(_T("group_dialog_input"));
    groupDialogInput->SetFixedHeight(28);
    // 文字色必须显式给：CEditUI 继承的 m_dwTextColor 默认全 0（透明），
    // 未持焦时 DuiLib 自绘文字会不可见。
    groupDialogInput->SetTextColor(0xFF1A1A1A);
    groupDialogInput->SetAttribute(_T("bordercolor"), _T("0xFFD2D2D2"));
    groupDialogInput->SetAttribute(_T("bkcolor"), _T("0xFFFFFFFF"));
    groupDialogInput->SetAttribute(_T("textpadding"), _T("6,3,6,3"));
    groupDialogInput->SetAttribute(_T("bordersize"), _T("1"));
    form->Add(groupDialogInput);
    groupDialog->Add(form);
    groupDialog->Add(appui::MakeDialogActions(_T("group_dialog_ok"), _T("group_dialog_cancel"), 0));
    root->Add(groupDialog);

    // 分组原地重命名编辑框：float 且不带 align，父布局不重排它的 rect，
    // 位置由 StartGroupRename 按分组行 rect 用 SetPos 指定。
    auto* groupRenameEdit = new CEditUI();
    groupRenameEdit->SetName(_T("group_rename_edit"));
    groupRenameEdit->SetVisible(false);
    groupRenameEdit->SetFloat(true);
    groupRenameEdit->SetFont(1);
    groupRenameEdit->SetTextColor(0xFF1A1A1A);
    groupRenameEdit->SetBkColor(0xFFFFFFFF);
    groupRenameEdit->SetAttribute(_T("bordercolor"), _T("0xFFD2D2D2"));
    groupRenameEdit->SetAttribute(_T("bordersize"), _T("1"));
    groupRenameEdit->SetAttribute(_T("textpadding"), _T("6,3,6,3"));
    root->Add(groupRenameEdit);

    return root;
}
