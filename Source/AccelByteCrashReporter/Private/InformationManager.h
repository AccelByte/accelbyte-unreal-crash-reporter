// Copyright (c) 2020-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#pragma once

#include "AccelByteCrashReporterCommon.h"
#include "CoreMinimal.h"
#include "Framework/Commands/InputChord.h"
#include "InputCoreTypes.h"

#include <string>

class APlayerController;

struct AccelByteCrashReporterCPUInformation {
    FString Model;
    uint64 Frequency;
};

struct AccelByteCrashReporterGPUInformation {
    FString Model;
    uint64 Frequency;
    uint64 MemoryAmount;
    uint64 MemoryFrequency;
    FString DriverVer;
};

struct AccelByteCrashReporterOSInformation {
    FString Name;
    FString Version;
    FString Architecture;
    FString RendererApi;
    FString Locale;
    FString Country;
    FString UserName;
    FString ComputerName;
};

struct AccelByteCrashReporterSDKInformation {
    FString BaseUrl;
    FString IamUrl;
    FString DownloadURL;
    FString LatestReleaseURL;
    FString BuildId;
    FString GameVersionId;
    FString ProjectId;
    FString Namespace;
    FString APIKey;
    FString ClientId;
    FString ClientSecret;
    FString CoreSDKConfigPath;
    FInputChord IssueReporterHotkey;
    FInputChord VideoRecordingHotkey;
    // Default-initialised on purpose. LoadSettings() only assigns IsEnable when
    // Config/AccelByteCrashReporter.ini exists and carries an Enable key; on every other path --
    // including the documented "AccelByteCrashReporter.ini isn't present, fallback to
    // DefaultEngine.ini" one -- it was read uninitialised, so whether the SDK came up
    // was undefined behaviour. Off is the safe answer: a project that has not opted in
    // stays quiet.
    bool IsEnable{false};
    bool EnableIssueReporter{false};
    bool EnableVideoReporter{false};
    bool IsRunningAsServer{false};
    bool IsLiveBuild = false;
    bool UseUnrealToCaptureScreenshot{false};
    bool IncludeGameLogInIssueReport{false};
    int32 VideoMaxDurationSec{0};
};

struct AccelByteCrashReporterConfigInformation {
    uint32 FPS;
    uint32 KPS;
    uint32 TotalRecordingSecond;
    FString SubtitleType;
    bool EnableCrashReporter;
    bool StoreDXDiag;
    bool StoreCrashVideo;
    bool EnableBasicProfiling;
    bool EnableCPUProfiling;
    bool EnableGPUProfiling;
    bool EnableMemoryProfiling;
};

struct AccelByteCrashReporterProcessInformation {
    uint32 PID;
    FString AccelByteCrashReporterHelperPath;
    FString AccelByteCrashReporterHelperLogAlternativePath;
    FString AccelByteCrashReporterIssueReporterPath;
    FString CrashFolder;
    FString CrashGUID;
    FString LogSourceFilePath;
};

struct AccelByteCrashReporterUserInformation {
    FString IAMUserId;
    FString PlaytestId;
    FString DeviceId;
};

struct AccelByteCrashReporterInputInformation {
    TArray<TPair<FString, FKey>> ActionKeyPair;
};

class FAccelByteCrashReporterInfoManager {
public:
    FAccelByteCrashReporterInfoManager();
    ~FAccelByteCrashReporterInfoManager();

    AccelByteCrashReporterInputInformation& GetKeyInformation();
    void SetupKeyInformation(APlayerController* PlayerCtrl);
    bool IsKeyInformationPresent();
    void ResetKeyInformation();

    AccelByteCrashReporterCPUInformation& GetCPUInformation();
    void SetCPUInformation(const AccelByteCrashReporterCPUInformation& CPUInfo_);

    AccelByteCrashReporterGPUInformation& GetGPUInformation();
    void SetGPUInformation(const AccelByteCrashReporterGPUInformation& GPUInfo_);

    AccelByteCrashReporterOSInformation& GetOSInformation();
    void SetOSInformation(const AccelByteCrashReporterOSInformation& OSInfo_);

    AccelByteCrashReporterConfigInformation GetConfigInformation();

    AccelByteCrashReporterSDKInformation GetSDKInformation();
    void SetSDKInformation(const AccelByteCrashReporterSDKInformation& SDKInfo);

    AccelByteCrashReporterProcessInformation& GetProcessInformation();
    void SetProcessInformation(const AccelByteCrashReporterProcessInformation& ProcInfo_);

    AccelByteCrashReporterUserInformation& GetUserInformation();
    void SetUserInformation(const AccelByteCrashReporterUserInformation& UserInfo_);

#if BLACKBOX_UE_XBOXONEGDK || BLACKBOX_UE_XSX
    static std::string GetGamertag();
#endif

private:
    void UpdateAccelByteCrashReporterConfiguration(const AccelByteCrashReporterSDKInformation& SDKInfo_);
    void UpdateAccelByteCrashReporterClientInformation(const AccelByteCrashReporterProcessInformation& ProcInfo_);
    bool IsOSInfoEmpty() const;

private:
    AccelByteCrashReporterCPUInformation CPUInfo;
    AccelByteCrashReporterGPUInformation GPUInfo;
    AccelByteCrashReporterOSInformation OSInfo;
    AccelByteCrashReporterProcessInformation ProcInfo;
    AccelByteCrashReporterInputInformation InputInfo;
    AccelByteCrashReporterUserInformation UserInfo;
};
