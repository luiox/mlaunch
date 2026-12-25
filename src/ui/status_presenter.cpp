#include "status_presenter.h"

#include <algorithm>

#include "constants.h"
#include "utils/string_util.h"

void StatusPresenter::Bind(DuiLib::CLabelUI* status_label, HWND host, UINT_PTR timer_id) {
    status_label_ = status_label;
    host_ = host;
    timer_id_ = timer_id;
}

void StatusPresenter::SetEnabled(bool enabled) {
    enabled_ = enabled;
    if (!enabled_ && current_error_.empty()) Hide();
}

void StatusPresenter::ResumeError() {
    if (!current_error_.empty() && host_ && timer_id_)
        ::SetTimer(host_, timer_id_, launcher::constants::kErrorToastHideMs, nullptr);
}

void StatusPresenter::Hide() {
    // Keep critical feedback until the main window can display it.
    if (!current_error_.empty() && host_ && (!::IsWindowVisible(host_) || ::IsIconic(host_))) {
        if (timer_id_) ::KillTimer(host_, timer_id_);
        return;
    }
    current_error_.clear();
    if (!pending_errors_.empty()) {
        const std::string next = pending_errors_.front();
        pending_errors_.pop_front();
        Show(launcher::constants::color::kStatusError, next, true);
        return;
    }
    if (host_ != nullptr && timer_id_ != 0) {
        ::KillTimer(host_, timer_id_);
    }
    if (status_label_ != nullptr) {
        status_label_->SetVisible(false);
    }
}

void StatusPresenter::Show(unsigned long color, const std::string& text, bool critical) {
    if (status_label_ == nullptr || (!critical && (!enabled_ || !current_error_.empty()))) {
        return;
    }
    if (critical && !current_error_.empty()) {
        if (text == current_error_ || std::find(pending_errors_.begin(), pending_errors_.end(), text) != pending_errors_.end())
            return;
        // Do not replay a long backlog when returning from the tray.
        if (pending_errors_.size() >= 3) pending_errors_.pop_front();
        pending_errors_.push_back(text);
        return;
    }
    if (critical) current_error_ = text;
    const auto wide = launcher::util::Utf8ToWide(text);
    status_label_->SetText(wide.c_str());
    status_label_->SetToolTip(critical ? wide.c_str() : L"");
    status_label_->SetTextColor(color);
    status_label_->SetVisible(true);
    if (host_ != nullptr && timer_id_ != 0) {
        const auto duration = critical ? launcher::constants::kErrorToastHideMs : launcher::constants::kStatusToastHideMs;
        ::SetTimer(host_, timer_id_, duration, nullptr);
    }
}

void StatusPresenter::Info(const std::string& text) {
    Show(launcher::constants::color::kStatusInfo, text);
}

void StatusPresenter::Warn(const std::string& text) {
    Show(launcher::constants::color::kStatusWarn, text);
}

void StatusPresenter::Error(const std::string& text) {
    Show(launcher::constants::color::kStatusError, text, true);
}
