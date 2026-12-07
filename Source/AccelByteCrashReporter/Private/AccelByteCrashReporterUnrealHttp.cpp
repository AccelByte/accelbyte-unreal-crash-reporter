// Copyright (c) 2021-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#include "AccelByteCrashReporterCommon.h"
#if BLACKBOX_UE_PS5 || BLACKBOX_UE_PS4
#    include "AccelByteCrashReporterUnrealHttp.h"
#    include <mutex>
#    include "Http.h"
#    include "Modules/ModuleManager.h"

#    include "AccelByteCrashReporterLog.h"

namespace bbxu = blackbox::unreal;

bool bbxu::sdk_http_impl::add_request(
    uint32_t idx,
    uint64_t id,
    const char* method,
    const char* url,
    const char** header_keys,
    const char** header_values,
    size_t header_count,
    const char* body)
{
    bbxu::binder_request request;
    request.idx = idx;
    request.id = id;
    request.method = method ? method : "";
    request.url = url ? url : "";
    request.body = body ? body : "";
    for (size_t i = 0; i < header_count; i++) {
        request.headers[header_keys[i]] = header_values[i];
    }
    {
        std::unique_lock<std::mutex> lock(request_mutex);
        requests.push_back(request);
    }

    return true;
}

size_t bbxu::sdk_http_impl::fire_requests()
{
    size_t requests_fired = 0;
    TArray<FHttpRequestPtr> pending;

    {
        std::unique_lock<std::mutex> lock(request_mutex);
        for (auto& request : requests) {
            if (request.fired) {
                continue;
            }

            pending.Add(make_request(request));
        }
    }

    for (auto& HttpRequest : pending) {
        if (HttpRequest->ProcessRequest()) {
            requests_fired++;
        }
    }

    return requests_fired;
}

bool bbxu::sdk_http_impl::remove_request(uint64_t id)
{
    std::unique_lock<std::mutex> lock(request_mutex);
    auto itr = std::find_if(
        std::begin(requests), std::end(requests), [&](const bbxu::binder_request& req) { return req.id == id; });

    if (itr != requests.end()) {
        requests.erase(itr);
        return true;
    }
    else {
        return false;
    }
}

FHttpRequestPtr bbxu::sdk_http_impl::make_request(bbxu::binder_request& request)
{
    auto HttpRequest = FHttpModule::Get().CreateRequest();

    // Note: This is required so that the lambda below will not try and copy the request object that will be
    // uninitialized by call time
    uint64 request_id = request.id;

    // Construct http request
    HttpRequest->OnProcessRequestComplete().BindLambda(
        [this, request_id](FHttpRequestPtr Request, FHttpResponsePtr Response, bool Successful) {
            std::unique_lock<std::mutex> lock(request_mutex);
            auto itr = std::find_if(requests.begin(), requests.end(), [request_id](const bbxu::binder_request& req) {
                return req.id == request_id;
            });

            if (itr == requests.end()) {
                return;
            }

            if (!Successful || !Response.IsValid()) {
                itr->done = true;
                has_finished = true;

                return;
            }
            else {
                itr->status = Response->GetResponseCode();
                itr->resp_body = std::string(TCHAR_TO_UTF8(*Response->GetContentAsString()));
                itr->error_code = 0; // UE doesn't seem to have any way to get an underlying error code

                for (auto& header : Response->GetAllHeaders()) {
                    auto header_pair = get_header_as_pair(header);
                    itr->resp_headers.insert(header_pair);
                }

                itr->done = true;

                has_finished = true;
            }
        });

    TArray<uint8> BodyArr;

    for (char& byte : request.body) { BodyArr.Push(byte); }

    HttpRequest->SetURL(FString(request.url.c_str()));
    HttpRequest->SetVerb(FString(request.method.c_str()));
    HttpRequest->SetContent(BodyArr);

    for (auto& header : request.headers) {
        HttpRequest->SetHeader(FString(header.first.c_str()), FString(header.second.c_str()));
    }

    request.fired = true;

    // clear it so we don't OOM for crashbin upload
    request.body.clear();

    return HttpRequest;
}

std::pair<std::string, std::string> bbxu::sdk_http_impl::get_header_as_pair(FString& header)
{
    size_t colon_pos = header.Find(":");

    FString field = header.Mid(0, colon_pos).TrimStartAndEnd();
    FString value = header.Mid(colon_pos + 1).TrimStartAndEnd();

    return std::make_pair(std::string(TCHAR_TO_UTF8(*field)), std::string(TCHAR_TO_UTF8(*value)));
}

#endif