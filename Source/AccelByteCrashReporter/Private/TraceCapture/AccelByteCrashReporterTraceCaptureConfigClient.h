// Copyright (c) 2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#pragma once

#include "CoreMinimal.h"
#include "TraceCapture/AccelByteCrashReporterTraceCapture.h"
#include "TraceCapture/AccelByteCrashReporterTraceCaptureConfig.h"

namespace blackbox {
namespace unreal {
namespace tracecapture {

// Cold-fetch the resolved trace_capture block at launch.
// Endpoint: GET /public/namespaces/{namespace}/tracks/{trackId}
// Auth: per-game API key in `X-Api-Key` header (matches §13 SDK apikey path).
//
// Cold-fetch on every launch (no in-memory cache, Owner Resp. row 20). The
// resolved JSON is persisted to disk for diagnostics (`Config/AccelByteCrashReporterTraceCapture.json`).
//
// On network failure the returned config has `bValid=false` and the caller
// must treat trace capture as disabled for this launch.
class FTraceCaptureConfigClient
{
public:
    // Blocks StartupModule up to TimeoutSeconds (launch args must be set before the
    // engine loop). On timeout the config resolves as disabled — which drops the
    // auto `-tracefile=` and defaults retention/channels — so keep it long enough
    // to complete against a slow BE (3s was too tight in practice).
    static FResolvedTraceCaptureConfig Fetch(const FTraceCaptureBootstrap& Bootstrap,
                                             float TimeoutSeconds = 10.0f);

    // Persist last-resolved config to Config/AccelByteCrashReporterTraceCapture.json for
    // diagnostics. Best-effort; failures are logged at Warning and ignored.
    static void PersistToDisk(const FResolvedTraceCaptureConfig& Config);

    // Last-known-good fallback when a live fetch fails; false if none saved.
    static bool LoadFromDisk(FResolvedTraceCaptureConfig& Out);
};

} // namespace tracecapture
} // namespace unreal
} // namespace blackbox
