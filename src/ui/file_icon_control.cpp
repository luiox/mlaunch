#include "file_icon_control.h"
#include "icon_lifetime.h"

#include <Windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <deque>
#include <map>
#include <set>
#include <process.h>
#include <utility>

struct IconMutex {
    CRITICAL_SECTION section;
    IconMutex() { InitializeCriticalSection(&section); }
    ~IconMutex() { DeleteCriticalSection(&section); }
};
struct IconLock {
    IconMutex& mutex;
    explicit IconLock(IconMutex& value) : mutex(value) { EnterCriticalSection(&mutex.section); }
    ~IconLock() { LeaveCriticalSection(&mutex.section); }
};

struct FileIconRequest {
    IconMutex mutex;
    HICON icon = nullptr;
    appui::IconLifetime lifetime;
    ~FileIconRequest() { if (icon != nullptr) DestroyIcon(icon); }
};

namespace {
using Key = std::pair<std::wstring, bool>;
struct CacheEntry {
    std::shared_ptr<FileIconRequest> request;
    DWORD used;
};
struct IconWorker {
    IconMutex mutex;
    HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::deque<std::pair<Key, std::weak_ptr<FileIconRequest>>> queue;
    std::map<Key, CacheEntry> cache;

    IconWorker() {
        const uintptr_t thread = ready ? _beginthreadex(nullptr, 0, &IconWorker::ThreadMain, this, 0, nullptr) : 0;
        if (thread) CloseHandle(reinterpret_cast<HANDLE>(thread));
        else if (ready) { CloseHandle(ready); ready = nullptr; }
    }
    static unsigned __stdcall ThreadMain(void* context) {
        static_cast<IconWorker*>(context)->Run();
        return 0;
    }
    void Run() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        for (;;) {
            std::pair<Key, std::weak_ptr<FileIconRequest>> job;
            {
                IconLock lock(mutex);
                if (!queue.empty()) {
                    job = std::move(queue.front());
                    queue.pop_front();
                }
            }
            if (job.second.expired()) {
                // A vacant job means the queue was empty; a stale job may be skipped too.
                bool empty;
                { IconLock lock(mutex); empty = queue.empty(); }
                if (empty) WaitForSingleObject(ready, INFINITE);
                continue;
            }
            auto request = job.second.lock();
            if (!request) continue;
            SHFILEINFOW info{};
            const DWORD flags = SHGFI_ICON | (job.first.second ? SHGFI_LARGEICON : SHGFI_SMALLICON);
            const std::wstring& path = job.first.first;
            if (!path.empty()) {
                const DWORD attr = GetFileAttributesW(path.c_str());
                const DWORD use_flags = attr == INVALID_FILE_ATTRIBUTES ? flags | SHGFI_USEFILEATTRIBUTES : flags;
                SHGetFileInfoW(path.c_str(), FILE_ATTRIBUTE_NORMAL, &info, sizeof(info), use_flags);
            }
            if (info.hIcon == nullptr) {
                SHGetFileInfoW(L".exe", FILE_ATTRIBUTE_NORMAL, &info, sizeof(info), flags | SHGFI_USEFILEATTRIBUTES);
            }
            IconLock lock(request->mutex);
            request->icon = info.hIcon;
            request->lifetime.Complete(GetTickCount());
        }
    }
    std::shared_ptr<FileIconRequest> Get(const Key& key) {
        IconLock lock(mutex);
        auto it = cache.find(key);
        if (it != cache.end()) {
            // Slow shell requests must not be queued again while still running.
            // Read the clock after locking: completion may race this lookup.
            const auto request = it->second.request;
            IconLock request_lock(request->mutex);
            const DWORD tick = GetTickCount();
            if (request->lifetime.Reusable(tick)) {
                it->second.used = tick;
                return request;
            }
            cache.erase(it);
        }
        const DWORD now = GetTickCount();
        // Bound retained HICONs and let expired, no-longer-visible requests fall out of the queue.
        if (cache.size() >= 256) {
            auto oldest = std::max_element(cache.begin(), cache.end(), [now](const auto& a, const auto& b) {
                return now - a.second.used < now - b.second.used;
            });
            cache.erase(oldest);
        }
        if (queue.size() >= 256 && queue.front().second.expired()) queue.pop_front();
        auto request = std::make_shared<FileIconRequest>();
        cache.emplace(key, CacheEntry{request, now});
        if (ready) {
            queue.emplace_back(key, request);
            SetEvent(ready);
        } else {
            request->lifetime.Complete(now);
        }
        return request;
    }
};
IconWorker& Worker() {
    // Shell extensions may block indefinitely. Do not join them on window/application teardown.
    static IconWorker* worker = new IconWorker();
    return *worker;
}
// One timer per UI thread, regardless of how many rows are visible. Only that
// thread accesses controls; the Shell worker only publishes request results.
struct PendingIcons {
    UINT_PTR timer = 0;
    std::set<FileIconControl*> controls;
    void StopIfIdle() {
        if (timer && controls.empty()) {
            ::KillTimer(nullptr, timer);
            timer = 0;
        }
    }
};
thread_local PendingIcons pending;
}

FileIconControl::~FileIconControl() { CancelRequest(); }

void FileIconControl::CancelRequest() {
    if (pending.timer) {
        pending.controls.erase(this);
        pending.StopIfIdle();
    }
    request_.reset();
}

void FileIconControl::SetIconPath(const std::wstring& path) {
    if (path_ == path && request_) return;
    CancelRequest();
    path_ = path;
    has_path_ = true;
    Invalidate();
}

void FileIconControl::RequestIcon(bool large) {
    CancelRequest();
    requested_large_ = large;
    request_ = Worker().Get(Key(path_, large));
    {
        IconLock lock(request_->mutex);
        if (request_->lifetime.Done()) return;
    }
    if (!pending.timer) pending.timer = ::SetTimer(nullptr, 0, 40, &FileIconControl::PollIcon);
    if (pending.timer) pending.controls.insert(this);
}

void CALLBACK FileIconControl::PollIcon(HWND, UINT, UINT_PTR id, DWORD) {
    if (id != pending.timer) return;
    for (auto it = pending.controls.begin(); it != pending.controls.end();) {
        auto* control = *it;
        {
            IconLock lock(control->request_->mutex);
            if (!control->request_->lifetime.Done()) { ++it; continue; }
        }
        it = pending.controls.erase(it);
        control->Invalidate();
    }
    pending.StopIfIdle();
}

void FileIconControl::PaintStatusImage(DuiLib::UIRender* render) {
    CControlUI::PaintStatusImage(render);
    if (render == nullptr || render->GetDC() == nullptr || !has_path_) return;
    const RECT rc = GetPos();
    const int width = rc.right - rc.left;
    const int height = rc.bottom - rc.top;
    const int size = (std::min)(width, height);
    if (size <= 0) return;
    const bool large = size > 16;
    if (!request_ || requested_large_ != large) RequestIcon(large);
    if (!request_) return;
    HICON icon = nullptr;
    {
        IconLock lock(request_->mutex);
        if (request_->lifetime.Done()) icon = request_->icon;
    }
    if (icon == nullptr) return;
    DrawIconEx(render->GetDC(), rc.left + (width - size) / 2, rc.top + (height - size) / 2,
               icon, size, size, 0, nullptr, DI_NORMAL);
}
