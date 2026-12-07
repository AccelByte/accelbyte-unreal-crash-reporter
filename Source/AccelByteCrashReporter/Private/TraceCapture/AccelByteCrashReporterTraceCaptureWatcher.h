// Copyright (c) 2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"

namespace blackbox {
namespace unreal {
namespace tracecapture {

// `capture_type` discriminator on detected trace files (mirrors the BE enum
// in Story 1 / 2 contracts).
enum class ETraceCaptureType : uint8
{
    Auto,
    MidSession,
};

struct FDetectedTrace
{
    FString          AbsolutePath;
    int64            FileSizeBytes = 0;
    FDateTime        DetectedAt;
    ETraceCaptureType CaptureType = ETraceCaptureType::Auto;
};

// Callback invoked when a `.utrace` file has been stable for the
// `StableForSeconds` window and is therefore eligible for upload.
DECLARE_DELEGATE_OneParam(FOnTraceFileStable, const FDetectedTrace& /*Detected*/);

// File watcher for Saved/Profiling/ (S1-SDK-2, S2-SDK-1).
//
// Polling cadence: every 2s during the session. Files are not emitted until
// their on-disk size has been stable for `StableForSeconds` (default 3s) —
// this avoids picking up partial writes from a still-running `Trace.Stop`
// flush.
//
// Tagging rule for capture_type:
//   - The first stable file whose name matches the auto-launch `-tracefile=`
//     path is `Auto`.
//   - Every subsequent stable file is `MidSession` (S2-SDK-1).
//
// Responsibility split: only `MidSession` traces are emitted to the upload
// callback. The `Auto` (`-tracefile=`) trace is uploaded by the ADT Hub after
// the game process exits/crashes (it is only flushed to disk at that point),
// so the watcher classifies but does NOT emit it. There is therefore no
// post-session drain window — mid-session captures are complete and detected
// live during the run.
//
// IO is via `IFileManager::Get().IterateDirectoryStat` — cross-platform by
// construction (Owner Resp. rows 54, 67).
class FTraceCaptureWatcher
{
public:
    FTraceCaptureWatcher();
    ~FTraceCaptureWatcher();

    void Start(const FString& InProfilingDirAbsPath,
               const FString& InAutoTraceFileRelPath,
               FOnTraceFileStable InOnStable);

    void Stop();

    bool IsRunning() const { return bRunning; }

    // Absolute paths of files written this session that never went stable — e.g.
    // a studio `-trace=` full-session capture, which UE only flushes at process
    // exit. Excludes the auto `-tracefile=` trace (the Hub handoff already covers
    // it) and any file already emitted as a completed mid-session upload. The Hub
    // uploads exactly these on exit; a static pre-existing leftover never grows,
    // so it is not returned (keeps prior-session files from re-uploading).
    TArray<FString> GetLiveUnfinalizedTraces() const;

private:
    // Snapshot of a file seen during a poll cycle — used to detect "stable
    // size" by comparing snapshots between cycles.
    struct FFileSnapshot
    {
        int64     SizeBytes        = 0;
        FDateTime ObservedAt;
        FDateTime SizeStableSince;
        bool      bAlreadyEmitted  = false;
        // Size increased on a later poll → the file is being written this
        // session (distinguishes a live capture from a static leftover).
        bool      bGrewSinceStart  = false;
        // Handed to the uploader / classified as a completed stable file.
        bool      bEmittedStable   = false;
    };

    bool Tick(float DeltaTime);
    void PollOnce();
    void EmitIfStable(const FString& AbsPath, FFileSnapshot& Snapshot);
    bool MatchesAutoPath(const FString& AbsPath) const;

    FString             ProfilingDir;          // absolute path to Saved/Profiling/
    FString             AutoTraceFileRelPath;  // e.g. "Saved/Profiling/<sessionId>.utrace"
    FOnTraceFileStable  OnStable;

    FTSTicker::FDelegateHandle TickerHandle;

    TMap<FString, FFileSnapshot> SeenFiles;     // key = absolute path
    bool                         bAutoSeen     = false;
    bool                         bRunning      = false;

    static constexpr float PollIntervalSeconds = 2.0f;
    static constexpr float StableForSeconds    = 3.0f;
};

} // namespace tracecapture
} // namespace unreal
} // namespace blackbox
