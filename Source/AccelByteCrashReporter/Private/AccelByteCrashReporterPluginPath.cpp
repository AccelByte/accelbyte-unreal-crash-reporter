// Copyright (c) 2019-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#include "AccelByteCrashReporterPluginPath.h"

#include "Interfaces/IPluginManager.h"

FString AccelByteCrashReporterPluginBaseDir()
{
    const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("AccelByteCrashReporter"));
    if (Plugin.IsValid())
    {
        return Plugin->GetBaseDir();
    }

    return FString();
}

// Win64 only; keep in sync with GetHelperDirPath() in AccelByteCrashReporter_Win64.Build.cs.
const TCHAR* AccelByteCrashReporterHelperRelativePath()
{
    return TEXT("Binaries/ThirdParty/AccelByteCrashReporter/Win64/accelbyte_crashreporter_helper.exe");
}

bool AccelByteCrashReporterIsInsideAccelByteSdkPlugin()
{
    return true;
}

bool AccelByteCrashReporterIsAdtV1Enabled()
{
    const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("BlackBoxSDK")); // rename_plugin: keep
    return Plugin.IsValid() && Plugin->IsEnabled();
}
