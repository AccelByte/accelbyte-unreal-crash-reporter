// Copyright (c) 2020-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#include "InformationManager.h"

#include "AccelByteCrashReporterCommon.h"
#include "AccelByteCrashReporterLog.h"
#include "AccelByteCrashReporterIssueReporter.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerInput.h"
#include "Misc/EngineVersion.h"

// ADT SDK C++ Core
#include "AccelByteCrashReporterCoreApi.h"

#if BLACKBOX_UE_XBOXONEGDK || BLACKBOX_UE_XSX
#    if (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION <= 4) || ENGINE_MAJOR_VERSION < 5 // For UE 5.4 and below
#        include <GDKUserManager.h>
#    else
#        include <GDKRuntimeModule.h>
#    endif
#    include <XUser.h>
#    include <string>
#elif BLACKBOX_UE_SONY
#    include <sdk_version.h>
#endif

#define _BLACKBOX_STRINGIZE(s) #s
#define BLACKBOX_STRINGIZE(s) _BLACKBOX_STRINGIZE(s)

FAccelByteCrashReporterInfoManager::FAccelByteCrashReporterInfoManager()
{
}

FAccelByteCrashReporterInfoManager::~FAccelByteCrashReporterInfoManager()
{
}

AccelByteCrashReporterInputInformation& FAccelByteCrashReporterInfoManager::GetKeyInformation()
{
    return InputInfo;
}

void FAccelByteCrashReporterInfoManager::SetupKeyInformation(APlayerController* PlayerCtrl)
{
#if BLACKBOX_UE_WINDOWS
    if (!IsValid(PlayerCtrl) || PlayerCtrl->PlayerInput == nullptr || !IsValid(PlayerCtrl->PlayerInput)) {
        return;
    }
    // Reset everything first
    InputInfo.ActionKeyPair.Empty();
    TArray<FInputActionKeyMapping> ActionMaps = PlayerCtrl->PlayerInput->ActionMappings;
    TArray<FInputAxisKeyMapping> AxisMaps = PlayerCtrl->PlayerInput->AxisMappings;

    InputInfo.ActionKeyPair.Emplace(TEXT("Shift Modifier"), EKeys::LeftShift);
    InputInfo.ActionKeyPair.Emplace(TEXT("Shift Modifier"), EKeys::RightShift);
    InputInfo.ActionKeyPair.Emplace(TEXT("Alt Modifier"), EKeys::LeftAlt);
    InputInfo.ActionKeyPair.Emplace(TEXT("Alt Modifier"), EKeys::RightAlt);
    InputInfo.ActionKeyPair.Emplace(TEXT("Ctrl Modifier"), EKeys::LeftControl);
    InputInfo.ActionKeyPair.Emplace(TEXT("Ctrl Modifier"), EKeys::RightControl);

    // Add analog inputs
    for (const auto& map : AxisMaps) {
        InputInfo.ActionKeyPair.Emplace(
            FString::Printf(TEXT("%s (%+.2f)"), *map.AxisName.ToString(), map.Scale), map.Key);
        // we currently only support 64 bit key mapping
        if (InputInfo.ActionKeyPair.Num() >= 64) {
            break;
        }
    }

    // Add digital inputs
    for (const auto& map : ActionMaps) {
        InputInfo.ActionKeyPair.Emplace(map.ActionName.ToString(), map.Key);
        // we currently only support 64 bit key mapping
        if (InputInfo.ActionKeyPair.Num() >= 64) {
            break;
        }
    }
    const auto ActionNamesLength = InputInfo.ActionKeyPair.Num();
    TArray<std::string> ActionNames;
    TArray<const char*> ActionNamesData;
    ActionNames.SetNum(ActionNamesLength);
    ActionNamesData.SetNum(ActionNamesLength);
    for (UINT64 iKey = 0; iKey < ActionNamesLength; iKey++) {
        ActionNames[iKey] = TCHAR_TO_ANSI(*InputInfo.ActionKeyPair[iKey].Key);
        ActionNamesData[iKey] = ActionNames[iKey].c_str();
    }

    bbx_setup_key_input(ActionNamesData.GetData(), ActionNamesData.Num());
#endif
}

bool FAccelByteCrashReporterInfoManager::IsKeyInformationPresent()
{
    return InputInfo.ActionKeyPair.Num() != 0;
}

void FAccelByteCrashReporterInfoManager::ResetKeyInformation()
{
#if BLACKBOX_UE_WINDOWS
    InputInfo.ActionKeyPair.Empty();
    bbx_setup_key_input(nullptr, 0);
#endif
}

AccelByteCrashReporterCPUInformation& FAccelByteCrashReporterInfoManager::GetCPUInformation()
{
    return CPUInfo;
}

void FAccelByteCrashReporterInfoManager::SetCPUInformation(const AccelByteCrashReporterCPUInformation& CPUInfo_)
{
    this->CPUInfo = CPUInfo_;
}

AccelByteCrashReporterGPUInformation& FAccelByteCrashReporterInfoManager::GetGPUInformation()
{
    return GPUInfo;
}

void FAccelByteCrashReporterInfoManager::SetGPUInformation(const AccelByteCrashReporterGPUInformation& GPUInfo_)
{
    this->GPUInfo = GPUInfo_;
    bbx_config_set_rendering_gpu_name(TCHAR_TO_UTF8(*GPUInfo.Model));
    bbx_config_set_gpu_ver(TCHAR_TO_UTF8(*GPUInfo.DriverVer));
}

AccelByteCrashReporterOSInformation& FAccelByteCrashReporterInfoManager::GetOSInformation()
{
    if (IsOSInfoEmpty()) {
        OSInfo.Architecture = FString(ANSI_TO_TCHAR(bbx_info_get_os_architecture()));
        OSInfo.ComputerName = FString(ANSI_TO_TCHAR(bbx_info_get_computer_name()));
        OSInfo.Name = FString(ANSI_TO_TCHAR(bbx_info_get_os_name()));
        OSInfo.UserName = FString(ANSI_TO_TCHAR(bbx_info_get_host_user_name()));
        OSInfo.Version = FString(ANSI_TO_TCHAR(bbx_info_get_os_version()));
        return OSInfo;
    }
    else {
        return OSInfo;
    }
}

void FAccelByteCrashReporterInfoManager::SetOSInformation(const AccelByteCrashReporterOSInformation& OSInfo_)
{
    this->OSInfo = OSInfo_;
}

AccelByteCrashReporterConfigInformation FAccelByteCrashReporterInfoManager::GetConfigInformation()
{
    AccelByteCrashReporterConfigInformation ConfigInfo;
    ConfigInfo.FPS = bbx_config_get_fps();
    ConfigInfo.KPS = bbx_config_get_kps();
    ConfigInfo.TotalRecordingSecond = bbx_config_get_total_second();
    ConfigInfo.SubtitleType = UTF8_TO_TCHAR(bbx_config_get_subtitle_type());
    ConfigInfo.EnableCrashReporter = bbx_config_get_enable_crash_reporter();
    ConfigInfo.StoreDXDiag = bbx_config_get_store_dxdiag();
    ConfigInfo.StoreCrashVideo = bbx_config_get_store_crash_video();
    ConfigInfo.EnableBasicProfiling = bbx_config_get_enable_basic_profiling();
    ConfigInfo.EnableCPUProfiling = bbx_config_get_enable_cpu_profiling();
    ConfigInfo.EnableGPUProfiling = bbx_config_get_enable_gpu_profiling();
    ConfigInfo.EnableMemoryProfiling = bbx_config_get_enable_memory_profiling();

    return ConfigInfo;
}

AccelByteCrashReporterSDKInformation FAccelByteCrashReporterInfoManager::GetSDKInformation()
{
    AccelByteCrashReporterSDKInformation SDKInfo;
    SDKInfo.APIKey = UTF8_TO_TCHAR(bbx_config_get_api_key());
    SDKInfo.ClientId = UTF8_TO_TCHAR(bbx_config_get_client_id());
    SDKInfo.ClientSecret = UTF8_TO_TCHAR(bbx_config_get_client_secret());
    SDKInfo.BaseUrl = UTF8_TO_TCHAR(bbx_config_get_base_url());
    SDKInfo.IamUrl = UTF8_TO_TCHAR(bbx_config_get_iam_url());
    SDKInfo.DownloadURL = UTF8_TO_TCHAR(bbx_config_get_sdk_download_url());
    SDKInfo.LatestReleaseURL = UTF8_TO_TCHAR(bbx_config_get_release_json_url());
    SDKInfo.GameVersionId = UTF8_TO_TCHAR(bbx_config_get_game_version_id());
    SDKInfo.ProjectId = UTF8_TO_TCHAR(bbx_config_get_project_id());
    SDKInfo.Namespace = UTF8_TO_TCHAR(bbx_config_get_namespace());
    SDKInfo.BuildId = UTF8_TO_TCHAR(bbx_config_get_build_id());
    SDKInfo.CoreSDKConfigPath = UTF8_TO_TCHAR(bbx_config_get_config_path());
    SDKInfo.EnableIssueReporter = bbx_config_get_enable_issue_reporter();
    SDKInfo.IssueReporterHotkey =
        AccelByteCrashReporterIssueReporter::DeserializeInputChord((UTF8_TO_TCHAR(bbx_config_get_issue_reporter_hotkey())));
    SDKInfo.IsRunningAsServer = bbx_config_get_is_running_as_server();
    SDKInfo.IsLiveBuild = bbx_config_get_is_live_build();
    SDKInfo.UseUnrealToCaptureScreenshot = bbx_config_get_use_engine_to_capture_screenshot();
    SDKInfo.IncludeGameLogInIssueReport = bbx_config_get_include_log_in_issue_report();
    SDKInfo.EnableVideoReporter = bbx_config_get_video_reporter_enabled();
    SDKInfo.VideoMaxDurationSec = static_cast<int32>(bbx_config_get_video_max_duration_sec());
    return SDKInfo;
}

void FAccelByteCrashReporterInfoManager::SetSDKInformation(const AccelByteCrashReporterSDKInformation& SDKInfo)
{
    UpdateAccelByteCrashReporterConfiguration(SDKInfo);
}

AccelByteCrashReporterProcessInformation& FAccelByteCrashReporterInfoManager::GetProcessInformation()
{
    return ProcInfo;
}

void FAccelByteCrashReporterInfoManager::SetProcessInformation(const AccelByteCrashReporterProcessInformation& ProcInfo_)
{
    this->ProcInfo = ProcInfo_;
    UpdateAccelByteCrashReporterClientInformation(this->ProcInfo);
}

AccelByteCrashReporterUserInformation& FAccelByteCrashReporterInfoManager::GetUserInformation()
{
    return UserInfo;
}

void FAccelByteCrashReporterInfoManager::SetUserInformation(const AccelByteCrashReporterUserInformation& UserInfo_)
{
    this->UserInfo = UserInfo_;
    bbx_config_set_iam_user_id(TCHAR_TO_UTF8(*UserInfo.IAMUserId));
    bbx_config_set_playtest_id(TCHAR_TO_UTF8(*UserInfo.PlaytestId));
    bbx_config_set_device_id(TCHAR_TO_UTF8(*UserInfo.DeviceId));
}

#if BLACKBOX_UE_XBOXONEGDK || BLACKBOX_UE_XSX
std::string FAccelByteCrashReporterInfoManager::GetGamertag()
{
    UE_LOG(LogAccelByteCrashReporter, Log, TEXT("Gamertag fetch starting"));
    std::string Gamertag = "Xbox User";
    // Use 0 seat index since UE4 always attempts to put the default user on seat 0
#    if ENGINE_MAJOR_VERSION == 4
    FPlatformUserId SeatIndex = 0;
#    else
    FPlatformUserId SeatIndex = FPlatformMisc::GetPlatformUserForUserIndex(0);
#    endif

    UE_LOG(LogAccelByteCrashReporter, Log, TEXT("Fetching default user handle..."));
#    if (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION <= 4) || ENGINE_MAJOR_VERSION < 5 // For UE 5.4 and below
    FGDKUserHandle UserHandle = FGDKUserManager::Get().GetUserHandleByPlatformId(SeatIndex);
#    else
    FGDKUserHandle UserHandle = IGDKRuntimeModule::Get().GetUserHandleByPlatformId(SeatIndex);
#    endif

    if (UserHandle == NULL) {
        UE_LOG(LogAccelByteCrashReporter, Warning, TEXT("Cannot fetch default user handle, using placeholder username"));
    }
    else {
        UE_LOG(LogAccelByteCrashReporter, Log, TEXT("Default user handle successfully fetched, fetching user gamertag..."));
        const size_t GamertagLen = 32;
        char GamertagBuffer[GamertagLen]{};
        size_t GamertagBufSize = sizeof(GamertagBuffer);
        if (SUCCEEDED(XUserGetGamertag(
                UserHandle, XUserGamertagComponent::Classic, GamertagLen, GamertagBuffer, &GamertagBufSize))) {
            UE_LOG(LogAccelByteCrashReporter, Log, TEXT("Gamertag successfully fetched"));
            Gamertag = GamertagBuffer;
        }
        else {
            UE_LOG(LogAccelByteCrashReporter, Warning, TEXT("Cannot fetch gamertag, using placeholder username"));
        }
    }
    UE_LOG(LogAccelByteCrashReporter, Log, TEXT("Gamertag fetching finished"));
    return Gamertag;
}
#endif

void FAccelByteCrashReporterInfoManager::UpdateAccelByteCrashReporterConfiguration(const AccelByteCrashReporterSDKInformation& SDKInfo_)
{
    bbx_config_set_api_key(TCHAR_TO_UTF8(*SDKInfo_.APIKey));
    bbx_config_set_client_id(TCHAR_TO_UTF8(*SDKInfo_.ClientId));
    bbx_config_set_client_secret(TCHAR_TO_UTF8(*SDKInfo_.ClientSecret));
    bbx_config_set_base_url(TCHAR_TO_UTF8(*SDKInfo_.BaseUrl));
    bbx_config_set_iam_url(TCHAR_TO_UTF8(*SDKInfo_.IamUrl));
    bbx_config_set_sdk_download_url(TCHAR_TO_UTF8(*SDKInfo_.DownloadURL));
    bbx_config_set_release_json_url(TCHAR_TO_UTF8(*SDKInfo_.LatestReleaseURL));
    bbx_config_set_game_version_id(TCHAR_TO_UTF8(*SDKInfo_.GameVersionId));
    bbx_config_set_project_id(TCHAR_TO_UTF8(*SDKInfo_.ProjectId));
    bbx_config_set_namespace(TCHAR_TO_UTF8(*SDKInfo_.Namespace));
    bbx_config_set_build_id(TCHAR_TO_UTF8(*SDKInfo_.BuildId));
    bbx_config_set_config_path(TCHAR_TO_UTF8(*SDKInfo_.CoreSDKConfigPath));
    bbx_config_set_enable_issue_reporter(SDKInfo_.EnableIssueReporter);
    bbx_config_set_issue_reporter_hotkey(
        TCHAR_TO_UTF8(*AccelByteCrashReporterIssueReporter::SerializeInputChord(SDKInfo_.IssueReporterHotkey)));
    bbx_config_set_recording_hotkey(
        TCHAR_TO_UTF8(*AccelByteCrashReporterIssueReporter::SerializeInputChord(SDKInfo_.VideoRecordingHotkey)));
    bbx_config_set_is_running_as_server(SDKInfo_.IsRunningAsServer);
    bbx_config_set_is_live_build(SDKInfo_.IsLiveBuild);
    bbx_config_set_use_engine_to_capture_screenshot(SDKInfo_.UseUnrealToCaptureScreenshot);
    bbx_config_set_include_log_in_issue_report(SDKInfo_.IncludeGameLogInIssueReport);
    bbx_config_set_video_reporter_enabled(SDKInfo_.EnableVideoReporter);
    bbx_config_set_video_max_duration_sec(static_cast<uint32_t>(SDKInfo_.VideoMaxDurationSec));

    bbx_import_default_config(TCHAR_TO_UTF8(*SDKInfo_.CoreSDKConfigPath));
    bbx_config_set_enable_sdk(SDKInfo_.IsEnable);

#if WITH_EDITOR
    bbx_config_set_is_using_editor(true);
#else
    bbx_config_set_is_using_editor(false);
#endif

#if (ENGINE_MAJOR_VERSION == 4)
    bbx_config_set_engine("UE4");
#elif (ENGINE_MAJOR_VERSION == 5)
    bbx_config_set_engine("UE5");
#endif
    auto const engine_version = FEngineVersion::Current();
    bbx_config_set_engine_major_version(engine_version.GetMajor());
    bbx_config_set_engine_minor_version(engine_version.GetMinor());
    bbx_config_set_engine_patch_version(engine_version.GetPatch());

#if BLACKBOX_UE_SONY
    FString PlatformSDKVersion{};

#    if BLACKBOX_UE_PS4
    PlatformSDKVersion = TEXT(BLACKBOX_STRINGIZE(SCE_ORBIS_SDK_VERSION));
#    elif BLACKBOX_UE_PS5
    PlatformSDKVersion = TEXT(BLACKBOX_STRINGIZE(SCE_PROSPERO_SDK_VERSION));
#    endif

    PlatformSDKVersion.RemoveFromStart(TEXT("("));
    PlatformSDKVersion.RemoveFromEnd(TEXT(")"));
    PlatformSDKVersion.RemoveFromEnd(TEXT("u"));

    bbx_config_set_platform_sdk_version(std::string(TCHAR_TO_UTF8(*PlatformSDKVersion)).c_str());
#endif
}

void FAccelByteCrashReporterInfoManager::UpdateAccelByteCrashReporterClientInformation(const AccelByteCrashReporterProcessInformation& ProcInfo_)
{
    bbx_config_set_pid(ProcInfo_.PID);
    bbx_config_set_crash_folder(TCHAR_TO_UTF8(*ProcInfo_.CrashFolder));
    bbx_config_set_crash_guid(TCHAR_TO_UTF8(*ProcInfo_.CrashGUID));
    bbx_config_set_blackbox_helper_path(TCHAR_TO_UTF8(*ProcInfo_.AccelByteCrashReporterHelperPath));
    bbx_config_set_blackbox_helper_alternative_path(TCHAR_TO_UTF8(*ProcInfo_.AccelByteCrashReporterHelperLogAlternativePath));
    bbx_config_set_log_source_file_path(TCHAR_TO_UTF8(*ProcInfo_.LogSourceFilePath));
    bbx_config_set_blackbox_issue_reporter_path(TCHAR_TO_UTF8(*ProcInfo_.AccelByteCrashReporterIssueReporterPath));
}

bool FAccelByteCrashReporterInfoManager::IsOSInfoEmpty() const
{
    bool Empty = (OSInfo.Architecture.Len() == 0) && (OSInfo.ComputerName.Len() == 0) && (OSInfo.Country.Len() == 0) &&
                 (OSInfo.Locale.Len() == 0) && (OSInfo.Name.Len() == 0) && (OSInfo.RendererApi.Len() == 0) &&
                 (OSInfo.UserName.Len() == 0) && (OSInfo.Version.Len() == 0);
    return Empty;
}
