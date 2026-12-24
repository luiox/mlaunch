#pragma once

#include <UIlib.h>

#include <memory>
#include <string>

struct FileIconRequest;

class FileIconControl : public DuiLib::CControlUI {
public:
    FileIconControl() = default;
    ~FileIconControl() override;

    LPCTSTR GetClass() const override { return _T("FileIconControl"); }
    void SetIconPath(const std::wstring& path);
    void PaintStatusImage(DuiLib::UIRender* pRender) override;

private:
    void CancelRequest();
    void RequestIcon(bool large);
    static void CALLBACK PollIcon(HWND, UINT, UINT_PTR, DWORD);

    std::wstring path_;
    std::shared_ptr<FileIconRequest> request_;
    bool requested_large_ = false;
    bool has_path_ = false;
};
