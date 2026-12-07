// Copyright (c) 2021-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#pragma once

#include "CoreMinimal.h"
#include "Interfaces/IHttpRequest.h"
#include "Core/accelbyte/cpp/blackbox_unreal_http.h"

namespace blackbox {
namespace unreal {
class sdk_http_impl : public unreal_http_caller {
public:
    bool add_request(
        uint32_t idx,
        uint64_t id,
        const char* method,
        const char* url,
        const char** header_keys,
        const char** header_values,
        size_t header_count,
        const char* body) override;

    size_t fire_requests();

    bool remove_request(uint64_t id);

private:
    FHttpRequestPtr make_request(binder_request& request);

    std::pair<std::string, std::string> get_header_as_pair(FString& header);

    bool has_finished = false;
};
} // namespace unreal
} // namespace blackbox