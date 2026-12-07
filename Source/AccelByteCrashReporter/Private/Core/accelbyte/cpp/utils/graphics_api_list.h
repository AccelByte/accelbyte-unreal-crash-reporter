// Copyright (c) 2020-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.
#pragma once
#include <cstdint>

namespace blackbox {
enum class graphics_api : uint8_t { DX11, DX12, OPENGLES2, OPENGLES3, VULKAN, NULL_IMPL };
}
