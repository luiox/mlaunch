#pragma once

#include <UIlib.h>

#include "launcher_search.h"
#include <vector>

class AppWindow;

class ListController {
public:
    explicit ListController(AppWindow& owner);

    void RenderGroups();
    void RenderItems();
    void RenderFiltered(const std::vector<core::SearchResult>& results);
    void SelectGroupByIndex(int index);

private:
    AppWindow& owner_;
    bool filtered_rows_ = false;
};
