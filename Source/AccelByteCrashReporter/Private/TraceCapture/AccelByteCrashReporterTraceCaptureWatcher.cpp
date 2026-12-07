// Copyright (c) 2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#include "TraceCapture/AccelByteCrashReporterTraceCaptureWatcher.h"
#include "TraceCapture/AccelByteCrashReporterTraceCapture.h" // BLACKBOX_TRACE_CAPTURE_SUPPORTED
#include "AccelByteCrashReporterLog.h"

#include "HAL/FileManager.h"
#include "Misc/Paths.h"

// Trace capture is a desktop-only (Windows/macOS/Linux) feature; on console and
// mobile this translation unit compiles to nothing. See AccelByteCrashReporterTraceCapture.h.
#if BLACKBOX_TRACE_CAPTURE_SUPPORTED

namespace blackbox {
namespace unreal {
namespace tracecapture {

namespace {

// Returns true when `Path` has a `.utrace` suffix (case-insensitive).
bool HasUtraceExtension(const FString& Path)
{
    return Path.EndsWith(TEXT(".utrace"), ESearchCase::IgnoreCase);
}

// IFileManager::IterateDirectoryStat callback collector.
class FUtraceCollector : public IPlatformFile::FDirectoryStatVisitor
{
public:
    TArray<TPair<FString, FFileStatData>> Found;

    virtual bool Visit(const TCHAR* FilenameOrDirectory, const FFileStatData& StatData) override
    {
        if (StatData.bIsDirectory) { return true; }
        const FString Filename(FilenameOrDirectory);
        if (HasUtraceExtension(Filename))
        {
            Found.Emplace(Filename, StatData);
        }
        return true;
    }
};

} // namespace

FTraceCaptureWatcher::FTraceCaptureWatcher() = default;

FTraceCaptureWatcher::~FTraceCaptureWatcher()
{
    Stop();
}

void FTraceCaptureWatcher::Start(const FString& InProfilingDirAbsPath,
                                 const FString& InAutoTraceFileRelPath,
                                 FOnTraceFileStable InOnStable)
{
    if (bRunning)
    {
        BBX_LOG_WARN(TEXT("TraceCapture: watcher already running; ignoring Start"));
        return;
    }

    ProfilingDir          = InProfilingDirAbsPath;
    AutoTraceFileRelPath  = InAutoTraceFileRelPath;
    OnStable              = InOnStable;
    bRunning              = true;
    bAutoSeen             = false;
    SeenFiles.Reset();

    // Ensure the directory exists; UE typically creates Saved/Profiling/ on
    // first .utrace write, but we pre-create it so the first poll finds an
    // existing directory rather than logging spurious errors.
    IFileManager::Get().MakeDirectory(*ProfilingDir, /*Tree=*/true);

    // Mark already-present `.utrace` files as emitted so only files that appear
    // AFTER start are candidates — otherwise a leftover from a prior session is
    // misclassified as `mid_session` and uploaded on the next launch.
    {
        FUtraceCollector InitialFiles;
        if (IFileManager::Get().IterateDirectoryStat(*ProfilingDir, InitialFiles))
        {
            const FDateTime Now = FDateTime::UtcNow();
            for (const TPair<FString, FFileStatData>& Entry : InitialFiles.Found)
            {
                FFileSnapshot& Snapshot  = SeenFiles.FindOrAdd(Entry.Key);
                Snapshot.SizeBytes       = Entry.Value.FileSize;
                Snapshot.ObservedAt      = Now;
                Snapshot.SizeStableSince = Now;
                Snapshot.bAlreadyEmitted = true;
                BBX_LOG_VERBOSE(TEXT("TraceCapture: ignoring pre-existing .utrace at watcher start: %s"), *Entry.Key);
            }
        }
    }

    TickerHandle = FTSTicker::GetCoreTicker().AddTicker(
        FTickerDelegate::CreateRaw(this, &FTraceCaptureWatcher::Tick),
        PollIntervalSeconds);

    BBX_LOG_INFO(TEXT("TraceCapture: watcher started on %s (auto=%s)"),
                 *ProfilingDir, *AutoTraceFileRelPath);
}

void FTraceCaptureWatcher::Stop()
{
    if (!bRunning) { return; }
    if (TickerHandle.IsValid())
    {
        FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
        TickerHandle.Reset();
    }
    bRunning = false;
    BBX_LOG_INFO(TEXT("TraceCapture: watcher stopped"));
}

bool FTraceCaptureWatcher::Tick(float /*DeltaTime*/)
{
    if (!bRunning) { return false; }

    PollOnce();
    return true;
}

void FTraceCaptureWatcher::PollOnce()
{
    FUtraceCollector Collector;
    if (!IFileManager::Get().IterateDirectoryStat(*ProfilingDir, Collector))
    {
        // Directory may not exist yet on first poll — this is not an error.
        return;
    }

    for (const TPair<FString, FFileStatData>& Entry : Collector.Found)
    {
        const FString& AbsPath = Entry.Key;
        const FFileStatData& Stat = Entry.Value;

        FFileSnapshot& Snapshot = SeenFiles.FindOrAdd(AbsPath);
        const FDateTime Now = FDateTime::UtcNow();

        if (Snapshot.SizeBytes == 0 && Snapshot.ObservedAt == FDateTime(0))
        {
            // First sighting.
            Snapshot.SizeBytes       = Stat.FileSize;
            Snapshot.ObservedAt      = Now;
            Snapshot.SizeStableSince = Now;
            continue;
        }

        if (Stat.FileSize != Snapshot.SizeBytes)
        {
            if (Stat.FileSize > Snapshot.SizeBytes)
            {
                // A growing file is being written this session — the signal that
                // separates a live capture from a static prior-session leftover.
                Snapshot.bGrewSinceStart = true;
            }
            Snapshot.SizeBytes       = Stat.FileSize;
            Snapshot.SizeStableSince = Now;
        }
        Snapshot.ObservedAt = Now;

        EmitIfStable(AbsPath, Snapshot);
    }
}

bool FTraceCaptureWatcher::MatchesAutoPath(const FString& AbsPath) const
{
    if (AutoTraceFileRelPath.IsEmpty())
    {
        return false;
    }
    return AbsPath.Replace(TEXT("\\"), TEXT("/")).EndsWith(AutoTraceFileRelPath, ESearchCase::IgnoreCase);
}

TArray<FString> FTraceCaptureWatcher::GetLiveUnfinalizedTraces() const
{
    TArray<FString> Result;
    for (const TPair<FString, FFileSnapshot>& Pair : SeenFiles)
    {
        const FFileSnapshot& Snapshot = Pair.Value;
        if (!Snapshot.bGrewSinceStart) { continue; } // static → leftover / irrelevant
        if (Snapshot.bEmittedStable)   { continue; } // already uploaded as a completed capture
        if (Snapshot.SizeBytes <= 0)   { continue; }
        if (MatchesAutoPath(Pair.Key)) { continue; } // Hub handoff already covers the auto trace
        Result.Add(Pair.Key);
    }
    return Result;
}

void FTraceCaptureWatcher::EmitIfStable(const FString& AbsPath, FFileSnapshot& Snapshot)
{
    if (Snapshot.bAlreadyEmitted) { return; }
    if (Snapshot.SizeBytes <= 0)  { return; }

    const FTimespan Stable = FDateTime::UtcNow() - Snapshot.SizeStableSince;
    if (Stable.GetTotalSeconds() < StableForSeconds) { return; }

    FDetectedTrace Detected;
    Detected.AbsolutePath   = AbsPath;
    Detected.FileSizeBytes  = Snapshot.SizeBytes;
    Detected.DetectedAt     = FDateTime::UtcNow();

    // Tag rule (S2-SDK-1): first stable file matching the auto-launch path
    // is Auto; everything after is MidSession.
    if (MatchesAutoPath(AbsPath) && !bAutoSeen)
    {
        Detected.CaptureType = ETraceCaptureType::Auto;
        bAutoSeen = true;
    }
    else
    {
        Detected.CaptureType = ETraceCaptureType::MidSession;
    }

    Snapshot.bAlreadyEmitted = true;
    Snapshot.bEmittedStable  = true;

    BBX_LOG_INFO(TEXT("TraceCapture: detected stable .utrace (%lld bytes, type=%s) at %s"),
                 Detected.FileSizeBytes,
                 Detected.CaptureType == ETraceCaptureType::Auto ? TEXT("auto") : TEXT("mid_session"),
                 *AbsPath);

    // Responsibility split: the SDK only uploads mid-session captures. The auto
    // (`-tracefile=`) trace is uploaded by the ADT Hub after process exit/crash
    // (it is only flushed then), so do not emit it to the upload callback.
    if (Detected.CaptureType == ETraceCaptureType::Auto)
    {
        BBX_LOG_INFO(TEXT("TraceCapture: auto trace will be uploaded by the Hub on exit; not uploading from SDK"));
        return;
    }

    if (OnStable.IsBound())
    {
        OnStable.Execute(Detected);
    }
}

} // namespace tracecapture
} // namespace unreal
} // namespace blackbox

#endif // BLACKBOX_TRACE_CAPTURE_SUPPORTED
