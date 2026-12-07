// Copyright (c) 2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#if WITH_EDITOR

#include "AccelByteCrashReporterHelperInstaller.h"
#include "AccelByteCrashReporterLog.h"
#include "AccelByteCrashReporterPluginPath.h"

#include "CoreMinimal.h"
#include "HAL/PlatformFilemanager.h"
#include "Misc/Paths.h"

// The helper ships inside the plugin zip; nothing is downloaded any more.
void RunAccelByteCrashReporterHelperInstaller(FOnAccelByteCrashReporterInstallerFinished OnFinished)
{
#if PLATFORM_WINDOWS
    const FString CrashHelperPath =
        FPaths::Combine(AccelByteCrashReporterPluginBaseDir(), AccelByteCrashReporterHelperRelativePath());
    if (!FPlatformFileManager::Get().GetPlatformFile().FileExists(*CrashHelperPath))
    {
        UE_LOG(LogAccelByteCrashReporter, Warning, TEXT("Crash helper not found at %s; FPS drop video is off"), *CrashHelperPath);
    }
#endif
    OnFinished.ExecuteIfBound(true);
}

#endif // WITH_EDITOR
