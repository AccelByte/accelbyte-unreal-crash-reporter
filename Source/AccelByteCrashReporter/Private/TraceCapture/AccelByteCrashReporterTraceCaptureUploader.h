// Copyright (c) 2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#pragma once

#include "CoreMinimal.h"
#include "TraceCapture/AccelByteCrashReporterTraceCapture.h"
#include "AccelByteCrashReporterTraceCaptureWatcher.h" // for FDetectedTrace / ETraceCaptureType

namespace blackbox {
namespace unreal {
namespace tracecapture {

// Reason strings reported through the heartbeat endpoint (S1-SDK-5).
// These mirror the allowed state values in the tech-spec §6.2:
//   uploading | initiated | failed_init | disk_full | offline | auth_failed
namespace HeartbeatState
{
    extern const TCHAR* const Uploading;
    extern const TCHAR* const Initiated;
    extern const TCHAR* const FailedInit;
    extern const TCHAR* const DiskFull;
    extern const TCHAR* const Offline;
    extern const TCHAR* const AuthFailed;
}

// In-flight upload state for one trace (init → sign → upload → finalize). Held in
// memory for the duration of the upload; it is not persisted, so an upload does
// not resume across a process restart — a crash mid-upload re-uploads from scratch
// on the next run.
struct FUploadSidecar
{
    FString  TraceId;
    FString  UploadId;
    FString  FileSha256;
    int64    FileSizeBytes  = 0;
    int32    PartSizeBytes  = 0;
    FString  Mode;            // "single" | "multipart"
    // For multipart: completed parts: part_number -> etag
    TMap<int32, FString> CompletedParts;
};

// Coordinates init -> sign-parts -> upload -> finalize for one trace file.
//
// Public surface is intentionally tiny: BeginUpload() and Tick(). Tick() is
// expected to be called on the game thread by FAccelByteCrashReporterTraceCapture; HTTP
// callbacks fire on the same thread thanks to FHttpModule's per-request
// dispatcher (matches AccelByteCrashReporterHelperInstaller pattern).
class FTraceCaptureUploader
{
public:
    explicit FTraceCaptureUploader(const FTraceCaptureBootstrap& InBootstrap);
    ~FTraceCaptureUploader();

    // Begin upload for the detected trace. If the SessionId is not yet known (see
    // SetSessionId) the trace is held in PendingTraces and flushed once the
    // SessionId arrives — init must never POST with an empty session id.
    void BeginUpload(const FDetectedTrace& Detected);

    // Supply the server-assigned SessionId once it is known. Updates the
    // bootstrap used for every subsequent request and flushes any traces that
    // were detected before the session existed. Idempotent; ignores empty.
    void SetSessionId(const FString& SessionId);

    // Called every frame from the coordinator to advance state machines for
    // any in-flight uploads.
    void Tick(float DeltaSeconds);

private:
    class FInFlight;

    void OnComplete(FInFlight& Job);
    void OnHardFailure(FInFlight& Job, const FString& Reason);

    FTraceCaptureBootstrap                Bootstrap;
    TArray<TSharedRef<FInFlight>>         Jobs;
    // Traces detected before the SessionId is known. Flushed by SetSessionId().
    TArray<FDetectedTrace>                PendingTraces;

    static constexpr int64 SinglePutThresholdBytes = 100LL * 1024LL * 1024LL;   // 100 MB
    static constexpr int32 MultipartPartSizeBytes  = 16  * 1024 * 1024;         // 16 MB
    static constexpr int32 MaxConcurrentParts      = 4;
};

} // namespace tracecapture
} // namespace unreal
} // namespace blackbox
