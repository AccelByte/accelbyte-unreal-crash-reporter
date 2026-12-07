// Copyright (c) 2021-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.
#ifndef BLACKBOX_UE_BLACKBOX_CRASH_HANDLER_H_
#define BLACKBOX_UE_BLACKBOX_CRASH_HANDLER_H_

#include "AccelByteCrashReporterCommon.h"

#if BLACKBOX_UE_WINDOWS
#    include "Windows/WindowsAccelByteCrashReporterCrashHandler.h"
using FAccelByteCrashReporterCrashHandler = FWindowsAccelByteCrashReporterCrashHandler;
#elif BLACKBOX_UE_LINUX
#    include "Linux/UnixAccelByteCrashReporterCrashHandler.h"
using FAccelByteCrashReporterCrashHandler = FUnixAccelByteCrashReporterCrashHandler;
#elif BLACKBOX_UE_XBOXONE
#    include "XboxXDK/XboxXDKAccelByteCrashReporterCrashHandler.h"
using FAccelByteCrashReporterCrashHandler = FXboxXDKAccelByteCrashReporterCrashHandler;
#elif (BLACKBOX_UE_XBOXONEGDK || BLACKBOX_UE_XSX)
#    include "XboxGDK/XboxGDKAccelByteCrashReporterCrashHandler.h"
using FAccelByteCrashReporterCrashHandler = FXboxGDKAccelByteCrashReporterCrashHandler;
#elif BLACKBOX_UE_SONY
#    include "Sony/SonyAccelByteCrashReporterCrashHandler.h"
using FAccelByteCrashReporterCrashHandler = FSonyAccelByteCrashReporterCrashHandler;
#elif BLACKBOX_UE_MAC
#    include "Mac/MacAccelByteCrashReporterCrashHandler.h"
using FAccelByteCrashReporterCrashHandler = FMacAccelByteCrashReporterCrashHandler;
#endif
#endif