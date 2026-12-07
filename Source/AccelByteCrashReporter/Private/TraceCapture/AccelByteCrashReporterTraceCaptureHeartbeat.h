// Copyright (c) 2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#pragma once

#include "CoreMinimal.h"
#include "TraceCapture/AccelByteCrashReporterTraceCapture.h"

namespace blackbox {
namespace unreal {
namespace tracecapture {

// Fire-and-forget heartbeat reporter (S1-SDK-5).
// Endpoint: POST /public/namespaces/{namespace}/sessions/{sessionId}/traces/{traceId}/heartbeat
// Auth:     per-game API key (X-Api-Key).
//
// The SDK never retries and never blocks on the response. State transitions
// allowed are listed in tech-spec §6.2:
//   "uploading" | "initiated" | "failed_init" | "disk_full" | "offline" | "auth_failed"
class FTraceCaptureHeartbeat
{
public:
    static void Send(const FTraceCaptureBootstrap& Bootstrap,
                     const FString& TraceId,
                     const FString& State,
                     const FString& Reason = FString());
};

} // namespace tracecapture
} // namespace unreal
} // namespace blackbox
