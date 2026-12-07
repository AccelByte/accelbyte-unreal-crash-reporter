// Copyright (c) 2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#include "AccelByteCrashReporterTraceCaptureHeartbeat.h"

#include "AccelByteCrashReporterLog.h"
#include "Dom/JsonObject.h"
#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

// Trace capture is a desktop-only (Windows/macOS/Linux) feature; on console and
// mobile this translation unit compiles to nothing. See AccelByteCrashReporterTraceCapture.h.
#if BLACKBOX_TRACE_CAPTURE_SUPPORTED

namespace blackbox {
namespace unreal {
namespace tracecapture {

void FTraceCaptureHeartbeat::Send(const FTraceCaptureBootstrap& Bootstrap,
                                  const FString& TraceId,
                                  const FString& State,
                                  const FString& Reason)
{
    if (Bootstrap.BaseUrl.IsEmpty() || Bootstrap.Namespace.IsEmpty() ||
        Bootstrap.SessionId.IsEmpty() || TraceId.IsEmpty())
    {
        // Heartbeat is best-effort; missing bootstrap is silently dropped to
        // avoid noisy logs during early failure paths (offline at launch).
        return;
    }

    const FString Url = FString::Printf(
        TEXT("%s/profiling/public/namespaces/%s/sessions/%s/traces/%s/heartbeat"),
        *Bootstrap.BaseUrl,
        *Bootstrap.Namespace,
        *Bootstrap.SessionId,
        *TraceId);

    TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
    Body->SetStringField(TEXT("state"), State);
    if (!Reason.IsEmpty())
    {
        Body->SetStringField(TEXT("reason"), Reason);
    }

    FString Serialised;
    const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Serialised);
    FJsonSerializer::Serialize(Body, Writer);

    TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
    Request->SetURL(Url);
    Request->SetVerb(TEXT("POST"));
    Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
    if (!Bootstrap.ApiKey.IsEmpty())
    {
        Request->SetHeader(TEXT("Authorization"), FString::Printf(TEXT("Bearer %s"), *Bootstrap.ApiKey));
    }
    Request->SetContentAsString(Serialised);

    // Fire-and-forget: bind a lambda that only logs, never retries.
    Request->OnProcessRequestComplete().BindLambda(
        [TraceId, State](FHttpRequestPtr /*Req*/, FHttpResponsePtr Response, bool bSuccess)
        {
            if (!bSuccess || !Response.IsValid())
            {
                BBX_LOG_VERBOSE(TEXT("TraceCapture: heartbeat (trace=%s, state=%s) drop — no response"),
                                *TraceId, *State);
                return;
            }
            BBX_LOG_VERBOSE(TEXT("TraceCapture: heartbeat (trace=%s, state=%s) -> %d"),
                            *TraceId, *State, Response->GetResponseCode());
        });

    Request->ProcessRequest();
}

} // namespace tracecapture
} // namespace unreal
} // namespace blackbox

#endif // BLACKBOX_TRACE_CAPTURE_SUPPORTED
