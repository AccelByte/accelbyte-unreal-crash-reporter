// Copyright (c) 2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#pragma once

#include "AccelByteCrashReporterCommon.h"
#include "CoreMinimal.h"
#include "TraceCapture/AccelByteCrashReporterTraceCaptureConfig.h"

#if BLACKBOX_UE_WINDOWS || BLACKBOX_UE_MAC || BLACKBOX_UE_LINUX
#    define BLACKBOX_TRACE_CAPTURE_SUPPORTED 1
#else
#    define BLACKBOX_TRACE_CAPTURE_SUPPORTED 0
#endif

namespace blackbox {
namespace unreal {
namespace tracecapture {

// Parameters needed to cold-fetch the resolved trace_capture config for the
// current session at game launch.
struct FTraceCaptureBootstrap
{
    FString BaseUrl;        // AccelByteCrashReporter API base URL (e.g. https://api.blackbox.accelbyte.io)
    FString Namespace;
    FString TrackId;
    FString SessionId;      // ADT session id assigned for this game run
    FString ApiKey;         // per-game API key — used for SDK-callable endpoints
    FString Platform;       // "Windows" | "Mac" | "Linux"
    FString EngineVersion;
    FString SdkVersion;
    TArray<FString> Channels;    // resolved recording channels; sent in the trace init body
    FString TraceStartedAtIso;   // UTC ISO-8601 timestamp of trace start; Hub derives auto-trace duration from it
    int32 RetentionDays = 3;     // resolved retention; sent so the BE sets expires_at = captured_at + retention
};

// Top-level coordinator for the AccelByteCrashReporterTraceCapture module.
// Lifecycle hooks are called from AccelByteCrashReporterModule:
//   - Startup(): very early — before engine launch args are consumed.
//   - OnSessionEnd(): when the ADT session terminates; stops the watcher
//     cleanly. The auto (`-tracefile=`) trace is uploaded by the ADT Hub
//     after the process exits/crashes via the handoff sidecar (see
//     SetSessionId), so there is no post-session upload drain here.
//   - Shutdown(): on module unload.
class FAccelByteCrashReporterTraceCapture
{
public:
    static FAccelByteCrashReporterTraceCapture& Get();

    // Cold-fetch resolved config, persist it, and inject launch args.
    // Safe to call when BLACKBOX_TRACE_CAPTURE_SUPPORTED is 0 (no-op).
    void Startup(const FTraceCaptureBootstrap& Bootstrap);

    // The ADT session id is server-assigned asynchronously, so it is not known
    // at Startup() time (launch args must already be set by then). The module
    // calls this once the session is created; the uploader holds any traces
    // detected before this point and only fires the init POST afterwards.
    // Idempotent and ignores an empty SessionId.
    //
    // Once the session id is known this also writes the Hub handoff sidecar
    // (Saved/Profiling/.adt-trace-state/handoff.json) describing the auto trace
    // so the Hub can upload it after the process exits/crashes.
    void SetSessionId(const FString& SessionId);

    // Notify the watcher that the session has ended; the watcher is stopped
    // cleanly. The auto trace is uploaded by the Hub after process exit.
    void OnSessionEnd();

    void Shutdown();

    // Accessor for the resolved config (populated by Startup()).
    const FResolvedTraceCaptureConfig& GetResolvedConfig() const { return ResolvedConfig; }
    const FTraceCaptureBootstrap&      GetBootstrap()      const { return Bootstrap; }

private:
    FAccelByteCrashReporterTraceCapture() = default;

    FTraceCaptureBootstrap       Bootstrap;
    FResolvedTraceCaptureConfig  ResolvedConfig;
    bool                         bStarted = false;
    // Hard master switch: capture is active only when the toggle is on or the
    // studio passed `-trace=`. When false, ADT uploads nothing this session —
    // not even an in-game `Trace.SnapshotFile`. Set in Startup().
    bool                         bCaptureActive = false;
    // Holds a session id that arrived before Startup() completed (the
    // session-created callback can race the blocking config fetch); applied once
    // Startup finishes so it is never silently dropped.
    FString                      PendingSessionId;

    // Owned by the .cpp via TUniquePtr — forward-declared there to keep the
    // watcher and upload coordinator private to the module.
    class FImpl;
    TUniquePtr<FImpl>            Impl;
};

} // namespace tracecapture
} // namespace unreal
} // namespace blackbox
