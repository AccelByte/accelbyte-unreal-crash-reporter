// Copyright (c) 2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#include "TraceCapture/AccelByteCrashReporterTraceCaptureConfigClient.h"

#include "AccelByteCrashReporterLog.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HttpModule.h"
#include "HttpManager.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

// Trace capture is a desktop-only (Windows/macOS/Linux) feature; on console and
// mobile this translation unit compiles to nothing. See AccelByteCrashReporterTraceCapture.h.
#if BLACKBOX_TRACE_CAPTURE_SUPPORTED

namespace blackbox {
namespace unreal {
namespace tracecapture {

namespace {

// Lowercase a string in place (UE FString lacks a free-function helper).
FString ToLowerCopy(const FString& In)
{
    FString Out = In;
    Out.ToLowerInline();
    return Out;
}

bool ParseResponseBody(const FString& Body, FResolvedTraceCaptureConfig& OutConfig)
{
    TSharedPtr<FJsonObject> Root;
    const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Body);
    if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
    {
        return false;
    }

    const TSharedPtr<FJsonObject>* TraceCaptureObj = nullptr;
    if (!Root->TryGetObjectField(TEXT("trace_capture"), TraceCaptureObj) || !TraceCaptureObj || !(*TraceCaptureObj).IsValid())
    {
        // Block missing — treat as disabled but valid (server may simply have
        // not enabled trace capture for this track).
        OutConfig.bEnabled = false;
        OutConfig.bValid   = true;
        return true;
    }

    const TSharedPtr<FJsonObject>& TC = *TraceCaptureObj;
    TC->TryGetBoolField(TEXT("enabled"), OutConfig.bEnabled);
    TC->TryGetStringField(TEXT("source"), OutConfig.Source);

    int32 RetentionDays = 3;
    if (TC->TryGetNumberField(TEXT("retention_days"), RetentionDays))
    {
        OutConfig.RetentionDays = RetentionDays;
    }

    const TArray<TSharedPtr<FJsonValue>>* ChannelsArr = nullptr;
    if (TC->TryGetArrayField(TEXT("channels"), ChannelsArr) && ChannelsArr)
    {
        for (const TSharedPtr<FJsonValue>& Val : *ChannelsArr)
        {
            FString ChannelName;
            if (Val.IsValid() && Val->TryGetString(ChannelName) && !ChannelName.IsEmpty())
            {
                OutConfig.Channels.Add(ToLowerCopy(ChannelName));
            }
        }
    }

    OutConfig.bValid = true;
    return true;
}

} // namespace

FResolvedTraceCaptureConfig FTraceCaptureConfigClient::Fetch(const FTraceCaptureBootstrap& Bootstrap,
                                                              float TimeoutSeconds)
{
    FResolvedTraceCaptureConfig Result;

    // On network/timeout/parse failure, reuse the last-known-good config rather
    // than hard defaults so an intermittent hiccup doesn't drop trace capture.
    const auto LastKnownGood = [](const FResolvedTraceCaptureConfig& Def) -> FResolvedTraceCaptureConfig {
        FResolvedTraceCaptureConfig Fallback;
        if (LoadFromDisk(Fallback))
        {
            BBX_LOG_WARN(TEXT("TraceCapture: using last-known-good config (retention=%d, channels=%d) after fetch failure"),
                         Fallback.RetentionDays, Fallback.Channels.Num());
            return Fallback;
        }
        return Def;
    };

    if (Bootstrap.BaseUrl.IsEmpty() || Bootstrap.Namespace.IsEmpty() || Bootstrap.TrackId.IsEmpty())
    {
        // No track (individual-build launch) — capture is off; do NOT fall back.
        BBX_LOG_WARN(TEXT("TraceCapture: missing bootstrap (base_url/namespace/track_id); skipping config fetch"));
        return Result;
    }

    const FString Url = FString::Printf(
        TEXT("%s/channel/public/namespaces/%s/tracks/%s"),
        *Bootstrap.BaseUrl,
        *Bootstrap.Namespace,
        *Bootstrap.TrackId);

    TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
    Request->SetURL(Url);
    Request->SetVerb(TEXT("GET"));
    Request->SetHeader(TEXT("Accept"), TEXT("application/json"));
    if (!Bootstrap.ApiKey.IsEmpty())
    {
        // Per-game apikey filter (pkg/apikey/filter.go) — header name matches
        // existing AccelByteCrashReporter HTTP usage.
        Request->SetHeader(TEXT("Authorization"), FString::Printf(TEXT("Bearer %s"), *Bootstrap.ApiKey));
    }
    Request->SetTimeout(TimeoutSeconds);

    if (!Request->ProcessRequest())
    {
        BBX_LOG_WARN(TEXT("TraceCapture: failed to dispatch resolved-config request to %s"), *Url);
        return LastKnownGood(Result);
    }

    // Block until the request completes. Startup runs before the engine main
    // loop, so this pump is short-lived and does not stall gameplay.
    const double StartTime = FPlatformTime::Seconds();
    while (Request->GetStatus() != EHttpRequestStatus::Succeeded &&
           Request->GetStatus() != EHttpRequestStatus::Failed)
    {
        if (FPlatformTime::Seconds() - StartTime > TimeoutSeconds)
        {
            BBX_LOG_WARN(TEXT("TraceCapture: config fetch timed out after %.1fs"), TimeoutSeconds);
            Request->CancelRequest();
            return LastKnownGood(Result);
        }
        FHttpModule::Get().GetHttpManager().Tick(0.0f);
        FPlatformProcess::Sleep(0.05f);
    }

    const FHttpResponsePtr Response = Request->GetResponse();
    if (!Response.IsValid())
    {
        BBX_LOG_WARN(TEXT("TraceCapture: null response from %s"), *Url);
        return LastKnownGood(Result);
    }

    const int32 Status = Response->GetResponseCode();
    if (Status < 200 || Status >= 300)
    {
        BBX_LOG_WARN(TEXT("TraceCapture: non-2xx (%d) from resolved-config endpoint"), Status);
        return LastKnownGood(Result);
    }

    if (!ParseResponseBody(Response->GetContentAsString(), Result))
    {
        BBX_LOG_WARN(TEXT("TraceCapture: failed to parse resolved-config response"));
        return LastKnownGood(Result);
    }

    BBX_LOG_INFO(TEXT("TraceCapture: resolved config — enabled=%s, channels=%d, retention_days=%d, source=%s"),
                 Result.bEnabled ? TEXT("true") : TEXT("false"),
                 Result.Channels.Num(), Result.RetentionDays, *Result.Source);

    PersistToDisk(Result);
    return Result;
}

void FTraceCaptureConfigClient::PersistToDisk(const FResolvedTraceCaptureConfig& Config)
{
    const FString OutPath = FPaths::Combine(FPaths::ProjectConfigDir(), TEXT("AccelByteCrashReporterTraceCapture.json"));

    TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
    Root->SetBoolField(TEXT("enabled"), Config.bEnabled);
    Root->SetNumberField(TEXT("retention_days"), Config.RetentionDays);
    Root->SetStringField(TEXT("source"), Config.Source);

    TArray<TSharedPtr<FJsonValue>> ChannelsJson;
    ChannelsJson.Reserve(Config.Channels.Num());
    for (const FString& Channel : Config.Channels)
    {
        ChannelsJson.Add(MakeShared<FJsonValueString>(Channel));
    }
    Root->SetArrayField(TEXT("channels"), ChannelsJson);

    FString Serialized;
    const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Serialized);
    if (!FJsonSerializer::Serialize(Root, Writer))
    {
        BBX_LOG_WARN(TEXT("TraceCapture: failed to serialise resolved config for persistence"));
        return;
    }

    if (!FFileHelper::SaveStringToFile(Serialized, *OutPath,
            FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM,
            &IFileManager::Get()))
    {
        BBX_LOG_WARN(TEXT("TraceCapture: failed to persist resolved config to %s"), *OutPath);
    }
}

bool FTraceCaptureConfigClient::LoadFromDisk(FResolvedTraceCaptureConfig& Out)
{
    const FString Path = FPaths::Combine(FPaths::ProjectConfigDir(), TEXT("AccelByteCrashReporterTraceCapture.json"));
    FString Body;
    if (!FFileHelper::LoadFileToString(Body, *Path))
    {
        return false;
    }

    TSharedPtr<FJsonObject> Root;
    const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Body);
    if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
    {
        return false;
    }

    Root->TryGetBoolField(TEXT("enabled"), Out.bEnabled);
    int32 Retention = Out.RetentionDays;
    if (Root->TryGetNumberField(TEXT("retention_days"), Retention))
    {
        Out.RetentionDays = Retention;
    }
    Root->TryGetStringField(TEXT("source"), Out.Source);

    const TArray<TSharedPtr<FJsonValue>>* ChannelsArr = nullptr;
    if (Root->TryGetArrayField(TEXT("channels"), ChannelsArr) && ChannelsArr)
    {
        for (const TSharedPtr<FJsonValue>& Val : *ChannelsArr)
        {
            FString ChannelName;
            if (Val.IsValid() && Val->TryGetString(ChannelName) && !ChannelName.IsEmpty())
            {
                Out.Channels.Add(ChannelName);
            }
        }
    }

    Out.bValid = true;
    return true;
}

} // namespace tracecapture
} // namespace unreal
} // namespace blackbox

#endif // BLACKBOX_TRACE_CAPTURE_SUPPORTED
