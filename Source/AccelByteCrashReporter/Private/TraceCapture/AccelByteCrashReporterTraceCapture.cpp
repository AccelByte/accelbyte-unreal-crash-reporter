// Copyright (c) 2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#include "TraceCapture/AccelByteCrashReporterTraceCapture.h"

#include "AccelByteCrashReporterLog.h"
#include "TraceCapture/AccelByteCrashReporterTraceCaptureConfigClient.h"
#include "TraceCapture/AccelByteCrashReporterTraceCaptureLaunchArgs.h"
#include "AccelByteCrashReporterTraceCaptureWatcher.h"
#include "AccelByteCrashReporterTraceCaptureUploader.h"

#include "Containers/Ticker.h"
#include "CoreGlobals.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/OutputDevice.h"
#include "Misc/OutputDeviceRedirector.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "ProfilingDebugging/TraceAuxiliary.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Trace/Trace.h"

namespace blackbox {
namespace unreal {
namespace tracecapture {

#if BLACKBOX_TRACE_CAPTURE_SUPPORTED
namespace {

constexpr int32 HandoffSchemaVersion = 2;

FString HandoffSidecarPath()
{
    return FPaths::Combine(
        FPaths::ProjectSavedDir(),
        TEXT("Profiling"),
        TEXT(".adt-trace-state"),
        TEXT("handoff.json"));
}

TArray<FString> ParseManualTraceChannels()
{
    TArray<FString> Channels;
    FString TraceValue;
    if (FParse::Value(FCommandLine::Get(), TEXT("-trace="), TraceValue) && !TraceValue.IsEmpty())
    {
        TraceValue.ParseIntoArray(Channels, TEXT(","), /*CullEmpty=*/true);
        for (FString& Channel : Channels)
        {
            Channel.TrimStartAndEndInline();
            Channel.ToLowerInline();
        }
    }
    return Channels;
}

void WriteManualTracesToHandoff(const TArray<FString>& TracePaths, const TArray<FString>& Channels)
{
    if (TracePaths.Num() == 0)
    {
        return;
    }

    const FString Path = HandoffSidecarPath();
    FString Existing;
    if (!FFileHelper::LoadFileToString(Existing, *Path))
    {
        return;
    }

    TSharedPtr<FJsonObject> Root;
    const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Existing);
    if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
    {
        return;
    }

    TArray<TSharedPtr<FJsonValue>> ChannelValues;
    ChannelValues.Reserve(Channels.Num());
    for (const FString& Channel : Channels)
    {
        ChannelValues.Add(MakeShared<FJsonValueString>(Channel));
    }

    TArray<TSharedPtr<FJsonValue>> ManualTraces;
    ManualTraces.Reserve(TracePaths.Num());
    for (const FString& TracePath : TracePaths)
    {
        TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
        Entry->SetStringField(TEXT("path"), FPaths::ConvertRelativePathToFull(TracePath));
        Entry->SetStringField(TEXT("capture_type"), TEXT("auto"));
        Entry->SetArrayField(TEXT("channels"), ChannelValues);
        ManualTraces.Add(MakeShared<FJsonValueObject>(Entry));
    }

    Root->SetArrayField(TEXT("manual_traces"), ManualTraces);
    Root->SetNumberField(TEXT("schema_version"), HandoffSchemaVersion);

    FString Serialised;
    const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Serialised);
    if (FJsonSerializer::Serialize(Root.ToSharedRef(), Writer) &&
        FFileHelper::SaveStringToFile(Serialised, *Path,
            FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get()))
    {
        BBX_LOG_INFO(TEXT("TraceCapture: recorded %d manual trace(s) in Hub handoff"), TracePaths.Num());
    }
    else
    {
        BBX_LOG_WARN(TEXT("TraceCapture: failed to record manual traces in Hub handoff at %s"), *Path);
    }
}

void WriteHandoffSidecar(const FTraceCaptureBootstrap& Bootstrap,
                         const FResolvedTraceCaptureConfig& Config)
{
    // No auto trace to hand off to the Hub when the toggle is off and there is
    // no track, or when nothing requested capture (disabled and no `-trace=`).
    if (!Config.bEnabled && (Bootstrap.TrackId.IsEmpty() || Config.Channels.Num() == 0))
    {
        return;
    }

    const FString AutoRel = FTraceCaptureLaunchArgs::AutoTraceFileRelativePath(Bootstrap.SessionId);
    const FString AutoAbs = FPaths::ConvertRelativePathToFull(
        FPaths::Combine(FPaths::ProjectDir(), AutoRel));

    TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
    Root->SetNumberField(TEXT("schema_version"), HandoffSchemaVersion);
    Root->SetStringField(TEXT("namespace"),      Bootstrap.Namespace);
    Root->SetStringField(TEXT("session_id"),     Bootstrap.SessionId);
    Root->SetStringField(TEXT("track_id"),       Bootstrap.TrackId);
    Root->SetStringField(TEXT("base_url"),       Bootstrap.BaseUrl);
    Root->SetStringField(TEXT("auto_trace_file"), AutoAbs);

    TArray<TSharedPtr<FJsonValue>> ChannelValues;
    ChannelValues.Reserve(Config.Channels.Num());
    for (const FString& Channel : Config.Channels)
    {
        ChannelValues.Add(MakeShared<FJsonValueString>(Channel));
    }
    Root->SetArrayField(TEXT("channels"), ChannelValues);

    Root->SetStringField(TEXT("platform"),       Bootstrap.Platform);
    Root->SetStringField(TEXT("engine_version"), Bootstrap.EngineVersion);
    Root->SetStringField(TEXT("sdk_version"),    Bootstrap.SdkVersion);
    Root->SetStringField(TEXT("capture_type"),   TEXT("auto"));
    Root->SetStringField(TEXT("trace_started_at"), Bootstrap.TraceStartedAtIso);
    Root->SetNumberField(TEXT("retention_days"), Config.RetentionDays);

    FString Serialised;
    const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Serialised);
    if (!FJsonSerializer::Serialize(Root, Writer))
    {
        BBX_LOG_WARN(TEXT("TraceCapture: failed to serialise Hub handoff sidecar"));
        return;
    }

    const FString Path = HandoffSidecarPath();
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), /*Tree=*/true);
    if (FFileHelper::SaveStringToFile(Serialised, *Path,
            FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get()))
    {
        BBX_LOG_INFO(TEXT("TraceCapture: wrote Hub handoff sidecar for auto trace at %s"), *AutoAbs);
    }
    else
    {
        BBX_LOG_WARN(TEXT("TraceCapture: failed to write Hub handoff sidecar at %s"), *Path);
    }
}

void EnsureFileTraceToAutoPath(const FString& SessionId, const TArray<FString>& Channels, bool bStudioChoseDestination)
{
    if (Channels.Num() == 0)
    {
        return; // no channels resolved and none set via -trace=
    }
    if (UE::Trace::IsTracing())
    {
        return; // a file/network trace is already active (enabled path, or studio -tracehost=)
    }
    if (bStudioChoseDestination)
    {
        return; // studio set its own -tracefile=/-tracehost= — leave it alone
    }

    const FString ChannelsCsv = FString::Join(Channels, TEXT(","));
    const FString AutoAbs = FPaths::ConvertRelativePathToFull(
        FPaths::Combine(FPaths::ProjectDir(), FTraceCaptureLaunchArgs::AutoTraceFileRelativePath(SessionId)));

    // Stop the PreInit memory trace (no-op if none), then write to the file.
    FTraceAuxiliary::Stop();
    FTraceAuxiliary::FOptions Opts;
    Opts.bTruncateFile = true;
    if (FTraceAuxiliary::Start(FTraceAuxiliary::EConnectionType::File, *AutoAbs, *ChannelsCsv, &Opts))
    {
        BBX_LOG_INFO(TEXT("TraceCapture: writing trace to file %s (channels=%s) so the Hub can upload it at exit"),
                     *AutoAbs, *ChannelsCsv);
    }
    else
    {
        BBX_LOG_WARN(TEXT("TraceCapture: failed to start file trace at %s"), *AutoAbs);
    }
}

class FTraceConflictWarner : public FOutputDevice
{
public:
    virtual void Serialize(const TCHAR* Message, ELogVerbosity::Type Verbosity, const FName& /*Category*/) override
    {
        if (bHandling || Verbosity > ELogVerbosity::Warning || !Message) { return; }
        if (!FCString::Stristr(Message, TEXT("Already tracing"))) { return; }

        // Debounce: a burst of retries shouldn't spam the log.
        const double Now = FPlatformTime::Seconds();
        if (Now - LastWarnedSeconds < 5.0) { return; }
        LastWarnedSeconds = Now;

        bHandling = true; // guard against re-entry from our own log line below
        BBX_LOG_WARN(TEXT("TraceCapture: a trace is already active, so 'Trace.Start'/'Trace.File' was ignored. "
                          "To capture a mid-session trace, run 'Trace.SnapshotFile <name>' instead."));
        bHandling = false;
    }

private:
    bool   bHandling         = false;
    double LastWarnedSeconds = 0.0;
};

} // namespace
#endif // BLACKBOX_TRACE_CAPTURE_SUPPORTED

#if BLACKBOX_TRACE_CAPTURE_SUPPORTED
class FAccelByteCrashReporterTraceCapture::FImpl
{
public:
    explicit FImpl(const FTraceCaptureBootstrap& Bootstrap)
        : Uploader(Bootstrap) {}

    FTraceCaptureWatcher       Watcher;
    FTraceCaptureUploader      Uploader;
    FTSTicker::FDelegateHandle UploaderTickerHandle;
    // Log sink that guides testers to Trace.SnapshotFile on a trace conflict.
    TUniquePtr<FOutputDevice>  ConflictWarner;
};
#else
class FAccelByteCrashReporterTraceCapture::FImpl
{
};
#endif // BLACKBOX_TRACE_CAPTURE_SUPPORTED

FAccelByteCrashReporterTraceCapture& FAccelByteCrashReporterTraceCapture::Get()
{
    static FAccelByteCrashReporterTraceCapture Instance;
    return Instance;
}

void FAccelByteCrashReporterTraceCapture::Startup(const FTraceCaptureBootstrap& InBootstrap)
{
#if !BLACKBOX_TRACE_CAPTURE_SUPPORTED
    (void)InBootstrap;
    BBX_LOG_VERBOSE(TEXT("TraceCapture: platform not supported; skipping Startup"));
    return;
#else
    if (bStarted)
    {
        BBX_LOG_WARN(TEXT("TraceCapture: Startup() called twice; ignoring second call"));
        return;
    }
    Bootstrap = InBootstrap;

    ResolvedConfig = FTraceCaptureConfigClient::Fetch(Bootstrap);
    // Capture toggle off → the track's configured channels don't apply; only the
    // studio's own `-trace=` drives capture. Use those (empty if none) so the
    // handoff/upload reflect what the studio asked for, and so nothing is captured
    // when neither the toggle nor `-trace=` requested it.
    if (!ResolvedConfig.bEnabled)
    {
        ResolvedConfig.Channels = ParseManualTraceChannels();
    }

    // Hard master switch: only upload when the toggle is on or the studio asked
    // for a trace via `-trace=`. With neither, we upload nothing — including a
    // mid-session `Trace.SnapshotFile` the developer runs in-game.
    bCaptureActive = ResolvedConfig.bEnabled || ResolvedConfig.Channels.Num() > 0;

    Bootstrap.Channels = ResolvedConfig.Channels;
    Bootstrap.RetentionDays = ResolvedConfig.RetentionDays;
    Bootstrap.TraceStartedAtIso = FDateTime::UtcNow().ToIso8601();

    Impl = MakeUnique<FImpl>(Bootstrap);

    const FString OrigCmdLine = FCommandLine::Get();
    const bool bStudioChoseDestination =
        OrigCmdLine.Contains(TEXT("-tracefile="), ESearchCase::IgnoreCase) ||
        OrigCmdLine.Contains(TEXT("-tracehost"), ESearchCase::IgnoreCase);

    FTraceCaptureLaunchArgs::ApplyToCommandLine(ResolvedConfig, Bootstrap.SessionId);

    if (!Bootstrap.TrackId.IsEmpty())
    {
        EnsureFileTraceToAutoPath(Bootstrap.SessionId, ResolvedConfig.Channels, bStudioChoseDestination);
    }

    const FString ProfilingDirAbs =
        FPaths::ConvertRelativePathToFull(
            FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Profiling")));
    const FString AutoTraceRel =
        FTraceCaptureLaunchArgs::AutoTraceFileRelativePath(Bootstrap.SessionId);

    FTraceCaptureUploader* UploaderPtr = &Impl->Uploader;
    FOnTraceFileStable OnStable;
    // Leave the callback unbound when capture is inactive so the watcher detects
    // (and logs) mid-session files but never uploads them.
    if (bCaptureActive)
    {
        OnStable.BindLambda([UploaderPtr](const FDetectedTrace& Detected)
        {
            UploaderPtr->BeginUpload(Detected);
        });
    }

    Impl->Watcher.Start(ProfilingDirAbs, AutoTraceRel, OnStable);

    if (GLog)
    {
        Impl->ConflictWarner = MakeUnique<FTraceConflictWarner>();
        GLog->AddOutputDevice(Impl->ConflictWarner.Get());
    }

    Impl->UploaderTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
        FTickerDelegate::CreateLambda([UploaderPtr](float Dt)
        {
            UploaderPtr->Tick(Dt);
            return true;
        }),
        /*InDelay=*/1.0f);

    bStarted = true;

    if (!PendingSessionId.IsEmpty())
    {
        const FString Buffered = PendingSessionId;
        PendingSessionId.Reset();
        SetSessionId(Buffered);
    }
#endif
}

void FAccelByteCrashReporterTraceCapture::SetSessionId(const FString& SessionId)
{
#if !BLACKBOX_TRACE_CAPTURE_SUPPORTED
    (void)SessionId;
    return;
#else
    if (SessionId.IsEmpty())
    {
        return;
    }
    if (!bStarted || !Impl)
    {
        PendingSessionId = SessionId;
        BBX_LOG_VERBOSE(TEXT("TraceCapture: session id arrived before Startup completed; buffering"));
        return;
    }
    if (!Bootstrap.SessionId.IsEmpty())
    {
        // Idempotent: session id only ever set once per run.
        return;
    }
    Bootstrap.SessionId = SessionId;
    Impl->Uploader.SetSessionId(SessionId);

    WriteHandoffSidecar(Bootstrap, ResolvedConfig);
#endif
}

void FAccelByteCrashReporterTraceCapture::OnSessionEnd()
{
#if !BLACKBOX_TRACE_CAPTURE_SUPPORTED
    return;
#else
    if (!bStarted || !Impl) { return; }

    if (bCaptureActive)
    {
        WriteManualTracesToHandoff(Impl->Watcher.GetLiveUnfinalizedTraces(), ParseManualTraceChannels());
    }
    Impl->Watcher.Stop();
#endif
}

void FAccelByteCrashReporterTraceCapture::Shutdown()
{
#if !BLACKBOX_TRACE_CAPTURE_SUPPORTED
    return;
#else
    if (!bStarted) { return; }
    if (Impl)
    {
        Impl->Watcher.Stop();
        if (GLog && Impl->ConflictWarner)
        {
            GLog->RemoveOutputDevice(Impl->ConflictWarner.Get());
            Impl->ConflictWarner.Reset();
        }
        if (Impl->UploaderTickerHandle.IsValid())
        {
            FTSTicker::GetCoreTicker().RemoveTicker(Impl->UploaderTickerHandle);
            Impl->UploaderTickerHandle.Reset();
        }
        Impl.Reset();
    }
    bStarted = false;
#endif
}

} // namespace tracecapture
} // namespace unreal
} // namespace blackbox
