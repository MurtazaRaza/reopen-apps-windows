#pragma once

#include <windows.h>

namespace reopener {

// Keeps a second save or restore from running at the same time, in any Reopener process of
// this sign-in.
class OperationLock {
public:
    // waitMs: how long to wait for another operation to finish before giving up.
    explicit OperationLock(DWORD waitMs = 0) {
        mutex_ = CreateMutexW(nullptr, FALSE, L"Local\\Reopener.Operation");
        if (mutex_) {
            const DWORD wait = WaitForSingleObject(mutex_, waitMs);
            held_ = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
        }
    }
    ~OperationLock() {
        if (mutex_) {
            if (held_) ReleaseMutex(mutex_);
            CloseHandle(mutex_);
        }
    }
    OperationLock(const OperationLock&) = delete;
    OperationLock& operator=(const OperationLock&) = delete;
    bool Held() const { return held_; }

private:
    HANDLE mutex_ = nullptr;
    bool held_ = false;
};

}  // namespace reopener
