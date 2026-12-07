// Copyright (c) 2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#pragma once

#include "CoreMinimal.h"

namespace blackbox {
namespace unreal {
namespace tracecapture {

// Mirrors the `trace_capture` block returned by
// GET /public/namespaces/{namespace}/tracks/{trackId} (S1-BE-4).
// Resolution happens server-side; the SDK consumes the resolved block as-is.
struct FResolvedTraceCaptureConfig
{
    bool        bEnabled = false;
    TArray<FString> Channels;          // lowercased, validated server-side (S4-BE-1)
    int32       RetentionDays = 3;
    FString     Source;                // "channel" | "track"
    bool        bValid = false;        // false when the endpoint was unreachable
};

} // namespace tracecapture
} // namespace unreal
} // namespace blackbox
