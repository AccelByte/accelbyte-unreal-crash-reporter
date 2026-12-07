// Copyright (c) 2021-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#ifndef BLACKBOX_UE_WINDOWS_BLACKBOX_CRASH_HANDLER_H_
#define BLACKBOX_UE_WINDOWS_BLACKBOX_CRASH_HANDLER_H_

#include "Misc/CoreDelegates.h"

class FWindowsAccelByteCrashReporterCrashHandler {
public:
    FWindowsAccelByteCrashReporterCrashHandler();
    ~FWindowsAccelByteCrashReporterCrashHandler();
    FWindowsAccelByteCrashReporterCrashHandler(FWindowsAccelByteCrashReporterCrashHandler&& other) = delete;
    FWindowsAccelByteCrashReporterCrashHandler& operator=(FWindowsAccelByteCrashReporterCrashHandler&& other) = delete;
    FWindowsAccelByteCrashReporterCrashHandler(const FWindowsAccelByteCrashReporterCrashHandler& other) = delete;
    FWindowsAccelByteCrashReporterCrashHandler& operator=(const FWindowsAccelByteCrashReporterCrashHandler& other) = delete;

private:
    static void OnGameCrash();
    FDelegateHandle OnCrashHandle;
};
#endif