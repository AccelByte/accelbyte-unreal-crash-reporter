// Copyright (c) 2021-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#include "WindowsAccelByteCrashReporterCrashHandler.h"
#include "AccelByteCrashReporterCoreApi.h"

// Not constructed on Windows (see FAccelByteCrashReporterModule::StartupModule). The module registers
// FCoreDelegates::OnHandleSystemError itself in LoadCoreLibrary, and its OnGameCrash calls bbx_handle_crash().
// Inside the AGS plugin, Unreal's Crash Report Client sends the crash report. Restoring the lines below would
// register a second handler for the same crash.
FWindowsAccelByteCrashReporterCrashHandler::FWindowsAccelByteCrashReporterCrashHandler()
{
    // OnCrashHandle = FCoreDelegates::OnHandleSystemError.AddRaw(this, &FWindowsAccelByteCrashReporterCrashHandler::OnGameCrash);
}

FWindowsAccelByteCrashReporterCrashHandler::~FWindowsAccelByteCrashReporterCrashHandler()
{
    // FCoreDelegates::OnHandleSystemError.Remove(OnCrashHandle);
}

void FWindowsAccelByteCrashReporterCrashHandler::OnGameCrash()
{
    // blackbox::handle_crash();
}
