// Copyright (c) 2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#pragma once

#include "CoreMinimal.h"
#include "TraceCapture/AccelByteCrashReporterTraceCaptureConfig.h"

namespace blackbox {
namespace unreal {
namespace tracecapture {

// Computes the `-trace=` and `-tracefile=` arguments that should be appended
// to the engine command line for this session, based on the resolved config.
//
// Rules (S1-SDK-1 / S4-SDK-1):
//   - Only inject when Config.bValid && Config.bEnabled.
//   - `-trace=<channels>` — comma-joined, lowercased channel list.
//   - `-tracefile=Saved/Profiling/{sessionId}.utrace` (relative-to-project path).
//   - Do NOT override either flag if the studio (or user) already set it on
//     the existing command line — studio intent wins.
class FTraceCaptureLaunchArgs
{
public:
    // Computes the args to append. May return empty when nothing needs to be
    // injected. Pure function; safe to call independently of FCommandLine.
    static FString ComputeArgsToAppend(const FResolvedTraceCaptureConfig& Config,
                                       const FString& SessionId,
                                       const FString& ExistingCommandLine);

    // Append the computed args to the live engine command line via
    // FCommandLine::Append(). No-op if ComputeArgsToAppend() returns empty.
    static void ApplyToCommandLine(const FResolvedTraceCaptureConfig& Config,
                                   const FString& SessionId);

    // Computes the relative .utrace path that auto-capture is configured to
    // produce. Used by the file watcher to identify the "auto" trace vs.
    // subsequent mid-session traces (S2-SDK-1).
    static FString AutoTraceFileRelativePath(const FString& SessionId);
};

} // namespace tracecapture
} // namespace unreal
} // namespace blackbox
