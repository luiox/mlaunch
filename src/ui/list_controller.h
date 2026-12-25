#pragma once

#include <UIlib.h>

#include <string>
#include <vector>

class AppWindow;

class ListController {
public:
    explicit ListController(AppWindow& owner);

    void RenderGroups();
    void RenderItems();
    void SelectGroupByIndex(int index);

private:
    AppWindow& owner_;
};
