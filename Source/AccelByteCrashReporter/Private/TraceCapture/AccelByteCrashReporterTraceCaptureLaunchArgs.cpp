// Copyright (c) 2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#include "TraceCapture/AccelByteCrashReporterTraceCaptureLaunchArgs.h"
#include "TraceCapture/AccelByteCrashReporterTraceCapture.h" // BLACKBOX_TRACE_CAPTURE_SUPPORTED

#include "AccelByteCrashReporterLog.h"
#include "Misc/CommandLine.h"
#include "Misc/DateTime.h"
#include "Misc/Paths.h"
#include "ProfilingDebugging/TraceAuxiliary.h"

// Trace capture is a desktop-only (Windows/macOS/Linux) feature; on console and
// mobile this translation unit compiles to nothing. See AccelByteCrashReporterTraceCapture.h.
#if BLACKBOX_TRACE_CAPTURE_SUPPORTED

namespace blackbox {
namespace unreal {
namespace tracecapture {

namespace {

// Case-insensitive contains for command-line flag detection.
bool CommandLineHasFlag(const FString& Cmd, const TCHAR* Flag)
{
    return Cmd.Contains(Flag, ESearchCase::IgnoreCase);
}

} // namespace

FString FTraceCaptureLaunchArgs::AutoTraceFileRelativePath(const FString& /*SessionId*/)
{
    // Per the launch-arg decision: the SessionId is server-assigned and async,
    // so it is NOT known when launch args must be set. The auto tracefile name
    // is therefore session-independent — a UTC timestamp captured once per
    // process so that the `-tracefile=` arg and the watcher's "auto" match key
    // resolve to the same path. The file is associated to the session later
    // (at upload/init time) via the uploader's SetSessionId path.
    //
    // Relative path used by `-tracefile=` and matched by the watcher in
    // Saved/Profiling/. Keep separator as forward-slash for Unreal arg parsing
    // consistency across Win/Mac/Linux.
    static const FString CachedRelPath = FString::Printf(
        TEXT("Saved/Profiling/adt-%s.utrace"),
        *FDateTime::UtcNow().ToString(TEXT("%Y%m%d-%H%M%S")));
    return CachedRelPath;
}

FString FTraceCaptureLaunchArgs::ComputeArgsToAppend(const FResolvedTraceCaptureConfig& Config,
                                                    const FString& SessionId,
                                                    const FString& ExistingCommandLine)
{
    if (!Config.bValid || !Config.bEnabled)
    {
        return FString();
    }
    if (Config.Channels.Num() == 0)
    {
        BBX_LOG_WARN(TEXT("TraceCapture: enabled but no channels resolved; not injecting -trace"));
        return FString();
    }
    // Note: SessionId is intentionally NOT required here. The auto tracefile
    // name is session-independent (see AutoTraceFileRelativePath) because the
    // session id is not yet known when launch args are set.

    FString Args;

    if (!CommandLineHasFlag(ExistingCommandLine, TEXT("-trace=")))
    {
        // S4-SDK-1: channel list is lowercased and comma-joined. The channel
        // list is already lowercased by FTraceCaptureConfigClient, but we
        // defensively lower again here so this helper is independently safe.
        TArray<FString> Lowered;
        Lowered.Reserve(Config.Channels.Num());
        for (const FString& C : Config.Channels)
        {
            FString L = C; L.ToLowerInline();
            Lowered.Add(MoveTemp(L));
        }
        Args += FString::Printf(TEXT(" -trace=%s"), *FString::Join(Lowered, TEXT(",")));
    }
    else
    {
        BBX_LOG_INFO(TEXT("TraceCapture: studio already set -trace=; skipping injection"));
    }

    if (!CommandLineHasFlag(ExistingCommandLine, TEXT("-tracefile=")))
    {
        Args += FString::Printf(TEXT(" -tracefile=%s"), *AutoTraceFileRelativePath(SessionId));
    }
    else
    {
        BBX_LOG_INFO(TEXT("TraceCapture: studio already set -tracefile=; skipping injection"));
    }

    return Args;
}

void FTraceCaptureLaunchArgs::ApplyToCommandLine(const FResolvedTraceCaptureConfig& Config,
                                                 const FString& SessionId)
{
    if (!Config.bValid || !Config.bEnabled)
    {
        return;
    }
    if (Config.Channels.Num() == 0)
    {
        BBX_LOG_WARN(TEXT("TraceCapture: enabled but no channels resolved; not starting trace"));
        return;
    }

    const FString Existing = FString(FCommandLine::Get());

    // Append the args too — harmless, keeps -tracefile visible to any tooling
    // and covers packaged launches where the studio passes them through.
    const FString ToAppend = ComputeArgsToAppend(Config, SessionId, Existing);
    if (!ToAppend.IsEmpty())
    {
        FCommandLine::Append(*ToAppend);
        BBX_LOG_INFO(TEXT("TraceCapture: appended launch args:%s"), *ToAppend);
    }

    // If the studio already passed -trace= on the real command line, UE's trace
    // auxiliary honoured it during engine PreInit — don't open a second
    // connection (Start() would no-op anyway, but skip for clarity).
    if (CommandLineHasFlag(Existing, TEXT("-trace=")))
    {
        BBX_LOG_INFO(TEXT("TraceCapture: studio -trace= already present; runtime start skipped"));
        return;
    }

    // Command-line args appended at StartupModule are too late for UE's trace
    // auxiliary (parsed in FEngineLoop::PreInit, before module load). Start the
    // trace at runtime instead so capture actually begins this session.
    TArray<FString> Lowered;
    Lowered.Reserve(Config.Channels.Num());
    for (const FString& C : Config.Channels)
    {
        FString L = C; L.ToLowerInline();
        Lowered.Add(MoveTemp(L));
    }
    const FString ChannelsCsv = FString::Join(Lowered, TEXT(","));

    const FString AbsTraceFile = FPaths::ConvertRelativePathToFull(
        FPaths::Combine(FPaths::ProjectDir(), AutoTraceFileRelativePath(SessionId)));

    FTraceAuxiliary::FOptions Opts;
    Opts.bTruncateFile = true;

    const bool bStarted = FTraceAuxiliary::Start(
        FTraceAuxiliary::EConnectionType::File,
        *AbsTraceFile,
        *ChannelsCsv,
        &Opts);

    if (bStarted)
    {
        BBX_LOG_INFO(TEXT("TraceCapture: started runtime trace -> %s (channels=%s)"),
                     *AbsTraceFile, *ChannelsCsv);
    }
    else
    {
        BBX_LOG_WARN(TEXT("TraceCapture: FTraceAuxiliary::Start returned false "
                          "(tracing disabled in this build, or already active)"));
    }
}

} // namespace tracecapture
} // namespace unreal
} // namespace blackbox

#endif // BLACKBOX_TRACE_CAPTURE_SUPPORTED
