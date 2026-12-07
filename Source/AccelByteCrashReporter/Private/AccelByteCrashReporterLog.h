// Copyright (c) 2019-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#pragma once

#include "CoreMinimal.h"

DECLARE_LOG_CATEGORY_EXTERN(LogAccelByteCrashReporter, Log, All);

// Severity-prefixed wrappers for consistent [SEVERITY] prefix on all direct Unreal log calls
#define BBX_LOG_INFO(Format, ...)    UE_LOG(LogAccelByteCrashReporter, Log,     TEXT("[INFO] ")    Format, ##__VA_ARGS__)
#define BBX_LOG_WARN(Format, ...)    UE_LOG(LogAccelByteCrashReporter, Warning, TEXT("[WARNING] ") Format, ##__VA_ARGS__)
#define BBX_LOG_ERROR(Format, ...)   UE_LOG(LogAccelByteCrashReporter, Error,   TEXT("[ERROR] ")   Format, ##__VA_ARGS__)
#define BBX_LOG_VERBOSE(Format, ...) UE_LOG(LogAccelByteCrashReporter, Verbose, TEXT("[VERBOSE] ") Format, ##__VA_ARGS__)
