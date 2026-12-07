// Copyright (c) 2019-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#include "AccelByteCrashReporterModule.h"

#include "AccelByteCrashReporterLog.h"
#include "AccelByteCrashReporterPluginPath.h"
#include "AccelByteCrashReporterSettings.h"
#include "Misc/CoreDelegates.h"
#include "Interfaces/IPluginManager.h"

#if WITH_EDITOR
#    include "AccelByteCrashReporterSettingsCustomization.h"
#endif
#include "AccelByteCrashReporterBackbufferManager.h"
#include "AccelByteCrashReporterCommon.h"
#include "AccelByteCrashReporterCrashCopy.h"
#include "AccelByteCrashReporterIssueReporter.h"
#include "AccelByteCrashReporterTraceWriter.h"
#include "Async/Async.h"
#include "Containers/Ticker.h"
#include "CoreMinimal.h"
#include "CrashHandler/AccelByteCrashReporterCrashHandler.h"
#include "Endpoints.h"
#include "Engine.h"
#include "Engine/GameEngine.h"
#include "Engine/World.h"
#include "EngineGlobals.h"
#include "Framework/Commands/InputChord.h"
#include "GameFramework/PlayerController.h"
#include "GenericPlatform/GenericPlatformDriver.h"
#include "GenericPlatform/GenericPlatformMisc.h"
#include "HAL/IConsoleManager.h"
#include "GenericPlatform/GenericPlatformCrashContext.h"
#include "HAL/PlatformOutputDevices.h"
#include "HAL/PlatformProcess.h"
#include "InformationManager.h"
#include "TraceCapture/AccelByteCrashReporterTraceCapture.h"
#include "Misc/Compression.h"
#include "Misc/CoreDelegates.h"
#include "Misc/EngineVersion.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "Stats/StatsData.h"
#if WITH_EDITOR
#    include "PropertyEditorModule.h"
#    include "AccelByteCrashReporterHelperInstaller.h"
#endif

#if BLACKBOX_UE_XBOXONEGDK || BLACKBOX_UE_XSX
#    include <atomic>
static std::atomic<bool> GAccelByteCrashReporterCrashSendInFlight{false};
#endif

#if BLACKBOX_UE_WINDOWS
#    include "Windows/WindowsApplication.h"
#    include "Windows/WindowsPlatformCrashContext.h"
#    include "Windows/WindowsPlatformProcess.h"
#elif BLACKBOX_UE_XBOXONE
#    if (ENGINE_MAJOR_VERSION == 4) && (ENGINE_MINOR_VERSION < 26)
#        include "XboxOne/XboxOnePlatformCrashContext.h"
#        include "XboxOne/XboxOnePlatformProcess.h"
#    else
#        include "XboxOnePlatformCrashContext.h"
#        include "XboxOnePlatformProcess.h"
#    endif
#elif BLACKBOX_UE_XBOXONEGDK
#    include "XboxCommonPlatformCrashContext.h"
#    if ENGINE_MAJOR_VERSION == 4
#        include "XboxOneGDKPlatformProcess.h"
#    else
#        include "XboxCommonPlatformProcess.h"
#    endif
#elif BLACKBOX_UE_XSX
#    include "XSXPlatformProcess.h"
#    include "XboxCommonPlatformCrashContext.h"
#elif BLACKBOX_UE_PS4
#    include "PS4PlatformProcess.h"
#elif BLACKBOX_UE_PS5
#    include "PS5PlatformProcess.h"
#elif BLACKBOX_UE_LINUX
#    include "Unix/UnixPlatformCrashContext.h"
#    include "Unix/UnixPlatformProcess.h"
#elif BLACKBOX_UE_MAC
#    include "Mac/MacPlatformProcess.h"
#endif

#include "AccelByteCrashReporterUnrealHttp.h"
#include "AccelByteCrashReporterCoreApi.h"
#include "Core/accelbyte/cpp/blackbox_http.h"
#include "Core/accelbyte/cpp/utils/error_codes.h"
#if BLACKBOX_WITH_ACCELBYTE_SDK
#include "Core/AccelByteUtilities.h"
#endif

#if WITH_EDITOR
#    include "ISettingsModule.h"
#    include "ISettingsSection.h"
#endif

#if BLACKBOX_UE_WINDOWS
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    include "Windows/WindowsHWrapper.h"
// Disable macro redefinition warning for compatibility with Windows SDK 8+
#    pragma warning(push)
#    pragma warning(disable : 4005) // macro redefinition

#    if PLATFORM_64BITS
#        pragma pack(push, 16)
#    else
#        pragma pack(push, 8)
#    endif

#    undef DrawText
#    pragma pack(pop)
#    pragma warning(pop)
#    undef GetEnvironmentVariable
#endif

#include "AccelByteCrashReporterFeatureCompileSwitches.h"
#include "RHI.h"
#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_HITCH_REPORTER && UE_BUILD_DEVELOPMENT
#include "ShaderCompiler.h"
#include "UObject/UObjectGlobals.h"
#endif

// STL
#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <unordered_map>

/** How many cycles the renderthread used (excluding idle time). It's set once per frame in FViewport::Draw. */
extern RENDERCORE_API uint32 GRenderThreadTime;
/** How many cycles the gamethread used (excluding idle time). It's set once per frame in FViewport::Draw. */
extern RENDERCORE_API uint32 GGameThreadTime;

namespace {
// FGenericCrashContext::SetGameData() writes a process-wide TSet inside the engine
// crash context that is NOT thread-safe. The SDK fires its crash-context setters from
// several HTTP / worker callbacks (session id, playtest id, machine/OS info) that can
// overlap each other and the game thread. Concurrent writes corrupt the TSet's
// allocation bitmap and the engine asserts:
//   "Index>=0 && Index<NumBits [BitArray.h:1470]"
// — observed both at packaged-game startup and during the cook commandlet. Funnel
// every write onto the game thread so they are serialized with the engine's own
// game-thread GameData writes.
static void BBXSetCrashGameData(const FString& Key, const FString& Value)
{
    if (IsInGameThread()) {
        FGenericCrashContext::SetGameData(Key, Value);
    }
    else {
        AsyncTask(ENamedThreads::GameThread, [Key, Value]() {
            FGenericCrashContext::SetGameData(Key, Value);
        });
    }
}
} // namespace

namespace AccelByteCrashReporter {
extern bool IsAPIKeyOverriden;
extern bool IsGameVersionIDOverriden;
extern bool IsNamespaceOverriden;

static bool
ZlibCompress(void* CompressedBuffer, int32& CompressedSize, const void* UncompressedBuffer, int32 UncompressedSize)
{
    return FCompression::CompressMemory(
        NAME_Zlib, CompressedBuffer, CompressedSize, UncompressedBuffer, UncompressedSize);
}
static void SessionCreatedCallback(const bbx_callback_http_response&, const char* /* session_id */, const char* /* profile_id */);
static void MachineInfoGatherCallback();
static void OnPlaytestIdRetrieved(const char*);
static void MatchCreatedCallback(bool /*IsSuccessful*/, const char* /*ErrorMessage*/, const char* /*MatchID*/);
static void MatchSessionStartedCallback(bool /*IsSuccessful*/, const char* /*ErrorMessage*/);
static void MatchSessionEndedCallback(bool /*IsSuccessful*/, const char* /*ErrorMessage*/);
#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_HITCH_REPORTER && UE_BUILD_DEVELOPMENT
static void HitchConfigCallback(
    const bbx_callback_http_response* resp,
    bool enable, uint32_t min_fps, uint32_t min_duration_ms);
#endif
} // namespace AccelByteCrashReporter

class AccelByteCrashReporterMissionOutputDevice : public FOutputDevice {
public:
    AccelByteCrashReporterMissionOutputDevice()
    {
        check(GLog);
        GLog->AddOutputDevice(this);
        if (GLog->IsRedirectingTo(this))
            return; // Never gets hit

        return;
    };

    ~AccelByteCrashReporterMissionOutputDevice()
    {
        if (GLog != nullptr) {
            GLog->RemoveOutputDevice(this);
        }
    };

    void Serialize(const TCHAR* V, ELogVerbosity::Type Verbosity, const FName& Category) override
    {
        FString Format = FOutputDeviceHelper::FormatLogLine(Verbosity, Category, V, GPrintLogTimes);
        auto Conv = StringCast<ANSICHAR>(*Format);
        const char* UE_log_char = Conv.Get();
        bbx_collect_log_streaming_data(UE_log_char);
    }

    void SerializeGlobalLogBacklog()
    {
        if (GLog != nullptr) {
#if ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION <= 6
            GLog->SerializeBacklog(this);
#endif
        }
    }
};

#define LOCTEXT_NAMESPACE "FAccelByteCrashReporter"

class FAccelByteCrashReporterModule : public IAccelByteCrashReporterModuleInterface {
public:
    FAccelByteCrashReporterModule();
    ~FAccelByteCrashReporterModule();
    void StartupModule() override;
    void ShutdownModule() override;
    void Start() override;
    void Stop() override;
    void Tick(float DeltaTime) override;
    void FeedKeyboardInput(APlayerController* PlayerController) override;
    void DeleteAdditionalInfoField(FString FieldName) override;
    void EmptyAdditionalInfo() override;
    bool UpdateAdditionalInfo(FString FieldName, FString Value) override;
    FString GetAdditionalInfoValue(FString FieldName) override;
    void EnableLog(bool Enable) override;
    void SetLogCallbackSeverity(uint8 MaxLogSeverity) override;
    void UpdateSessionWithExternalUserID(FString ExternalUserID) override;
    void UpdateSessionWithExternalSessionID(FString ExternalSessionID) override;
    void CreateMatch(
        const FString& PlatformMatchID,
        const FString& PlatformMatchIDType,
        const FOnAccelByteCrashReporterMatchIDRetrievedDelegate& Callback) override;
    void
    BeginMatchSession(const FString& PlatformMatchID, const FOnAccelByteCrashReporterMatchSessionStartedDelegate& Callback) override;
    void
    EndMatchSession(const FString& PlatformMatchID, const FOnAccelByteCrashReporterMatchSessionStartedDelegate& Callback) override;
    void ShowIssueReporter() override;
    void StartVideoRecording() override;
    void StopVideoRecording() override;
    uint8 GetVideoRecordingState() override;

    static FAccelByteCrashReporterModule* Instance();

private:
    void StartSDK();
    void StopSDK();
    void RegisterSettings();
    void UnregisterSettings();
    bool LoadSettings();
    void OnPostEngineInit();
    void OnEnginePreExit();
    void OnPropertyChanged(UObject* ModifiedObject, FPropertyChangedEvent& PropertyChangedEvent);
    void GatherProcessInformation();
    void GatherGPUInformation();
    void GatherUserInformation();
    static FString GetDeviceId();
    void SetSDKInfoCrashContextXML();
    void SetOSInfoCrashContextXML();
    void OnAccelByteCrashReporterInstallerFinished(bool bSuccess);

    void RegisterViewportResizedCallback();
    void UnregisterViewportResizedCallback();
    void ViewportResized(FViewport*, uint32);
    void OnGameStart(const UWorld::FActorsInitializedParams& InitializationValues);
    void OnGameStop(UWorld* World, bool BoolArg1, bool BoolArg2);
    bool OnEngineTick(float TickTime);

    void OnIssueReporterTriggered();
    bool IsModuleLibraryLoaded();
    FString GetCrashGUID();

    void EnableHitchDetection(bool bShouldEnable);
    void CheckHitches(int64 Frame);
    FString GetPluginBasePath();
    void LoadCoreLibrary();

    void RegisterFPSDropConsoleCommands();
    void UnregisterFPSDropConsoleCommands();
    void SetFPSDropEnabledForSession(bool bEnable, FOutputDevice& Ar);

    static void BBXGenerateDeviceIdCallback(char* buffer, int bufferSize);
    void CheckAndSetAccelByteAccount();
    static void BBXSetThirdPartyAccount(FString platform, FString id, FString username, FString email);

#if BLACKBOX_UE_WINDOWS
private:
    void OnGameCrash();

private:
    FDelegateHandle OnCrashHandle;
#endif

private:
    static FAccelByteCrashReporterModule* Self;
    void* AccelByteCrashReporterDllHandle = nullptr;
    FString SessionId;
    FString PlaytestId;
    FString SDKVersion;
    TUniquePtr<FAccelByteCrashReporterInfoManager> InfoManager;
    TUniquePtr<FAccelByteCrashReporterBackbufferManager> BackbufferManager;
    TUniquePtr<FAccelByteCrashReporterCrashHandler> CrashHandler;
    FDelegateHandle OnPropertyChangedDelegateHandle;
    FDelegateHandle OnBackBufferReadyDelegate;
    FDelegateHandle OnViewportResizedHandle;
    FString IssueFolder;
    FString IssueReportDirectory;
    bool ConfigValidated = false;
    // True when ADT v1 is enabled in the project; then only ADT v1's core handles the crash folder at crash time.
    bool bAdtV1InProject = false;
    bool bEnabledForRun = false;
    bool InGameSession = false;
    int isIssueReporterHotkeyChaged = 0;
    TUniquePtr<AccelByteCrashReporterMissionOutputDevice> AccelByteCrashReporterLogger;
    FOnAccelByteCrashReporterMatchIDRetrievedDelegate OnAccelByteCrashReporterMatchIDRetrieved;
    FOnAccelByteCrashReporterMatchSessionStartedDelegate OnAccelByteCrashReporterMatchSessionStarted;
    FOnAccelByteCrashReporterMatchSessionEndedDelegate OnAccelByteCrashReporterMatchSessionEnded;
    inline static bool IsThirdPartyAssigned = false;
    IConsoleCommand* EnableFPSDropCommand = nullptr;
    IConsoleCommand* DisableFPSDropCommand = nullptr;

private:
    friend void AccelByteCrashReporter::SessionCreatedCallback(const bbx_callback_http_response&, const char* /* session_id */, const char* /* profile_id */);
    friend void AccelByteCrashReporter::MachineInfoGatherCallback();
    friend void AccelByteCrashReporter::OnPlaytestIdRetrieved(const char*);
    friend void AccelByteCrashReporter::MatchCreatedCallback(bool, const char*, const char*);
    friend void AccelByteCrashReporter::MatchSessionStartedCallback(bool, const char*);
    friend void AccelByteCrashReporter::MatchSessionEndedCallback(bool, const char*);
#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_HITCH_REPORTER && UE_BUILD_DEVELOPMENT
    friend void AccelByteCrashReporter::HitchConfigCallback(const bbx_callback_http_response*, bool, uint32_t, uint32_t);
#endif
};
FAccelByteCrashReporterModule* FAccelByteCrashReporterModule::Self = nullptr;

void AccelByteCrashReporter::SessionCreatedCallback(const bbx_callback_http_response& resp, const char* session_id, [[maybe_unused]] const char* profile_id)
{
    auto ModuleInstance = FAccelByteCrashReporterModule::Instance();
    if (ModuleInstance) {
        ModuleInstance->SessionId = FString::Printf(TEXT("%s"), UTF8_TO_TCHAR(session_id));
        if (!resp.is_success) {
            BBX_LOG_WARN(
                TEXT("Cannot create a new session [%d], Trace ID: %s"),
                resp.http_status,
                UTF8_TO_TCHAR(resp.trace_id));
            return;
        }
        blackbox::unreal::WriteSessionID(UTF8_TO_TCHAR(session_id));
        BBX_LOG_INFO(TEXT("Got Session ID: %s"), *ModuleInstance->SessionId);
#if BLACKBOX_TRACE_CAPTURE_SUPPORTED
        // This callback runs on a core-SDK worker thread; the coordinator's state
        // is otherwise game-thread-only, so marshal the call to avoid a data race.
        const FString TraceSessionId = ModuleInstance->SessionId;
        if (IsInGameThread()) {
            blackbox::unreal::tracecapture::FAccelByteCrashReporterTraceCapture::Get().SetSessionId(TraceSessionId);
        }
        else {
            AsyncTask(ENamedThreads::GameThread, [TraceSessionId]() {
                blackbox::unreal::tracecapture::FAccelByteCrashReporterTraceCapture::Get().SetSessionId(TraceSessionId);
            });
        }
#endif
        auto ConfigInfo = ModuleInstance->InfoManager->GetConfigInformation();
#if BLACKBOX_SDK_USE_PROFILING
        if (ConfigInfo.EnableBasicProfiling) {
            bbx_start_profiling();
        }
#endif
#if BLACKBOX_UE_SONY
        // UE's coredump handler writes game data into the core dump's structured user data. The key matches what
        // the ADT backend reads from PS5 dumps (devkit upload and Sony CRS).
        BBXSetCrashGameData(TEXT("session_id"), ModuleInstance->SessionId);
#else
        BBXSetCrashGameData(TEXT("AccelByteCrash.SessionID"), ModuleInstance->SessionId);
#endif
#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_HITCH_REPORTER && UE_BUILD_DEVELOPMENT
        bbx_set_hitching_video_location(TCHAR_TO_UTF8(*ModuleInstance->IssueFolder));

        if (!bbx_config_get_adt_core()) {
            bbx_fetch_hitch_config(&AccelByteCrashReporter::HitchConfigCallback);
        }
#endif
    }
}

#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_HITCH_REPORTER && UE_BUILD_DEVELOPMENT
void AccelByteCrashReporter::HitchConfigCallback(
    const bbx_callback_http_response* resp,
    bool     enable,
    uint32_t min_fps,
    uint32_t min_duration_ms)
{
    auto ModuleInstance = FAccelByteCrashReporterModule::Instance();
    if (!ModuleInstance)
    {
        return;
    }

    if (resp && resp->is_success)
    {
        UE_LOG(
            LogAccelByteCrashReporter,
            Log,
            TEXT("Hitch config fetched: enable=%s, min_fps=%u, min_duration_ms=%u"),
            enable ? TEXT("true") : TEXT("false"),
            min_fps,
            min_duration_ms);
        ModuleInstance->EnableHitchDetection(enable);
    }
    else
    {
        UE_LOG(
            LogAccelByteCrashReporter,
            Verbose,
            TEXT("Failed to fetch hitch config (http=%d). Hitch detection remains disabled."),
            resp ? resp->http_status : 0);
    }
}
#endif

void AccelByteCrashReporter::OnPlaytestIdRetrieved(const char* playtest_id)
{
    auto ModuleInstance = FAccelByteCrashReporterModule::Instance();
    if (ModuleInstance) {
        ModuleInstance->PlaytestId = FString::Printf(TEXT("%s"), UTF8_TO_TCHAR(playtest_id));
#if !BLACKBOX_UE_SONY
        BBXSetCrashGameData(TEXT("AccelByteCrash.PlayTestID"), ModuleInstance->PlaytestId);
#endif
    }
}

void AccelByteCrashReporter::MatchCreatedCallback(bool IsSuccessful, const char* ErrorMessage, const char* MatchID)
{
    auto ModuleInstance = FAccelByteCrashReporterModule::Instance();
    if (!ModuleInstance) {
        return;
    }
    ModuleInstance->OnAccelByteCrashReporterMatchIDRetrieved.ExecuteIfBound(
        IsSuccessful, UTF8_TO_TCHAR(ErrorMessage), UTF8_TO_TCHAR(MatchID));
}

void AccelByteCrashReporter::MatchSessionStartedCallback(bool IsSuccessful, const char* ErrorMessage)
{
    auto ModuleInstance = FAccelByteCrashReporterModule::Instance();
    if (!ModuleInstance) {
        return;
    }
    ModuleInstance->OnAccelByteCrashReporterMatchSessionStarted.ExecuteIfBound(IsSuccessful, UTF8_TO_TCHAR(ErrorMessage));
}

void AccelByteCrashReporter::MatchSessionEndedCallback(bool IsSuccessful, const char* ErrorMessage)
{
    auto ModuleInstance = FAccelByteCrashReporterModule::Instance();
    if (!ModuleInstance) {
        return;
    }
    ModuleInstance->OnAccelByteCrashReporterMatchSessionEnded.ExecuteIfBound(IsSuccessful, UTF8_TO_TCHAR(ErrorMessage));
}

void AccelByteCrashReporter::MachineInfoGatherCallback()
{
    auto ModuleInstance = FAccelByteCrashReporterModule::Instance();
    if (ModuleInstance) {
        ModuleInstance->SetOSInfoCrashContextXML();
    }
}

#if BLACKBOX_UE_WINDOWS
void FAccelByteCrashReporterModule::OnGameCrash()
{
#if BLACKBOX_SDK_USE_HITCH_REPORTER && UE_BUILD_DEVELOPMENT
    bbx_set_is_hitching(false);
#endif
    if (bAdtV1InProject) {
        return; // Only ADT v1's core handles the crash folder, see StartupModule.
    }
    bbx_handle_crash();
}
#endif

void FAccelByteCrashReporterModule::OnGameStart(const UWorld::FActorsInitializedParams& InitializationValues)
{
    if (IsValid(InitializationValues.World) && InitializationValues.World->GetGameInstance() != nullptr) {
        InGameSession = true;
    }
}

void FAccelByteCrashReporterModule::OnGameStop(UWorld* World, bool BoolArg1, bool BoolArg2)
{
    if (IsValid(World) && World->GetGameInstance() != nullptr) {
#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_HITCH_REPORTER && UE_BUILD_DEVELOPMENT
        EnableHitchDetection(false);
        bbx_set_is_hitching(false);
        bbx_flush_hitch_queue_async();
#endif
        InGameSession = false;
    }
}

bool FAccelByteCrashReporterModule::IsModuleLibraryLoaded()
{
#if BLACKBOX_UE_WINDOWS || BLACKBOX_UE_XBOXONEGDK || BLACKBOX_UE_XSX || BLACKBOX_UE_LINUX || BLACKBOX_UE_MAC || BLACKBOX_UE_PS5 || BLACKBOX_UE_PS4
    return AccelByteCrashReporterDllHandle != nullptr;
#else
    return true;
#endif
}

FAccelByteCrashReporterModule::FAccelByteCrashReporterModule()
{
    Self = this;
}

void FAccelByteCrashReporterModule::LoadCoreLibrary()
{
    FString AccelByteCrashReporterCustomPluginPath = GetPluginBasePath();
#if BLACKBOX_UE_WINDOWS
    FString DllPath = AccelByteCrashReporterCustomPluginPath / TEXT("Source/AccelByteCrashReporter/DLLs/x64/Win/relwithdebinfo") /
                      TEXT("accelbyte-crash-core.dll");
#elif BLACKBOX_UE_LINUX
#    if defined(PLATFORM_LINUXARM64) && PLATFORM_LINUXARM64
    FString DllPath = AccelByteCrashReporterCustomPluginPath / TEXT("Source/AccelByteCrashReporter/Libs/arm64/Linux/relwithdebinfo") /
                      TEXT("libaccelbyte-crash-core.so");
#    else
    FString DllPath = AccelByteCrashReporterCustomPluginPath / TEXT("Source/AccelByteCrashReporter/Libs/x64/Linux/relwithdebinfo") /
                      TEXT("libaccelbyte-crash-core.so");
#    endif
#elif BLACKBOX_UE_MAC
    FString DllPath = AccelByteCrashReporterCustomPluginPath / TEXT("Source/AccelByteCrashReporter/Libs/x64/Mac/relwithdebinfo") /
                      TEXT("libaccelbyte-crash-core.dylib");
#elif BLACKBOX_UE_XBOXONEGDK
    FString DllPath = AccelByteCrashReporterCustomPluginPath /
                      TEXT("Source/AccelByteCrashReporter/DLLs/x64/XBCommon/relwithdebinfo") / TEXT("BlackBoxSDK-XboxSeriesX.dll");
#elif BLACKBOX_UE_XSX
    FString DllPath = AccelByteCrashReporterCustomPluginPath / TEXT("Source/AccelByteCrashReporter/DLLs/x64/XSX/relwithdebinfo") /
                      TEXT("BlackBoxSDK-XboxSeriesX.dll");
#elif BLACKBOX_UE_PS5
    FString DllPath = TEXT("BlackBoxSDK-PS5.prx");
#elif BLACKBOX_UE_PS4
    FString DllPath = TEXT("BlackBoxSDK-PS4.prx");
#endif
    BBX_LOG_INFO(TEXT("AccelByteCrashReporter Plugin Path: %s"), *AccelByteCrashReporterCustomPluginPath);
#if ENGINE_MAJOR_VERSION >= 5 && ENGINE_MINOR_VERSION >= 2 && (BLACKBOX_UE_XBOXONEGDK || BLACKBOX_UE_XSX)
    size_t AbsoluteDllPathLenBuffer = 512;
    TArray<char> AbsoluteDllPathBuffer;
    AbsoluteDllPathBuffer.SetNumZeroed(AbsoluteDllPathLenBuffer);
    size_t required_len;

    error_code err_code = bbx_convert_relative_path_to_absolute(
        TCHAR_TO_UTF8(*DllPath), AbsoluteDllPathBuffer.GetData(), AbsoluteDllPathLenBuffer, &required_len);

    if (err_code == static_cast<error_code>(blackbox::error::code::NO_ERROR_)) {
        DllPath = UTF8_TO_TCHAR(AbsoluteDllPathBuffer.GetData());
    }
    else if (err_code == static_cast<error_code>(blackbox::error::code::BUFFER_TOO_SMALL)) {
        AbsoluteDllPathBuffer.SetNumZeroed(required_len);
        err_code = bbx_convert_relative_path_to_absolute(
            TCHAR_TO_UTF8(*DllPath), AbsoluteDllPathBuffer.GetData(), required_len, &required_len);

        if (err_code == static_cast<error_code>(blackbox::error::code::NO_ERROR_)) {
            DllPath = UTF8_TO_TCHAR(AbsoluteDllPathBuffer.GetData());
        }
    }
#endif
#if BLACKBOX_UE_WINDOWS || BLACKBOX_UE_XBOXONEGDK || BLACKBOX_UE_XSX || BLACKBOX_UE_LINUX || BLACKBOX_UE_MAC || BLACKBOX_UE_PS5 || BLACKBOX_UE_PS4
    AccelByteCrashReporterDllHandle = FPlatformProcess::GetDllHandle(*DllPath);
    if (!AccelByteCrashReporterDllHandle) {
        UE_LOG(
            LogAccelByteCrashReporter,
            Error,
            TEXT("Can't find AccelByteCrashReporter DLL at (%s). ADT stays off. A packaged game includes accelbyte-crash-core.dll only when "
                 "ADT is on when it is packaged: set bEnableAdt=True in [/Script/AccelByteCrashReporter.AccelByteCrashReporterSettings] "
                 "before packaging."), *DllPath);
        return;
    }
#endif
#if BLACKBOX_UE_WINDOWS
    // No import library links the core: find every function this plugin calls in this DLL, so a second plugin with
    // its own core DLL in the same game never shares a function with this one.
    {
        TArray<FString> MissingFunctions;
        if (!AccelByteCrashReporterCoreApi::ResolveCoreFunctions(AccelByteCrashReporterDllHandle, MissingFunctions)) {
            UE_LOG(
                LogAccelByteCrashReporter,
                Error,
                TEXT("The core library at (%s) is missing %d function(s) this plugin needs: %s. ADT stays off."),
                *DllPath,
                MissingFunctions.Num(),
                *FString::Join(MissingFunctions, TEXT(", ")));
            FPlatformProcess::FreeDllHandle(AccelByteCrashReporterDllHandle);
            AccelByteCrashReporterDllHandle = nullptr;
            return;
        }
        UE_LOG(
            LogAccelByteCrashReporter,
            Log,
            TEXT("Resolved %d core functions from %s"),
            AccelByteCrashReporterCoreApi::NumCoreFunctions(),
            *DllPath);
    }
#endif
    bbx_initiate_base_modules();

#if BLACKBOX_SDK_USE_LOG_STREAMING
    AccelByteCrashReporterLogger = MakeUnique<AccelByteCrashReporterMissionOutputDevice>();
    AccelByteCrashReporterLogger->SerializeGlobalLogBacklog();
#endif

#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_CRASH_REPORT
    OnCrashHandle = FCoreDelegates::OnHandleSystemError.AddRaw(this, &FAccelByteCrashReporterModule::OnGameCrash);
#endif
}

FAccelByteCrashReporterModule::~FAccelByteCrashReporterModule()
{
    Self = nullptr;
#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_CRASH_REPORT
    FCoreDelegates::OnHandleSystemError.Remove(OnCrashHandle);
#endif

	FCoreDelegates::OnEndFrame.RemoveAll(this);
#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_HITCH_REPORTER && UE_BUILD_DEVELOPMENT
	EnableHitchDetection(false);
#endif

    if (IsModuleLibraryLoaded()) {
        bbx_shutdown_base_modules();
    }

#if BLACKBOX_UE_WINDOWS
    AccelByteCrashReporterCoreApi::ResetCoreFunctions();
#endif

#if BLACKBOX_UE_WINDOWS || BLACKBOX_UE_XBOXONEGDK || BLACKBOX_UE_XSX || BLACKBOX_UE_LINUX || BLACKBOX_UE_MAC
    if (AccelByteCrashReporterDllHandle) {
        FPlatformProcess::FreeDllHandle(AccelByteCrashReporterDllHandle);
        AccelByteCrashReporterDllHandle = nullptr;
    }
#endif
}

FAccelByteCrashReporterModule* FAccelByteCrashReporterModule::Instance()
{
    return Self;
}

#if WITH_EDITOR
static void SyncCrashReportClientUrl(const FString& InUrl);
#endif

// GConfig warns on every read of a path that is not in its normalized form.
static FString AccelByteCrashReporterIniPath()
{
    const FString Path = FPaths::ConvertRelativePathToFull(FPaths::ProjectConfigDir() / TEXT("AccelByteCrashReporter.ini"));
#if ENGINE_MAJOR_VERSION >= 5
    return FConfigCacheIni::NormalizeConfigIniPath(Path);
#else
    return Path;
#endif
}

// Same precedence as LoadSettings: Config/AccelByteCrashReporter.ini (release pipeline) when it sets Enable, with
// FORCE_ENABLE_BLACKBOX_SDK=1 forcing it on, otherwise the settings page.
static bool IsAdtEnabledForStart()
{
    const FString AccelByteCrashReporterConfig =
        AccelByteCrashReporterIniPath();
    bool bEnabled = false;
    if (FPaths::FileExists(AccelByteCrashReporterConfig)
        && GConfig->GetBool(TEXT("AccelByteCrashReporterSettings"), TEXT("Enable"), bEnabled, AccelByteCrashReporterConfig)) {
        if (FGenericPlatformMisc::GetEnvironmentVariable(TEXT("FORCE_ENABLE_BLACKBOX_SDK")) == TEXT("1")) {
            bEnabled = true;
        }
        return bEnabled;
    }
    return GetDefault<UAccelByteCrashReporterSettings>()->bEnableAdt;
}

#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_CRASH_REPORT
// On Windows this module handles a crash through its own OnHandleSystemError hook (registered in LoadCoreLibrary,
// OnGameCrash calls bbx_handle_crash()), and inside the AGS plugin Unreal's Crash Report Client sends the crash
// report to the [CrashReportClient] DataRouterUrl. Say once at startup where that is, so a missing URL shows in the log.
static void LogWindowsCrashReportPath()
{
    if (!AccelByteCrashReporterIsInsideAccelByteSdkPlugin()) {
        return;
    }
    FString Url{};
    GConfig->GetString(TEXT("CrashReportClient"), TEXT("DataRouterUrl"), Url, GEngineIni);
    Url = Url.TrimStartAndEnd().TrimQuotes();
    if (Url.IsEmpty()) {
        BBX_LOG_WARN(TEXT("Windows crashes are not sent to ADT: the Crash Report Client has no DataRouterUrl in [CrashReportClient]"));
        return;
    }
    BBX_LOG_INFO(TEXT("Windows crashes are sent by Unreal's Crash Report Client to %s"), *Url);
}
#endif

void FAccelByteCrashReporterModule::StartupModule()
{
    // A commandlet (the cook of every packaging run, and other build machine tools) is not a game or editor
    // session. Inside the AGS plugin ADT does not start there, so a build creates no session.
    if (AccelByteCrashReporterIsInsideAccelByteSdkPlugin() && IsRunningCommandlet()) {
        RegisterSettings();
        BBX_LOG_INFO(TEXT("ADT does not start in a commandlet"));
        return;
    }

    if (AccelByteCrashReporterIsInsideAccelByteSdkPlugin() && !IsAdtEnabledForStart()) {
        RegisterSettings();
#if WITH_EDITOR
        SyncCrashReportClientUrl(FString{});
#endif
        BBX_LOG_INFO(TEXT("ADT is off: the module does not start"));
        return;
    }

    // Next to ADT v1 both cores would write the crash folder's session_id file and the last one wins. ADT v1's
    // backend reads that file when a crash has no ADT v1 session key, so only ADT v1's core handles the crash
    // folder; this plugin's copy at the next start takes its session from the crash context.
    bAdtV1InProject = AccelByteCrashReporterIsAdtV1Enabled();
    if (bAdtV1InProject) {
        BBX_LOG_INFO(TEXT("ADT v1 is in the project: only its core writes the session_id file of a crash; AGS takes its session from the crash context at the next start"));
    }

    LoadCoreLibrary();

#if WITH_EDITOR
    RunAccelByteCrashReporterHelperInstaller(
        FOnAccelByteCrashReporterInstallerFinished::CreateRaw(
            this,
            &FAccelByteCrashReporterModule::OnAccelByteCrashReporterInstallerFinished));
#endif

    if (!IsModuleLibraryLoaded()) {
        return;
    }
    BBX_LOG_INFO(TEXT("SDK MODULE Startup Module"));

    std::string sdk_ver = bbx_info_get_version();
    SDKVersion = FString(UTF8_TO_TCHAR(sdk_ver.c_str()));
    BBX_LOG_INFO(TEXT("SDK Version: %s"), *SDKVersion);

    // Instantiate Setting Storage Class
    InfoManager = MakeUnique<FAccelByteCrashReporterInfoManager>();

    RegisterSettings();
    if (!LoadSettings()) {
        ShutdownModule();
        return;
    }

#if BLACKBOX_UE_PS5 || BLACKBOX_UE_PS4
    // set up the http caller before initializing the module (module is not needed to set this instance)
    blackbox::unreal::set_unreal_singleton(new blackbox::unreal::sdk_http_impl());
#endif
    // Gather Settings Value
    bbx_config_set_gpu_device_id(GRHIDeviceId);
#if BLACKBOX_SDK_USE_CRASH_VIDEO
    BackbufferManager = MakeUnique<FAccelByteCrashReporterBackbufferManager>();
    bbx_initiate_main_modules(static_cast<uint8_t>(BackbufferManager->GetActiveRenderingAPI()));
#else
    // initiate with null renderer
    bbx_initiate_main_modules(2);
#endif

#if BLACKBOX_SDK_USE_DEVICE_INFORMATION_GATHERING
    bbx_start_gather_device_info(&AccelByteCrashReporter::MachineInfoGatherCallback);
#endif

#if BLACKBOX_UE_PS5 || BLACKBOX_UE_PS4
    bbx_config_set_engine_version(TCHAR_TO_UTF8(*FEngineVersion::Current().ToString()));
#endif

    GatherProcessInformation();
    bbx_set_file_compression_function(&AccelByteCrashReporter::ZlibCompress);
#if BLACKBOX_SDK_USE_CRASH_REPORT
    SetSDKInfoCrashContextXML();
#    if BLACKBOX_UE_WINDOWS
    // The Windows crash handler class holds nothing: LoadCoreLibrary registers this module's own
    // OnHandleSystemError hook. Say where the crash report goes instead of constructing it.
    LogWindowsCrashReportPath();
#    else
    // Start up Crash Handler
    CrashHandler = MakeUnique<FAccelByteCrashReporterCrashHandler>();
#    endif
#endif
#if BLACKBOX_SDK_USE_CRASH_VIDEO
    RegisterViewportResizedCallback();
#endif
    FWorldDelegates::OnWorldInitializedActors.AddRaw(this, &FAccelByteCrashReporterModule::OnGameStart);
    FWorldDelegates::OnWorldCleanup.AddRaw(this, &FAccelByteCrashReporterModule::OnGameStop);
#if ENGINE_MAJOR_VERSION == 4
    using Ticker = FTicker;
#else
    using Ticker = FTSTicker;
#endif
    Ticker::GetCoreTicker().AddTicker(FTickerDelegate::CreateRaw(this, &FAccelByteCrashReporterModule::OnEngineTick));

    RegisterFPSDropConsoleCommands();

#if !WITH_EDITOR
    IssueFolder = FPaths::Combine(*FPaths::ProjectSavedDir(), TEXT("Issues"));

    FCoreDelegates::OnPostEngineInit.AddRaw(this, &FAccelByteCrashReporterModule::OnPostEngineInit);
    FCoreDelegates::OnEnginePreExit.AddRaw(this, &FAccelByteCrashReporterModule::OnEnginePreExit);
#endif

#if BLACKBOX_UE_WINDOWS
    bbx_config_set_adt_v1_in_project(bAdtV1InProject);
    bbx_generate_temp_dir();
#endif

#if BLACKBOX_TRACE_CAPTURE_SUPPORTED
    // Trace capture must inject `-trace=` / `-tracefile=` launch args very early
    // (StartupModule runs at PreLoadingScreen), before the engine consumes them.
    // The ADT session id is not known yet — it is delivered later via
    // SetSessionId() from SessionCreatedCallback. The TrackId is injected by the
    // ADT Hub through the ADT_TRACE_TRACK_ID env var; an empty TrackId is fine —
    // the config client logs and skips, and the watcher still runs for manual
    // `-trace=` use.
    {
        const AccelByteCrashReporterSDKInformation TraceInfo = InfoManager->GetSDKInformation();

        blackbox::unreal::tracecapture::FTraceCaptureBootstrap Boot;
        Boot.BaseUrl       = TraceInfo.BaseUrl;
        Boot.Namespace     = TraceInfo.Namespace;
        Boot.TrackId       = FPlatformMisc::GetEnvironmentVariable(TEXT("ADT_TRACE_TRACK_ID"));
        Boot.SessionId     = TEXT("");
        Boot.ApiKey        = TraceInfo.APIKey;
#    if BLACKBOX_UE_WINDOWS
        Boot.Platform      = TEXT("Windows");
#    elif BLACKBOX_UE_MAC
        Boot.Platform      = TEXT("Mac");
#    elif BLACKBOX_UE_LINUX
        Boot.Platform      = TEXT("Linux");
#    endif
        Boot.EngineVersion = FEngineVersion::Current().ToString();
        Boot.SdkVersion    = SDKVersion;

        blackbox::unreal::tracecapture::FAccelByteCrashReporterTraceCapture::Get().Startup(Boot);
    }
#endif

    BBX_LOG_INFO(TEXT("SDK MODULE Startup Module - END"));
}


void FAccelByteCrashReporterModule::OnAccelByteCrashReporterInstallerFinished(bool bSuccess)
{
    if (!bSuccess)
    {
        BBX_LOG_ERROR(
            TEXT("AccelByteCrashReporter helper & reporter installation failed"));
        return;
    }

    BBX_LOG_INFO(
        TEXT("AccelByteCrashReporter helper & reporter installation completed"));

#if WITH_EDITOR
    IssueFolder = FPaths::Combine(*FPaths::ProjectSavedDir(), TEXT("Issues"));

    FCoreDelegates::OnPostEngineInit.AddRaw(this, &FAccelByteCrashReporterModule::OnPostEngineInit);
    FCoreDelegates::OnEnginePreExit.AddRaw(this, &FAccelByteCrashReporterModule::OnEnginePreExit);
#endif
}


void FAccelByteCrashReporterModule::ShutdownModule()
{
    if (!IsModuleLibraryLoaded()) {
        UnregisterSettings();
        return;
    }
    BBX_LOG_INFO(TEXT("SDK MODULE Shutdown Module"));
#if BLACKBOX_TRACE_CAPTURE_SUPPORTED
    blackbox::unreal::tracecapture::FAccelByteCrashReporterTraceCapture::Get().Shutdown();
#endif
    bbx_stop_recording();
    bbx_suspend_shared_mem();
    if (BackbufferManager) {
        BackbufferManager->UnregisterBackbufferCallback();
    }
    UnregisterViewportResizedCallback();
    UnregisterFPSDropConsoleCommands();
    UnregisterSettings();
#if BLACKBOX_UE_XBOXONEGDK || BLACKBOX_UE_XSX
    if (GAccelByteCrashReporterCrashSendInFlight.load()) {
        BBX_LOG_INFO(TEXT("Waiting for background crash send to finish..."));
        int32 WaitIterations = 0;
        while (GAccelByteCrashReporterCrashSendInFlight.load() && WaitIterations++ < 200) {
            FPlatformProcess::Sleep(0.05f);
        }
        if (GAccelByteCrashReporterCrashSendInFlight.load()) {
            BBX_LOG_WARN(TEXT("Background crash send still running after 10s; continuing shutdown"));
        }
    }
#endif
    bbx_shutdown_main_modules();
#if BLACKBOX_UE_PS5 || BLACKBOX_UE_PS4
    blackbox::unreal::destroy_unreal_singleton();
#endif
    BBX_LOG_INFO(TEXT("SDK MODULE Shutdown Module - END"));

    bbx_set_log_callback(nullptr);
}

void FAccelByteCrashReporterModule::OnPostEngineInit()
{
    StartSDK();
}

void FAccelByteCrashReporterModule::OnEnginePreExit()
{
    StopSDK();
}

void FAccelByteCrashReporterModule::StartSDK()
{
    if (!IsModuleLibraryLoaded()) {
        return;
    }
    BBX_LOG_INFO(TEXT("SDK MODULE Start SDK"));
    if (!bEnabledForRun) {
        BBX_LOG_INFO(TEXT("ADT is disabled for this run: no session is created"));
        BBX_LOG_INFO(TEXT("SDK MODULE Start SDK - END"));
        return;
    }
#if WITH_EDITOR
    bbx_clear_pending_tasks();
#endif
    ConfigValidated = bbx_validate_config();
    if (ConfigValidated) {
#if BLACKBOX_UE_XBOXONEGDK || BLACKBOX_UE_XSX
        // Safe to move off-thread: the crash dir is only deleted on success, so an
        // upload that never completes is simply retried on the next launch.
        BBX_LOG_INFO(TEXT("Sending previous crashes (background)..."));
        GAccelByteCrashReporterCrashSendInFlight = true;
        Async(EAsyncExecution::Thread, []() {
            // The SDK scans Persistent Local Storage first, then D:\ (devkit scratch drive, used when the title
            // declares no PLS). A missing D:\ on retail is skipped.
            bbx_send_crash(TCHAR_TO_ANSI(TEXT("D:\\")), nullptr);
            GAccelByteCrashReporterCrashSendInFlight = false;
        });
        BBX_LOG_INFO(TEXT("Fetching default user gamertag"));
        bbx_set_gamertag(FAccelByteCrashReporterInfoManager::GetGamertag().c_str());
#endif
        GatherGPUInformation();
        if (bbx_get_is_feature_enabled_from_env("BLACKBOXSDK_FLAG_CREATE_SESSION_V2")) {
            GatherUserInformation();
        }
#if BLACKBOX_UE_PS4 || BLACKBOX_UE_PS5 || BLACKBOX_UE_XBOXONE || BLACKBOX_UE_XBOXONEGDK || BLACKBOX_UE_XSX
        {
            FString LaunchPlaytestId;
            if (FParse::Value(FCommandLine::Get(), TEXT("bbxplaytestid="), LaunchPlaytestId)
                && !LaunchPlaytestId.IsEmpty()) {
                bbx_config_set_playtest_id(TCHAR_TO_UTF8(*LaunchPlaytestId));
                BBX_LOG_INFO(TEXT("Got Playtest ID from launch argument: %s"), *LaunchPlaytestId);
            }
        }
#endif
        BBX_LOG_INFO(TEXT("Creating Session"));
#if BLACKBOX_WITH_ACCELBYTE_SDK
        {
            // The ADT session ID is the AGS Flight ID (one per process), so ADT sessions line up with AGS logs.
            const FString FlightId = FAccelByteUtilities::GetFlightId();
            if (bbx_set_session_id(TCHAR_TO_UTF8(*FlightId)) == static_cast<error_code>(blackbox::error::code::NO_ERROR_)) {
                BBX_LOG_INFO(TEXT("Using AGS Flight ID %s as the session ID"), *FlightId);
            }
            else {
                BBX_LOG_WARN(TEXT("AGS Flight ID '%s' is not a UUID; a generated session ID is used instead"), *FlightId);
            }
        }
#endif
        AccelByteCrashReporterSDKInformation Info = InfoManager->GetSDKInformation();

// NOTE: XBOX always returned empty device id by unreal
#if BLACKBOX_UE_XBOXONEGDK || BLACKBOX_UE_XSX || BLACKBOX_UE_XBOXONE
        FString BbxDeviceId = UTF8_TO_TCHAR(bbx_config_get_device_id());
#else
        // Device ID by Unreal
        bbx_generate_device_id("unreal", &FAccelByteCrashReporterModule::BBXGenerateDeviceIdCallback);
        FString BbxDeviceId = UTF8_TO_TCHAR(bbx_config_get_device_id());
#endif
        if (BbxDeviceId.IsEmpty()) {
            // Device ID by default AccelByteCrashReporter
            bbx_generate_device_id("", &FAccelByteCrashReporterModule::BBXGenerateDeviceIdCallback);
            BbxDeviceId = UTF8_TO_TCHAR(bbx_config_get_device_id());
        }
        BBX_LOG_INFO(TEXT("DeviceID: [%s]"), *BbxDeviceId);

        CheckAndSetAccelByteAccount();

#if BLACKBOX_SDK_USE_SESSION_CREATION
        if (GIsEditor) {
            bbx_start_new_session_on_editor(&AccelByteCrashReporter::SessionCreatedCallback, &AccelByteCrashReporter::OnPlaytestIdRetrieved);
        }
        else {
            bbx_start_new_session(&AccelByteCrashReporter::SessionCreatedCallback, &AccelByteCrashReporter::OnPlaytestIdRetrieved);
        }
#endif

#if BLACKBOX_UE_WINDOWS
        // One background scan per start: crashes the Crash Report Client did not send to AGS get an AGS copy.
        if (GetDefault<UAccelByteCrashReporterSettings>()->EnableCrashReporter != AccelByteCrashReporterConfigValE::OFF
            && !Info.BaseUrl.IsEmpty() && !Info.Namespace.IsEmpty() && !Info.ClientId.IsEmpty()) {
            FAccelByteCrashReporterCrashCopy::FTarget Target;
            Target.BaseUrl = Info.BaseUrl;
            Target.Namespace = Info.Namespace;
            Target.ClientId = Info.ClientId;
            Target.Version = SDKVersion;
            FAccelByteCrashReporterCrashCopy::StartScan(Target);
        }
#endif
    }
    else {
        BBX_LOG_WARN(TEXT("AGS Crash Reporter configuration is invalid"));
    }
    BBX_LOG_INFO(TEXT("SDK MODULE Start SDK - END"));
}

void FAccelByteCrashReporterModule::StopSDK()
{
    if (!IsModuleLibraryLoaded()) {
        return;
    }
    BBX_LOG_INFO(TEXT("SDK MODULE Stop SDK"));
    if (ConfigValidated) {
        bbx_stop_profiling();
        InfoManager->ResetKeyInformation();
        bbx_clear_pending_tasks();
        bbx_stop_log_streaming();
    }
#if BLACKBOX_TRACE_CAPTURE_SUPPORTED
    // Stop the trace-capture watcher. The auto trace is uploaded by the Hub after
    // the process exits/crashes (via the handoff sidecar), so there is no
    // post-session drain window here.
    blackbox::unreal::tracecapture::FAccelByteCrashReporterTraceCapture::Get().OnSessionEnd();
#endif
    BBX_LOG_INFO(TEXT("SDK MODULE Stop SDK - END"));
}

[[deprecated]] void FAccelByteCrashReporterModule::Start()
{
}
[[deprecated]] void FAccelByteCrashReporterModule::Stop()
{
}

// The plugin always shows one settings page, "AGS Crash Reporter". The name is kept in one place
// because Register and Unregister must use the same one.
#if WITH_EDITOR
static const TCHAR* GetAccelByteCrashReporterSettingsSectionName()
{
    return TEXT("AGS Crash Reporter");
}
#endif

static const TCHAR* const AccelByteSdkSettingsSection = TEXT("/Script/AccelByteUe4Sdk.AccelByteSettings");

static FString ReadAccelByteSdkSetting(const TCHAR* Key)
{
    FString Value{};
    GConfig->GetString(AccelByteSdkSettingsSection, Key, Value, GEngineIni);
    return Value.TrimStartAndEnd();
}

static void RefreshInheritedAccelByteSettings(UAccelByteCrashReporterSettings* Settings)
{
    Settings->InheritedNamespace = ReadAccelByteSdkSetting(TEXT("Namespace"));
    Settings->InheritedClientId = ReadAccelByteSdkSetting(TEXT("ClientId"));
    Settings->InheritedBaseUrl = ReadAccelByteSdkSetting(TEXT("BaseUrl"));
}

#if WITH_EDITOR
static FString ReadStringPropertyOf(UObject* Object, const TCHAR* Name)
{
    const auto* Property = Object->GetClass()->FindPropertyByName(Name);
    if (Property == nullptr || Property->GetCPPType() != TEXT("FString")) {
        return FString{};
    }
    return Property->ContainerPtrToValuePtr<FString>(Object)->TrimStartAndEnd();
}
#endif

#if WITH_EDITOR
// Unreal reports Windows crashes through its own Crash Report Client, which only takes a URL, so a merged
// build points it at ADT v2. The project's DefaultEngine.ini is the copy packaged builds carry; the
// in-memory value covers crashes in this editor session. An empty Url removes the value, but only if it
// is one this SDK wrote. Only the AGS URL counts as this plugin's own: a studio's own crash endpoint and
// ADT v1's crash URL are never replaced or removed.
static const TCHAR* const AdtCrashReportPathMarker = TEXT("/adt-core/v1/public/namespaces/");

static bool IsAdtCrashReportUrl(const FString& Value)
{
    return Value.Contains(AdtCrashReportPathMarker);
}

// A DataRouterUrl line with nothing after the equals sign (or only quotes) holds no URL, so it is
// not a studio endpoint worth protecting.
static bool IsEmptyDataRouterValue(const FString& Line)
{
    FString LineKey{};
    FString LineValue{};
    if (!Line.Split(TEXT("="), &LineKey, &LineValue)) {
        return false;
    }
    return LineValue.TrimStartAndEnd().TrimQuotes().IsEmpty();
}

static void SyncCrashReportClientUrl(const FString& Url)
{
    const TCHAR* Section = TEXT("CrashReportClient");
    const TCHAR* Key = TEXT("DataRouterUrl");

    FString Current{};
    GConfig->GetString(Section, Key, Current, GEngineIni);
    const bool bCurrentIsOurs = IsAdtCrashReportUrl(Current);
    if (!Current.IsEmpty() && !bCurrentIsOurs) {
        if (!Url.IsEmpty()) {
            BBX_LOG_WARN(TEXT("DataRouterUrl already points at %s; leaving it, so ADT will not receive Unreal crashes"), *Current);
        }
        return;
    }
    if (Url.IsEmpty()) {
        if (bCurrentIsOurs) {
            GConfig->RemoveKey(Section, Key, GEngineIni);
        }
    }
    else {
        GConfig->SetString(Section, Key, *Url, GEngineIni);
    }

    const FString Path = FPaths::ConvertRelativePathToFull(FPaths::ProjectConfigDir() / TEXT("DefaultEngine.ini"));
    TArray<FString> Lines;
    FFileHelper::LoadFileToStringArray(Lines, *Path);

    const FString Wanted = FString::Printf(TEXT("%s=\"%s\""), Key, *Url);
    int32 SectionLine = INDEX_NONE;
    int32 KeyLine = INDEX_NONE;
    for (int32 Index = 0; Index < Lines.Num(); ++Index) {
        const FString Trimmed = Lines[Index].TrimStartAndEnd();
        if (Trimmed.StartsWith(TEXT("["))) {
            if (SectionLine != INDEX_NONE) {
                break;
            }
            if (Trimmed.Equals(FString::Printf(TEXT("[%s]"), Section), ESearchCase::IgnoreCase)) {
                SectionLine = Index;
            }
            continue;
        }
        FString LineKey{};
        FString LineValue{};
        if (SectionLine != INDEX_NONE && Trimmed.Split(TEXT("="), &LineKey, &LineValue)
            && LineKey.TrimEnd().Equals(Key, ESearchCase::IgnoreCase)) {
            KeyLine = Index;
        }
    }

    bool bChanged = false;
    if (Url.IsEmpty()) {
        if (KeyLine != INDEX_NONE && IsAdtCrashReportUrl(Lines[KeyLine])) {
            Lines.RemoveAt(KeyLine);
            bChanged = true;
        }
    }
    else if (KeyLine != INDEX_NONE) {
        if (!IsEmptyDataRouterValue(Lines[KeyLine]) && !IsAdtCrashReportUrl(Lines[KeyLine])) {
            BBX_LOG_WARN(TEXT("DataRouterUrl in %s is the studio's own; leaving it"), *Path);
            return;
        }
        if (Lines[KeyLine].TrimStartAndEnd() != Wanted) {
            Lines[KeyLine] = Wanted;
            bChanged = true;
        }
    }
    else if (SectionLine != INDEX_NONE) {
        Lines.Insert(Wanted, SectionLine + 1);
        bChanged = true;
    }
    else {
        if (Lines.Num() > 0 && !Lines.Last().TrimStartAndEnd().IsEmpty()) {
            Lines.Add(FString{});
        }
        Lines.Add(FString::Printf(TEXT("[%s]"), Section));
        Lines.Add(Wanted);
        bChanged = true;
    }

    if (!bChanged) {
        return;
    }
    if (FFileHelper::SaveStringArrayToFile(Lines, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)) {
        BBX_LOG_INFO(
            TEXT("%s Crash Report Client DataRouterUrl in %s"), Url.IsEmpty() ? TEXT("Removed") : TEXT("Set"), *Path);
    }
    else {
        BBX_LOG_WARN(TEXT("Could not write the Crash Report Client DataRouterUrl to %s (read-only?)"), *Path);
    }
}
#endif

void FAccelByteCrashReporterModule::RegisterSettings()
{
    UAccelByteCrashReporterSettings* AccelByteCrashReporterSettings = GetMutableDefault<UAccelByteCrashReporterSettings>();
    if (IsModuleLibraryLoaded()) {
        AccelByteCrashReporterSettings->InitializeLocalConfigProperties();
    }

    // When the AccelByte SDK ships alongside us, the page switches to its merged layout and
    // takes the credentials from the AccelByte SDK settings. ModuleExists rather than
    // IsModuleLoaded so this does not depend on module load order, and rather than
    // IPluginManager::FindPlugin because both modules live in one plugin once merged.
    AccelByteCrashReporterSettings->HideMergedAccelByteSettings =
        FModuleManager::Get().ModuleExists(TEXT("AccelByteUe4Sdk"));
    if (AccelByteCrashReporterSettings->HideMergedAccelByteSettings) {
        RefreshInheritedAccelByteSettings(AccelByteCrashReporterSettings);
        AccelByteCrashReporterSettings->EnableLog = true;
        AccelByteCrashReporterSettings->LogSeverity = AccelByteCrashReporterLogSeverity::INFO;
        AccelByteCrashReporterSettings->EnableStoreCrashVideo = AccelByteCrashReporterConfigValE::OFF;
    }

    // Absolute: GConfig warns on every access through a relative path and asks callers
    // to normalize first, which was 12 warnings per editor session in the game log.
    FString AccelByteCrashReporterConfig =
        AccelByteCrashReporterIniPath();
    bool isSDKEnabled;
    if (GConfig->GetBool(TEXT("AccelByteCrashReporterSettings"), TEXT("Enable"), isSDKEnabled, AccelByteCrashReporterConfig)) {
        AccelByteCrashReporterSettings->HideIssueReporterSettings = !isSDKEnabled;
    }
#if WITH_EDITOR
    if (ISettingsModule* SettingsModule = FModuleManager::GetModulePtr<ISettingsModule>("Settings")) {
        const TCHAR* SectionName = GetAccelByteCrashReporterSettingsSectionName();
        const FText SectionDescription =
            AccelByteCrashReporterSettings->HideMergedAccelByteSettings
                ? FText::FromString(TEXT("ADT settings. Namespace, client ID and base URL come from "
                                         "AccelByte Unreal Engine 4 Client SDK."))
                : FText::FromString(TEXT("Setup your plugin."));
        SettingsModule->RegisterSettings(
            TEXT("Project"),
            TEXT("Plugins"),
            SectionName,
            FText::FromString(SectionName),
            SectionDescription,
            AccelByteCrashReporterSettings);
    }
    OnPropertyChangedDelegateHandle =
        FCoreUObjectDelegates::OnObjectPropertyChanged.AddRaw(this, &FAccelByteCrashReporterModule::OnPropertyChanged);
#endif
}

void FAccelByteCrashReporterModule::UnregisterSettings()
{
#if WITH_EDITOR
    if (ISettingsModule* SettingsModule = FModuleManager::GetModulePtr<ISettingsModule>("Settings")) {
        SettingsModule->UnregisterSettings(
            TEXT("Project"), TEXT("Plugins"), GetAccelByteCrashReporterSettingsSectionName());
    }
    FCoreUObjectDelegates::OnObjectPropertyChanged.Remove(OnPropertyChangedDelegateHandle);
#endif
}

bool FAccelByteCrashReporterModule::LoadSettings()
{
    AccelByteCrashReporterSDKInformation SDKInfo;
    SDKInfo.BaseUrl = TEXT(__BLACKBOX_BASE_URL__);
    SDKInfo.IamUrl = FString(TEXT(__BLACKBOX_BASE_URL__)) + TEXT("/iam");
    SDKInfo.DownloadURL = TEXT(__BLACKBOX_DOWNLOAD_URL__);
    SDKInfo.LatestReleaseURL = TEXT(__BLACKBOX_RELEASE_INFO_URL__);
    bool ExperimentalServerBuildIdFeature = GetDefault<UAccelByteCrashReporterSettings>()->ExperimentalServerBuildIdFeature;
    bool IsExperimentalServerBuildIdFeatureActive = IsRunningDedicatedServer() && ExperimentalServerBuildIdFeature;
    SDKInfo.IsRunningAsServer = IsRunningDedicatedServer();
    if (SDKInfo.IsRunningAsServer) {
        BBX_LOG_INFO(TEXT("AGS Crash Reporter is running under a server entity."));
    }
    else {
        BBX_LOG_INFO(TEXT("AGS Crash Reporter is running under a client entity."));
    }
#if WITH_EDITOR
    SDKInfo.CoreSDKConfigPath = FPaths::ProjectConfigDir() / TEXT("DefaultAccelByteCrashReporter.ini");
#elif BLACKBOX_UE_WINDOWS
    SDKInfo.CoreSDKConfigPath = FPaths::GeneratedConfigDir() / TEXT("AccelByteCrashReporter") / TEXT("DefaultAccelByteCrashReporter.ini");
#else
    SDKInfo.CoreSDKConfigPath = TEXT("");
#endif

    // Set when Config/AccelByteCrashReporter.ini supplies Enable, so the merged AccelByte settings
    // page below does not override what the release pipeline injected.
    bool bIsEnableFromAccelByteCrashReporterIni = false;

    // Absolute: GConfig warns on every access through a relative path and asks callers
    // to normalize first, which was 12 warnings per editor session in the game log.
    FString AccelByteCrashReporterConfig =
        AccelByteCrashReporterIniPath();
    if (FPaths::FileExists(AccelByteCrashReporterConfig)) {
        if (GConfig->GetBool(TEXT("AccelByteCrashReporterSettings"), TEXT("Enable"), SDKInfo.IsEnable, AccelByteCrashReporterConfig)) {
            bIsEnableFromAccelByteCrashReporterIni = true;
            UE_LOG(
                LogAccelByteCrashReporter,
                Log,
                TEXT("AccelByteCrashReporter Setting to override AccelByteCrashReporter is exist. Enable AccelByteCrashReporter = %s"),
                SDKInfo.IsEnable ? TEXT("TRUE") : TEXT("FALSE"));

            const FString ForceEnableSDKEnvironmentVariable =
                FGenericPlatformMisc::GetEnvironmentVariable(TEXT("FORCE_ENABLE_BLACKBOX_SDK"));
            if (!ForceEnableSDKEnvironmentVariable.IsEmpty()) {
                if (ForceEnableSDKEnvironmentVariable == TEXT("1")) {
                    SDKInfo.IsEnable = true;
                    UE_LOG(
                        LogAccelByteCrashReporter,
                        Log,
                        TEXT("AccelByteCrashReporter Environment Variable to force enable AccelByteCrashReporter exists. Enable AccelByteCrashReporter "
                             "= "
                             "True"));
                }
            }
        }
        if (!GConfig->GetString(TEXT("AccelByteCrashReporterSettings"), TEXT("APIKey"), SDKInfo.APIKey, AccelByteCrashReporterConfig)) {
            UE_LOG(
                LogAccelByteCrashReporter,
                Log,
                TEXT("Missing APIKey value from AccelByteCrashReporter.ini, fallback to the entry in DefaultEngine.ini"));
            SDKInfo.APIKey = TEXT("");
            AccelByteCrashReporter::IsAPIKeyOverriden = false;
        }
        if (!GConfig->GetString(TEXT("AccelByteCrashReporterSettings"), TEXT("ClientId"), SDKInfo.ClientId, AccelByteCrashReporterConfig)) {
            SDKInfo.ClientId = TEXT("");
        }
        if (!GConfig->GetString(
                TEXT("AccelByteCrashReporterSettings"), TEXT("GameVersionID"), SDKInfo.GameVersionId, AccelByteCrashReporterConfig)) {
            UE_LOG(
                LogAccelByteCrashReporter,
                Log,
                TEXT("Missing GameVersionId value from AccelByteCrashReporter.ini, fallback to the entry in DefaultEngine.ini"));
            SDKInfo.GameVersionId = TEXT("");
            AccelByteCrashReporter::IsGameVersionIDOverriden = false;
        }
        if (!GConfig->GetString(TEXT("AccelByteCrashReporterSettings"), TEXT("Namespace"), SDKInfo.Namespace, AccelByteCrashReporterConfig)) {
            UE_LOG(
                LogAccelByteCrashReporter,
                Log,
                TEXT("Missing Namespace value from AccelByteCrashReporter.ini, fallback to the entry in DefaultEngine.ini"));
            SDKInfo.Namespace = TEXT("");
            AccelByteCrashReporter::IsNamespaceOverriden = false;
        }
        if (SDKInfo.BuildId.IsEmpty()) {
            FString BuildId{};

            if (!IsExperimentalServerBuildIdFeatureActive) {
                if (!GConfig->GetString(TEXT("AccelByteCrashReporterSettings"), TEXT("BuildID"), BuildId, AccelByteCrashReporterConfig)) {
                    BuildId = TEXT("");
                }
            }
            else {
                if (!GConfig->GetString(TEXT("AccelByteCrashReporterSettings"), TEXT("ServerBuildID"), BuildId, AccelByteCrashReporterConfig)) {
                    BuildId = TEXT("");
                }
            }

            SDKInfo.BuildId = BuildId;
        }
        if (!GConfig->GetBool(TEXT("AccelByteCrashReporterSettings"), TEXT("LiveBuild"), SDKInfo.IsLiveBuild, AccelByteCrashReporterConfig)) {
            SDKInfo.IsLiveBuild = false;
        }
        if (SDKInfo.IsEnable) {
            if (!GConfig->GetBool(
                    TEXT("AccelByteCrashReporterSettings"),
                    TEXT("EnableIssueReporter"),
                    SDKInfo.EnableIssueReporter,
                    AccelByteCrashReporterConfig)) {
                SDKInfo.EnableIssueReporter = GetDefault<UAccelByteCrashReporterSettings>()->EnableIssueReporter;
            }

            FString IssueHotkeyStr{};
            if (GConfig->GetString(
                    TEXT("AccelByteCrashReporterSettings"), TEXT("IssueReporterHotkey"), IssueHotkeyStr, AccelByteCrashReporterConfig)) {
                FInputChord LoadedInputChord = AccelByteCrashReporterIssueReporter::DeserializeInputChord(IssueHotkeyStr);
                if (LoadedInputChord.IsValidChord() && !AccelByteCrashReporterIssueReporter::IsChordUsedAsMappings(LoadedInputChord) &&
                    AccelByteCrashReporterIssueReporter::GetKeyCodes(LoadedInputChord.Key)) {
                    SDKInfo.IssueReporterHotkey = LoadedInputChord;
                }
                else {
                    BBX_LOG_WARN(TEXT("Problem encountered with loaded hotkey, using default Issue Reporter Hotkey"));
                    SDKInfo.IssueReporterHotkey = GetDefault<UAccelByteCrashReporterSettings>()->IssueReporterHotkey;
                }
            }
            else {
                SDKInfo.IssueReporterHotkey = GetDefault<UAccelByteCrashReporterSettings>()->IssueReporterHotkey;
            }

            FString RecHotkeyStr{};
            if (GConfig->GetString(
                    TEXT("AccelByteCrashReporterSettings"), TEXT("VideoRecordingHotkey"), RecHotkeyStr, AccelByteCrashReporterConfig)) {
                FInputChord LoadedRecChord = AccelByteCrashReporterIssueReporter::DeserializeInputChord(RecHotkeyStr);
                if (LoadedRecChord.IsValidChord() && AccelByteCrashReporterIssueReporter::GetKeyCodes(LoadedRecChord.Key)) {
                    SDKInfo.VideoRecordingHotkey = LoadedRecChord;
                }
                else {
                    BBX_LOG_WARN(TEXT("Problem encountered with loaded video recording hotkey, using default (F9)"));
                    SDKInfo.VideoRecordingHotkey = GetDefault<UAccelByteCrashReporterSettings>()->VideoRecordingHotkey;
                }
            }
            else {
                SDKInfo.VideoRecordingHotkey = GetDefault<UAccelByteCrashReporterSettings>()->VideoRecordingHotkey;
            }

            if (!GConfig->GetBool(
                    TEXT("AccelByteCrashReporterSettings"),
                    TEXT("UseUnrealToCaptureScreenshot"),
                    SDKInfo.UseUnrealToCaptureScreenshot,
                    AccelByteCrashReporterConfig)) {
                SDKInfo.UseUnrealToCaptureScreenshot = GetDefault<UAccelByteCrashReporterSettings>()->UseUnrealToCaptureScreenshot;
            }
            if (!GConfig->GetBool(
                    TEXT("AccelByteCrashReporterSettings"),
                    TEXT("IncludeGameLogInIssueReport"),
                    SDKInfo.IncludeGameLogInIssueReport,
                    AccelByteCrashReporterConfig)) {
                SDKInfo.IncludeGameLogInIssueReport = GetDefault<UAccelByteCrashReporterSettings>()->IncludeGameLogInIssueReport;
            }
            if (!GConfig->GetBool(
                    TEXT("AccelByteCrashReporterSettings"),
                    TEXT("EnableVideoReporter"),
                    SDKInfo.EnableVideoReporter,
                    AccelByteCrashReporterConfig)) {
                SDKInfo.EnableVideoReporter = GetDefault<UAccelByteCrashReporterSettings>()->EnableVideoReporter;
            }
            {
                int32 VideoMaxDurationSecVal = GetDefault<UAccelByteCrashReporterSettings>()->VideoMaxDurationSec;
                GConfig->GetInt(
                    TEXT("AccelByteCrashReporterSettings"), TEXT("VideoMaxDurationSec"), VideoMaxDurationSecVal, AccelByteCrashReporterConfig);
                SDKInfo.VideoMaxDurationSec = VideoMaxDurationSecVal;
            }
        }
        else {
            SDKInfo.EnableIssueReporter = false;
        }

#if WITH_EDITOR
        // register settings detail panel customization
        FPropertyEditorModule& PropertyModule =
            FModuleManager::LoadModuleChecked<FPropertyEditorModule>("PropertyEditor");
        PropertyModule.RegisterCustomClassLayout(
            UAccelByteCrashReporterSettings::StaticClass()->GetFName(),
            FOnGetDetailCustomizationInstance::CreateStatic(&FAccelByteCrashReporterSettingsCustomization::MakeInstance));
#endif
    }
    else {
        BBX_LOG_WARN(TEXT("AccelByteCrashReporter.ini file isn't present, fallback to the entries in DefaultEngine.ini"));
        AccelByteCrashReporter::IsNamespaceOverriden = false;
        AccelByteCrashReporter::IsGameVersionIDOverriden = false;
        AccelByteCrashReporter::IsAPIKeyOverriden = false;
    }
    const bool bMergedWithAccelByteSdk = GetDefault<UAccelByteCrashReporterSettings>()->HideMergedAccelByteSettings;
    if (!bMergedWithAccelByteSdk) {
        if (SDKInfo.APIKey.IsEmpty()) {
            BBX_LOG_INFO(TEXT("Get APIKey entry from DefaultEngine.ini"));
            SDKInfo.APIKey = GetDefault<UAccelByteCrashReporterSettings>()->APIKey;
        }
        if (SDKInfo.ClientId.IsEmpty()) {
            BBX_LOG_INFO(TEXT("Get ClientId entry from DefaultEngine.ini"));
            SDKInfo.ClientId = GetDefault<UAccelByteCrashReporterSettings>()->ClientId;
        }
        if (SDKInfo.Namespace.IsEmpty()) {
            BBX_LOG_INFO(TEXT("Get Namespace entry from DefaultEngine.ini"));
            SDKInfo.Namespace = GetDefault<UAccelByteCrashReporterSettings>()->Namespace;
        }
        if (SDKInfo.GameVersionId.IsEmpty()) {
            BBX_LOG_INFO(TEXT("Get GameVersionId entry from DefaultEngine.ini"));
            SDKInfo.GameVersionId = GetDefault<UAccelByteCrashReporterSettings>()->GameVersionID;
        }
        if (SDKInfo.BuildId.IsEmpty()) {
            const TCHAR* BuildIdKey = IsExperimentalServerBuildIdFeatureActive ? TEXT("ServerBuildID") : TEXT("BuildID");
            if (GConfig->GetString(TEXT("/Script/AccelByteCrashReporter.AccelByteCrashReporterSettings"), BuildIdKey,
                    SDKInfo.BuildId, GEngineIni)) {
                BBX_LOG_INFO(TEXT("Get BuildId entry from DefaultEngine.ini"));
            }
        }
    }

    // Shared credentials come from the AccelByte SDK's own settings, so a project that ships both
    // only fills them in once. The client secret is never read: adt-core authenticates with Basic "<clientId>:".
    // Resolved by literal section name through GConfig rather than a module
    // dependency, so the standalone AccelByteCrashReporter plugin still builds where AccelByteUe4Sdk is absent.
    {
        const TCHAR* AccelByteSettingsSection = TEXT("/Script/AccelByteUe4Sdk.AccelByteSettings");
        if (SDKInfo.ClientId.IsEmpty()
            && GConfig->GetString(AccelByteSettingsSection, TEXT("ClientId"), SDKInfo.ClientId, GEngineIni)) {
            BBX_LOG_INFO(TEXT("Get ClientId entry from AccelByte SDK settings"));
        }
        if (SDKInfo.Namespace.IsEmpty()
            && GConfig->GetString(AccelByteSettingsSection, TEXT("Namespace"), SDKInfo.Namespace, GEngineIni)) {
            BBX_LOG_INFO(TEXT("Get Namespace entry from AccelByte SDK settings"));
        }
        if (bMergedWithAccelByteSdk) {
            FString AccelByteBaseUrl = ReadAccelByteSdkSetting(TEXT("BaseUrl"));
            AccelByteBaseUrl.RemoveFromEnd(TEXT("/"));
            // An unquoted https://host is cut at the colon by the ini parser and reads as "https:".
            const int32 SchemeEnd = AccelByteBaseUrl.Find(TEXT("://"));
            const bool bHasHost = SchemeEnd != INDEX_NONE && AccelByteBaseUrl.Len() > SchemeEnd + 3;
            if (!AccelByteBaseUrl.IsEmpty() && !bHasHost) {
                BBX_LOG_WARN(TEXT("BaseUrl \"%s\" has no host; quote it in DefaultEngine.ini: BaseUrl=\"https://<host>\""),
                    *AccelByteBaseUrl);
                SDKInfo.BaseUrl.Empty();
                SDKInfo.IamUrl.Empty();
            }
            else if (!AccelByteBaseUrl.IsEmpty()) {
                SDKInfo.BaseUrl = AccelByteBaseUrl;
                SDKInfo.IamUrl = AccelByteBaseUrl + TEXT("/iam");
                BBX_LOG_INFO(TEXT("Get BaseUrl entry from AccelByte SDK settings: %s"), *SDKInfo.BaseUrl);
            }
            else {
                SDKInfo.BaseUrl.Empty();
                SDKInfo.IamUrl.Empty();
                BBX_LOG_WARN(TEXT("BaseUrl not set in the AccelByte SDK settings"));
            }
        }
    }

    if (SDKInfo.Namespace.IsEmpty()) {
        BBX_LOG_WARN(TEXT("Namespace not set"));
    }
    else {
        BBX_LOG_INFO(TEXT("Namespace    : %s"), *SDKInfo.Namespace);
    }

    if (!bMergedWithAccelByteSdk) {
        if (SDKInfo.GameVersionId.IsEmpty()) {
            BBX_LOG_WARN(TEXT("Version ID not set"));
        }
        else {
            BBX_LOG_INFO(TEXT("Version ID   : %s"), *SDKInfo.GameVersionId);
        }
    }

    if (SDKInfo.IsEnable) {
        if (!SDKInfo.IssueReporterHotkey.IsValidChord()) {
            BBX_LOG_WARN(TEXT("Issue Reporter hotkey not set, using default value..."));
            SDKInfo.IssueReporterHotkey = GetDefault<UAccelByteCrashReporterSettings>()->IssueReporterHotkey;
        }
    }

    GetMutableDefault<UAccelByteCrashReporterSettings>()->InitializeNeedToRestartOnChangeProperties();

    if (!bMergedWithAccelByteSdk) {
        FString DetectedBuildIdText = IsExperimentalServerBuildIdFeatureActive ? "Build ID (Server)" : "Build ID";
        if (SDKInfo.BuildId.IsEmpty()) {
            BBX_LOG_WARN(TEXT("%s not set"), *DetectedBuildIdText);
        }
        else {
            BBX_LOG_INFO(TEXT("%s     : %s"), *DetectedBuildIdText, *SDKInfo.BuildId);
        }
    }

    if (!GConfig->GetString(
            TEXT("/Script/EngineSettings.GeneralProjectSettings"), TEXT("ProjectID"), SDKInfo.ProjectId, GGameIni)) {
        UE_LOG(
            LogAccelByteCrashReporter,
            Warning,
            TEXT("Cannot run SDK, Missing ProjectID in [/Script/EngineSettings.GeneralProjectSettings] of "
                 "DefaultGame.ini"));
        return false;
    }
    if (GetDefault<UAccelByteCrashReporterSettings>()->EnableLog &&
        static_cast<uint8>(GetDefault<UAccelByteCrashReporterSettings>()->LogSeverity) > 0) {
        EnableLog(true);
        SetLogCallbackSeverity(static_cast<uint8>(GetDefault<UAccelByteCrashReporterSettings>()->LogSeverity));
    }
    else if (static_cast<uint8>(GetDefault<UAccelByteCrashReporterSettings>()->LogSeverity) == 0) {
        GetMutableDefault<UAccelByteCrashReporterSettings>()->EnableLog = true;
        EnableLog(true);
        GetMutableDefault<UAccelByteCrashReporterSettings>()->LogSeverity = AccelByteCrashReporterLogSeverity::WARNING;
        SetLogCallbackSeverity(static_cast<uint8>(AccelByteCrashReporterLogSeverity::WARNING));
    }

    // NOTE: Load the UI settings correctly.
    auto EngineIniSettings = GetMutableDefault<UAccelByteCrashReporterSettings>();
    FString EnableBasicProfilingStr;
    GConfig->GetString(
        TEXT("/Script/AccelByteCrashReporter.AccelByteCrashReporterSettings"),
        TEXT("EnableBasicProfiling"),
        EnableBasicProfilingStr,
        GEngineIni
    );
    EngineIniSettings->EnableBasicProfiling = AccelByteCrashReporterConsoleCommand::ConvertConfigStringToEnum(EnableBasicProfilingStr);

    FString EnableCrashReporterStr;
    GConfig->GetString(
        TEXT("/Script/AccelByteCrashReporter.AccelByteCrashReporterSettings"),
        TEXT("EnableCrashReporter"),
        EnableCrashReporterStr,
        GEngineIni
    );
    EngineIniSettings->EnableCrashReporter = AccelByteCrashReporterConsoleCommand::ConvertConfigStringToEnum(EnableCrashReporterStr);

    FString EnableHardwareInfoGatheringStr;
    GConfig->GetString(
        TEXT("/Script/AccelByteCrashReporter.AccelByteCrashReporterSettings"),
        TEXT("EnableHardwareInformationGathering"),
        EnableHardwareInfoGatheringStr,
        GEngineIni
    );
    EngineIniSettings->EnableHardwareInformationGathering = AccelByteCrashReporterConsoleCommand::ConvertConfigStringToEnum(EnableHardwareInfoGatheringStr);

    FString EnableCrashVideoStr;
    GConfig->GetString(
        TEXT("/Script/AccelByteCrashReporter.AccelByteCrashReporterSettings"),
        TEXT("EnableStoreCrashVideo"),
        EnableCrashVideoStr,
        GEngineIni
    );
    EngineIniSettings->EnableStoreCrashVideo = AccelByteCrashReporterConsoleCommand::ConvertConfigStringToEnum(EnableCrashVideoStr);

    // Merged with the AccelByte SDK, the ADT switches and the optional version and build come
    // from this page's merged rows; the standalone rows are hidden and ignored.
    // Precedence: Config/AccelByteCrashReporter.ini (release pipeline) > this page.
    {
        const UAccelByteCrashReporterSettings* Page = GetDefault<UAccelByteCrashReporterSettings>();
        if (Page->HideMergedAccelByteSettings) {
            bbx_config_set_adt_core(true);

            if (!bIsEnableFromAccelByteCrashReporterIni) {
                SDKInfo.IsEnable = Page->bEnableAdt;
            }
            BBX_LOG_INFO(TEXT("Enable ADT   : %s"), SDKInfo.IsEnable ? TEXT("TRUE") : TEXT("FALSE"));

            EngineIniSettings->EnableBasicProfiling = AccelByteCrashReporterConfigValE::OFF;
            EngineIniSettings->EnableCrashReporter =
                Page->bAdtEnableCrashReporter ? AccelByteCrashReporterConfigValE::ON : AccelByteCrashReporterConfigValE::OFF;
            EngineIniSettings->EnableStoreCrashVideo = AccelByteCrashReporterConfigValE::OFF;
            bbx_config_set_adt_local_fps_drop(Page->bAdtEnableFpsDrop);

            if (!AccelByteCrashReporter::IsGameVersionIDOverriden) {
                SDKInfo.GameVersionId = Page->AdtVersion.TrimStartAndEnd();
            }
            if (SDKInfo.BuildId.IsEmpty()) {
                SDKInfo.BuildId = Page->AdtBuild.TrimStartAndEnd();
            }
            BBX_LOG_INFO(
                TEXT("Version ID   : %s"),
                SDKInfo.GameVersionId.IsEmpty() ? TEXT("(not set)") : *SDKInfo.GameVersionId);
            BBX_LOG_INFO(TEXT("Build ID     : %s"), SDKInfo.BuildId.IsEmpty() ? TEXT("(not set)") : *SDKInfo.BuildId);

#if WITH_EDITOR
            if (!IsRunningCommandlet()) {
                const bool bReportCrashes = SDKInfo.IsEnable && Page->bAdtEnableCrashReporter;
                const bool bHaveTarget =
                    !SDKInfo.BaseUrl.IsEmpty() && !SDKInfo.Namespace.IsEmpty() && !SDKInfo.ClientId.IsEmpty();
                if (bReportCrashes && !bHaveTarget) {
                    BBX_LOG_WARN(TEXT("Crash Report Client not pointed at ADT: base URL, namespace or client ID is missing"));
                }
                // Next to ADT v1 the Crash Report Client keeps ADT v1's URL. An empty URL here writes nothing and
                // removes only an AGS URL this plugin wrote earlier; AGS gets its copy at the next start.
                const bool bAdtV1Enabled = AccelByteCrashReporterIsAdtV1Enabled();
                if (bAdtV1Enabled) {
                    BBX_LOG_INFO(TEXT("ADT v1 (BlackBoxSDK) is enabled: the Crash Report Client keeps its URL; AGS gets a copy of each crash at the next start")); // rename_plugin: keep
                }
                SyncCrashReportClientUrl(
                    bReportCrashes && bHaveTarget && !bAdtV1Enabled
                        ? FString::Printf(
                              TEXT("%s/adt-core/v1/public/namespaces/%s/crashreport/%s"),
                              *SDKInfo.BaseUrl,
                              *SDKInfo.Namespace,
                              *SDKInfo.ClientId)
                        : FString{});
            }
#endif

            if (GIsEditor && SDKInfo.IsEnable && Page->bAdtSkipSessionInEditor) {
                SDKInfo.IsEnable = false;
                BBX_LOG_INFO(TEXT("Skip Session in Editor is on: ADT is not started for this editor run"));
            }
        }

        // Push the resolved tri-states into the native local config, the same way the
        // editor does when these are edited by hand.
        EngineIniSettings->ApplyLocalConfigProperties();
    }

    EngineIniSettings->SaveConfig(CPF_Config, *EngineIniSettings->GetDefaultConfigFilename());

    bEnabledForRun = SDKInfo.IsEnable;
    InfoManager->SetSDKInformation(SDKInfo);
    return true;
}

void FAccelByteCrashReporterModule::OnPropertyChanged(
    UObject* ModifiedObject, FPropertyChangedEvent& PropertyChangedEvent)
{
#if WITH_EDITOR
    if (ModifiedObject != nullptr && ModifiedObject->GetClass()->GetName() == TEXT("AccelByteSettings")) {
        UAccelByteCrashReporterSettings* Page = GetMutableDefault<UAccelByteCrashReporterSettings>();
        if (Page->HideMergedAccelByteSettings) {
            Page->InheritedNamespace = ReadStringPropertyOf(ModifiedObject, TEXT("Namespace"));
            Page->InheritedClientId = ReadStringPropertyOf(ModifiedObject, TEXT("ClientId"));
            Page->InheritedBaseUrl = ReadStringPropertyOf(ModifiedObject, TEXT("BaseUrl"));
        }
        return;
    }
#endif
    if (!IsModuleLibraryLoaded()) {
        return;
    }
    if (UAccelByteCrashReporterSettings* settings = Cast<UAccelByteCrashReporterSettings>(ModifiedObject)) {
        AccelByteCrashReporterSDKInformation Info = InfoManager->GetSDKInformation();
        // Absolute: GConfig warns on every access through a relative path and asks callers
        // to normalize first, which was 12 warnings per editor session in the game log.
        FString AccelByteCrashReporterConfig =
            AccelByteCrashReporterIniPath();
        if (settings->HideMergedAccelByteSettings) {
            settings->EnableBasicProfiling = AccelByteCrashReporterConfigValE::OFF;
            settings->EnableCrashReporter =
                settings->bAdtEnableCrashReporter ? AccelByteCrashReporterConfigValE::ON : AccelByteCrashReporterConfigValE::OFF;
        }
        else {
            if (!AccelByteCrashReporter::IsAPIKeyOverriden) {
                Info.APIKey = settings->APIKey;
            }
            if (!AccelByteCrashReporter::IsNamespaceOverriden) {
                Info.Namespace = settings->Namespace;
            }
            if (!AccelByteCrashReporter::IsGameVersionIDOverriden) {
                Info.GameVersionId = settings->GameVersionID;
            }
        }
        if (Info.EnableIssueReporter != settings->EnableIssueReporter) {
            GConfig->SetBool(
                TEXT("AccelByteCrashReporterSettings"), TEXT("EnableIssueReporter"), settings->EnableIssueReporter, AccelByteCrashReporterConfig);
            Info.EnableIssueReporter = settings->EnableIssueReporter;
        }
        if (Info.IssueReporterHotkey != (settings->IssueReporterHotkey)) {
            if (!settings->IssueReporterHotkey.IsValidChord()) {
                const char* msg = "Issue Reporter hotkey inputted is not valid, using previous value...";
                BBX_LOG_WARN(TEXT("%s"), UTF8_TO_TCHAR(msg));
                settings->ShowDialog("AccelByteCrashReporter Setting", msg);
                settings->IssueReporterHotkey = Info.IssueReporterHotkey;
            }
            else if (AccelByteCrashReporterIssueReporter::IsChordUsedAsMappings(settings->IssueReporterHotkey)) {
                const char* msg =
                    "The hotkey for the Issue Reporter has been previously mapped. The previous value will "
                    "be retained.";
                BBX_LOG_WARN(TEXT("%s"), UTF8_TO_TCHAR(msg));
                settings->ShowDialog("AccelByteCrashReporter Setting", msg);
                settings->IssueReporterHotkey = Info.IssueReporterHotkey;
            }
            else if (!AccelByteCrashReporterIssueReporter::GetKeyCodes(settings->IssueReporterHotkey.Key)) {
                const char* msg = "The hotkey for the Issue Reporter isn't supported. The previous value will "
                                  "be retained.";
                BBX_LOG_WARN(TEXT("%s"), UTF8_TO_TCHAR(msg));
                settings->ShowDialog("AccelByteCrashReporter Setting", msg);
                settings->IssueReporterHotkey = Info.IssueReporterHotkey;
            }
            else {
                GConfig->SetString(
                    TEXT("AccelByteCrashReporterSettings"),
                    TEXT("IssueReporterHotkey"),
                    *(AccelByteCrashReporterIssueReporter::SerializeInputChord(settings->IssueReporterHotkey)),
                    AccelByteCrashReporterConfig);
                Info.IssueReporterHotkey = settings->IssueReporterHotkey;
                isIssueReporterHotkeyChaged = 1;
            }
        }
        if (Info.VideoRecordingHotkey != settings->VideoRecordingHotkey) {
            if (!settings->VideoRecordingHotkey.IsValidChord()) {
                BBX_LOG_WARN(TEXT("Video Recording hotkey is not valid, keeping previous value."));
                settings->VideoRecordingHotkey = Info.VideoRecordingHotkey;
            }
            else if (!AccelByteCrashReporterIssueReporter::GetKeyCodes(settings->VideoRecordingHotkey.Key)) {
                BBX_LOG_WARN(TEXT("Video Recording hotkey key code is unsupported, keeping previous value."));
                settings->VideoRecordingHotkey = Info.VideoRecordingHotkey;
            }
            else {
                GConfig->SetString(
                    TEXT("AccelByteCrashReporterSettings"),
                    TEXT("VideoRecordingHotkey"),
                    *(AccelByteCrashReporterIssueReporter::SerializeInputChord(settings->VideoRecordingHotkey)),
                    AccelByteCrashReporterConfig);
                Info.VideoRecordingHotkey = settings->VideoRecordingHotkey;
                bbx_config_set_recording_hotkey(
                    TCHAR_TO_UTF8(*AccelByteCrashReporterIssueReporter::SerializeInputChord(Info.VideoRecordingHotkey)));
            }
        }
        if (Info.IncludeGameLogInIssueReport != settings->IncludeGameLogInIssueReport) {
            GConfig->SetBool(
                TEXT("AccelByteCrashReporterSettings"),
                TEXT("IncludeGameLogInIssueReport"),
                settings->IncludeGameLogInIssueReport,
                AccelByteCrashReporterConfig);
            Info.IncludeGameLogInIssueReport = settings->IncludeGameLogInIssueReport;
        }
        if (Info.EnableVideoReporter != settings->EnableVideoReporter) {
            GConfig->SetBool(
                TEXT("AccelByteCrashReporterSettings"),
                TEXT("EnableVideoReporter"),
                settings->EnableVideoReporter,
                AccelByteCrashReporterConfig);
            Info.EnableVideoReporter = settings->EnableVideoReporter;
            bbx_config_set_video_reporter_enabled(Info.EnableVideoReporter);
        }
        if (Info.VideoMaxDurationSec != settings->VideoMaxDurationSec) {
            GConfig->SetInt(
                TEXT("AccelByteCrashReporterSettings"),
                TEXT("VideoMaxDurationSec"),
                settings->VideoMaxDurationSec,
                AccelByteCrashReporterConfig);
            Info.VideoMaxDurationSec = settings->VideoMaxDurationSec;
            bbx_config_set_video_max_duration_sec(static_cast<uint32_t>(Info.VideoMaxDurationSec));
        }
        if (settings->EnableLog && static_cast<uint8>(settings->LogSeverity) > 0) {
            EnableLog(true);
            SetLogCallbackSeverity(static_cast<uint8>(settings->LogSeverity));
        }
        else {
            EnableLog(false);
        }

        if (settings->CheckNeedToRestart(PropertyChangedEvent.GetPropertyName().ToString())) {
            settings->ShowMustRestartDialog();
        }

        settings->ApplyLocalConfigProperties();
        bbx_save_local_config(TCHAR_TO_UTF8(FApp::GetProjectName()));

        InfoManager->SetSDKInformation(Info);
        GConfig->Flush(false);
    }
}

static short previous_trigger_state = 0;
static short previous_rec_trigger_state = 0;
// Set when the user presses record while a previous clip is still encoding
// (PROCESSING). The recorder can't start mid-encode, so instead of forcing the
// user to mash the key, we remember the intent and auto-start the moment the
// recorder is free again. See the toggle handler in OnEngineTick.
static bool s_pending_record_start = false;
bool FAccelByteCrashReporterModule::OnEngineTick(float TickTime)
{
#if BLACKBOX_SDK_USE_CRASH_VIDEO
#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_HITCH_REPORTER && UE_BUILD_DEVELOPMENT
    // Server settings land after start-up, so this is re-checked every tick.
    const bool bFpsDropVideo = bbx_config_get_adt_feature_fps_drop_video();
#else
    const bool bFpsDropVideo = false;
#endif
    if ((bbx_config_get_store_crash_video() || bFpsDropVideo ||
         (bbx_config_get_enable_issue_reporter() && !bbx_config_get_use_engine_to_capture_screenshot())) &&
        BackbufferManager != nullptr && !BackbufferManager->GetIsActive()) {
        BackbufferManager->RegisterBackbufferCallback();
    }

    bbx_engine_tick(TickTime);
#endif
    if (InGameSession) {
        bbx_tick(TickTime);
#if BLACKBOX_SDK_USE_PROFILING
        float game_thread_time_ms = FPlatformTime::ToMilliseconds(GGameThreadTime);
        float render_thread_time_ms = FPlatformTime::ToMilliseconds(GRenderThreadTime);
        bbx_update_profiling_basic_data(TickTime, render_thread_time_ms, game_thread_time_ms);
#endif
#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_HITCH_REPORTER && UE_BUILD_DEVELOPMENT
        {
            float game_ms   = FPlatformTime::ToMilliseconds(GGameThreadTime);
            float render_ms = FPlatformTime::ToMilliseconds(GRenderThreadTime);
            float gpu_ms    = FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles());

            UWorld* World = nullptr;

            for (const FWorldContext& Context : GEngine->GetWorldContexts())
            {
                if (Context.WorldType == EWorldType::Game ||
                    Context.WorldType == EWorldType::PIE)
                {
                    World = Context.World();
                    break;
                }
            }

            // TCHAR_TO_UTF8 dies at the end of its statement; the conversion object keeps the bytes alive for the tick.
            FTCHARToUTF8 LevelNameUtf8(World ? *World->GetMapName() : TEXT(""));
            const char* level_name = World ? LevelNameUtf8.Get() : nullptr;

            int64_t px = 0, py = 0, pz = 0;

            if (World)
            {
                if (APlayerController* PC = World->GetFirstPlayerController())
                {
                    FVector Loc = FVector::ZeroVector;

                    if (APawn* Pawn = PC->GetPawn())
                    {
                        Loc = Pawn->GetActorLocation();
                    }
                    else if (AActor* ViewTarget = PC->GetViewTarget())
                    {
                        Loc = ViewTarget->GetActorLocation();
                    }
                    else if (PC->PlayerCameraManager)
                    {
                        Loc = PC->PlayerCameraManager->GetCameraLocation();
                    }
                    else if (APawn* Spectator = PC->GetSpectatorPawn())
                    {
                        Loc = Spectator->GetActorLocation();
                    }

                    px = (int64_t)Loc.X;
                    py = (int64_t)Loc.Y;
                    pz = (int64_t)Loc.Z;
                }
            }

            if (World && bbx_config_get_enable_hitch_reporter())
            {
                // The hitch detector keys off the frame delta (fps = 1/dt). When
                // the game loses OS focus (alt-tabbed or minimized), Windows
                // throttles it to <1 FPS, so the throttled frame delta looks like
                // one never-ending hitch and the helper records video segments
                // forever. That is not a real hitch, so while the app is not
                // focused we feed a synthetic healthy frame delta instead of the
                // throttled TickTime: detection stays idle and any in-progress
                // hitch ends cleanly on the next tick (which tells the recorder to
                // stop). Real per-thread times are still passed through for
                // telemetry — they don't affect the hitch decision.
                // On regaining focus the FIRST real frame is a long "catch-up"
                // frame that would register as a false hitch, so we also feed the
                // synthetic delta for a short grace window after refocus.
                static bool   s_hitchWasFocused        = true;
                static double s_hitchRefocusGraceUntil  = 0.0;
                constexpr float  kSyntheticHealthyDelta = 1.0f / 60.0f; // 60 FPS — never a hitch
                constexpr double kRefocusGraceSeconds   = 0.5;          // mask the catch-up frame(s)

                const bool   bHasFocus = FApp::HasFocus();
                const double nowSeconds = FPlatformTime::Seconds();

                if (bHasFocus && !s_hitchWasFocused)
                {
                    // Just regained focus — start the grace window.
                    s_hitchRefocusGraceUntil = nowSeconds + kRefocusGraceSeconds;
                }
                s_hitchWasFocused = bHasFocus;

                bool bInRefocusGrace = (nowSeconds < s_hitchRefocusGraceUntil);

                // ADT v2: level loads, PIE start and shader compiles are not FPS drops. A new world (map load,
                // PIE start, travel) restarts the 2 s startup grace; loading or compiling holds detection idle.
                if (bbx_config_get_adt_core())
                {
                    static UWorld* s_hitchLastWorld        = nullptr;
                    static double  s_hitchWorldGraceUntil  = 0.0;
                    constexpr double kWorldGraceSeconds     = 2.0;
                    if (World != s_hitchLastWorld)
                    {
                        s_hitchLastWorld       = World;
                        s_hitchWorldGraceUntil = nowSeconds + kWorldGraceSeconds;
                    }
                    const bool bLoadingOrCompiling = IsAsyncLoading() ||
                        (GShaderCompilingManager != nullptr && GShaderCompilingManager->IsCompiling());
                    if (bLoadingOrCompiling)
                    {
                        s_hitchWorldGraceUntil = nowSeconds + kWorldGraceSeconds;
                    }
                    bInRefocusGrace = bInRefocusGrace || nowSeconds < s_hitchWorldGraceUntil;
                }

                if (bHasFocus && !bInRefocusGrace)
                {
                    bbx_hitch_tick(TickTime, game_ms, render_ms, gpu_ms, level_name, px, py, pz);
                }
                else
                {
                    // Unfocused (throttled) OR within the post-refocus grace window:
                    // feed a synthetic healthy delta so detection stays idle.
                    bbx_hitch_tick(kSyntheticHealthyDelta, game_ms, render_ms, gpu_ms, level_name, px, py, pz);
                }
            }
        }
#endif
    }
#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_ISSUE_REPORTER
    if (bbx_config_get_enable_issue_reporter() && !isIssueReporterHotkeyChaged && InGameSession) {
        FInputChord Hotkey = AccelByteCrashReporterIssueReporter::GetIssueReporterHotkey();

        if (Hotkey.IsValidChord()) {
            uint32 VirtualKeyCode = 0;

            if (Hotkey.Key.IsValid()) {
                VirtualKeyCode = AccelByteCrashReporterIssueReporter::GetKeyCodes(Hotkey.Key);
            }

            bool bCtrlReqFulfilled = Hotkey.bCtrl ? (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0 : true;
            bool bShiftReqFulfilled = Hotkey.bShift ? (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0 : true;
            bool bAltReqFulfilled = Hotkey.bAlt ? (GetAsyncKeyState(VK_MENU) & 0x8000) != 0 : true;

            if (bCtrlReqFulfilled && bShiftReqFulfilled && bAltReqFulfilled) {
                short trigger_state_now = GetKeyState(static_cast<int>(VirtualKeyCode)) & 0x8000;
                if ((trigger_state_now & 0x8000) == 0x8000 && (previous_trigger_state & 0x8000) == 0) {
                    if (FSlateApplication::IsInitialized() && FSlateApplication::Get().IsActive()) {
                        OnIssueReporterTriggered();
                    }
                }
                previous_trigger_state = trigger_state_now;
            }
        }
        else {
            UE_LOG(
                LogAccelByteCrashReporter,
                Warning,
                TEXT("Failed to get Issue Reporter Hotkey/The Hotkey is invalid, please set a valid hotkey and "
                     "re-enable Issue Reporter "
                     "afterwards."));
            bbx_config_set_enable_issue_reporter(false);
        }
    }
    isIssueReporterHotkeyChaged =
        isIssueReporterHotkeyChaged ? isIssueReporterHotkeyChaged > 100 ? 0 : isIssueReporterHotkeyChaged + 1 : 0;

    // ── Video recording hotkey (toggle: first press = START, second press = STOP) ──
    if (bbx_config_get_enable_issue_reporter() && bbx_config_get_video_reporter_enabled()) {
        FInputChord RecHotkey = AccelByteCrashReporterIssueReporter::GetVideoRecordingHotkey();

        if (RecHotkey.IsValidChord()) {
            uint32 RecVirtualKeyCode = 0;
            if (RecHotkey.Key.IsValid()) {
                RecVirtualKeyCode = AccelByteCrashReporterIssueReporter::GetKeyCodes(RecHotkey.Key);
            }

            bool bCtrlReq  = RecHotkey.bCtrl  ? (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0 : true;
            bool bShiftReq = RecHotkey.bShift ? (GetAsyncKeyState(VK_SHIFT)   & 0x8000) != 0 : true;
            bool bAltReq   = RecHotkey.bAlt   ? (GetAsyncKeyState(VK_MENU)    & 0x8000) != 0 : true;

            if (bCtrlReq && bShiftReq && bAltReq) {
                short rec_state_now = GetKeyState(static_cast<int>(RecVirtualKeyCode)) & 0x8000;
                if ((rec_state_now & 0x8000) == 0x8000 && (previous_rec_trigger_state & 0x8000) == 0) {
                    if (FSlateApplication::IsInitialized() && FSlateApplication::Get().IsActive()) {
                        const uint8_t rec_state = bbx_get_video_recording_state();
                        // START is allowed from any "not actively recording" state:
                        //   IDLE(0)   — nothing happening yet
                        //   READY(4)  — previous clip finished/reviewed
                        //   FAILED(5) — previous clip failed; a record press must
                        //               start fresh, NOT send STOP. Treating FAILED
                        //               as STOP-only previously deadlocked recording:
                        //               every press STOPped (failing again on an empty
                        //               output path) and the state could never return
                        //               to IDLE/READY, so the user could never record
                        //               again until restarting the game.
                        // Only RECORDING(1)/PAUSED(2)/PROCESSING(3) map to STOP.
                        if (rec_state == 0 /* IDLE */ || rec_state == 4 /* READY */ || rec_state == 5 /* FAILED */) {
                            BBX_LOG_INFO(TEXT("[VideoRecorder] START"));
                            bbx_capture_video_start(TCHAR_TO_UTF8(*IssueFolder));
                            s_pending_record_start = false;
                        }
                        else if (rec_state == 3 /* PROCESSING */) {
                            // The previous clip is still encoding and the recorder
                            // cannot start mid-encode. Rather than eat the press as a
                            // no-op STOP (which left users mashing the key), queue the
                            // start and fire it automatically once encoding finishes.
                            BBX_LOG_INFO(TEXT("[VideoRecorder] START queued (encoding in progress)"));
                            s_pending_record_start = true;
                        }
                        else {
                            // RECORDING(1) / PAUSED(2) — stop the active recording.
                            BBX_LOG_INFO(TEXT("[VideoRecorder] STOP"));
                            bbx_capture_video_stop();
                            s_pending_record_start = false;
                        }
                    }
                }
                previous_rec_trigger_state = rec_state_now;
            }

            // Fire a queued start as soon as the recorder leaves PROCESSING and is
            // startable again (IDLE/READY/FAILED). One press during encoding is
            // enough — no repeated presses or manual waiting required.
            if (s_pending_record_start) {
                const uint8_t rec_state = bbx_get_video_recording_state();
                if (rec_state == 0 /* IDLE */ || rec_state == 4 /* READY */ || rec_state == 5 /* FAILED */) {
                    if (FSlateApplication::IsInitialized() && FSlateApplication::Get().IsActive()) {
                        BBX_LOG_INFO(TEXT("[VideoRecorder] START (queued)"));
                        bbx_capture_video_start(TCHAR_TO_UTF8(*IssueFolder));
                        s_pending_record_start = false;
                    }
                }
            }
        }
    }
#endif

    /**
    * NOTE: Example setup third party account.
    * Copy this function call if you want your sessions, crash logs, and reports to include information from third-party accounts.
    * Place it in the part of your game where the third-party account information has been retrieved.
    * You are responsible for obtaining your users’ third-party account information.
    */
    // BBXSetThirdPartyAccount("epic", "epic_user_id_123", "epic_username", "epic_email@example.net")

    return true;
}

void FAccelByteCrashReporterModule::GatherProcessInformation()
{
    AccelByteCrashReporterProcessInformation ProcInfo;
    ProcInfo.PID = FPlatformProcess::GetCurrentProcessId();
    FString AccelByteCrashReporterCustomPluginPath = GetPluginBasePath();

    // Windows Specific helper and issue reporter applications
#if BLACKBOX_UE_WINDOWS
    FString arch{};
#    if defined _M_X64
    arch = "x64";
#    else
    arch = "x86";
#    endif

    // Helper
    FString HelperExePath{};
    HelperExePath = AccelByteCrashReporterCustomPluginPath / AccelByteCrashReporterHelperRelativePath();
    ProcInfo.AccelByteCrashReporterHelperPath = IFileManager::Get().ConvertToAbsolutePathForExternalAppForRead(*HelperExePath);
    ProcInfo.AccelByteCrashReporterHelperLogAlternativePath = FPaths::ProjectSavedDir();

    // Issue Reporter
    FString IssueReporterExePath{};
    IssueReporterExePath = AccelByteCrashReporterCustomPluginPath / +"Source/AccelByteCrashReporter/Issue_Reporter/" + arch + "/blackbox_issue_reporter.exe";
    ProcInfo.AccelByteCrashReporterIssueReporterPath =
        IFileManager::Get().ConvertToAbsolutePathForExternalAppForRead(*IssueReporterExePath);
#elif BLACKBOX_UE_LINUX
    // Helper
    FString HelperExePath{};
    HelperExePath = AccelByteCrashReporterCustomPluginPath / +"Source/AccelByteCrashReporter/Helper/linux/blackbox_helper";
    ProcInfo.AccelByteCrashReporterHelperPath = IFileManager::Get().ConvertToAbsolutePathForExternalAppForRead(*HelperExePath);
    ProcInfo.AccelByteCrashReporterHelperLogAlternativePath = FPaths::ProjectSavedDir();
#endif

    // Gather Crash directory information
#if BLACKBOX_UE_WINDOWS
    FString CrashFolder = FPaths::Combine(*FPaths::ProjectSavedDir(), TEXT("Crashes"));
    FString CrashGUIDString = GetCrashGUID();

#    if UE_BUILD_DEVELOPMENT
    FString CrashFolderAbsolute = IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*CrashFolder);
#    else
    FString CrashFolderAbsolute = IFileManager::Get().ConvertToAbsolutePathForExternalAppForRead(*CrashFolder);
#    endif

    ProcInfo.CrashFolder = CrashFolderAbsolute;
    ProcInfo.CrashGUID = CrashGUIDString;
#elif BLACKBOX_UE_LINUX || BLACKBOX_UE_MAC
    FString CrashGUIDString;
    if (!FParse::Value(FCommandLine::Get(), TEXT("CrashGUID="), CrashGUIDString) || CrashGUIDString.Len() <= 0) {
        CrashGUIDString = FGuid::NewGuid().ToString();
        FCommandLine::Append(*FString::Printf(TEXT(" -CrashGUID=%s"), *CrashGUIDString));
    }
    FString CrashFolder = FPaths::Combine(
        *FPaths::ProjectSavedDir(),
        TEXT("Crashes"),
        *FString::Printf(
            TEXT("%sinfo-%s-pid-%d-%s"), TEXT("crash"), FApp::GetProjectName(), getpid(), *CrashGUIDString));
    FString CrashFolderAbsolute = FPaths::ConvertRelativePathToFull(CrashFolder);
    BBX_LOG_INFO(TEXT("Crashfolder: %s"), *CrashFolderAbsolute);
    ProcInfo.CrashFolder = CrashFolderAbsolute;
    ProcInfo.CrashGUID = CrashGUIDString;
#endif

    ProcInfo.LogSourceFilePath = FPlatformOutputDevices::GetAbsoluteLogFilename();
    InfoManager->SetProcessInformation(ProcInfo);
}

void FAccelByteCrashReporterModule::SetSDKInfoCrashContextXML()
{
#if BLACKBOX_UE_WINDOWS || BLACKBOX_UE_XBOXONEGDK || BLACKBOX_UE_XSX || BLACKBOX_UE_LINUX || BLACKBOX_UE_MAC || BLACKBOX_UE_XSX || BLACKBOX_UE_XBOXONE
    AccelByteCrashReporterSDKInformation SDKInfo = InfoManager->GetSDKInformation();
    BBXSetCrashGameData(TEXT("AccelByteCrash.GameVersionID"), SDKInfo.GameVersionId);
    BBXSetCrashGameData(TEXT("AccelByteCrash.BuildId"), SDKInfo.BuildId);
    BBXSetCrashGameData(TEXT("AccelByteCrash.Namespace"), SDKInfo.Namespace);
    BBXSetCrashGameData(TEXT("AccelByteCrash.SDKVersion"), SDKVersion);
#elif BLACKBOX_UE_SONY
    // IDs only: Sony allows no personal data in core dump user data. Keys match the ADT backend's PS5 parser.
    AccelByteCrashReporterSDKInformation SDKInfo = InfoManager->GetSDKInformation();
    BBXSetCrashGameData(TEXT("game_version_id"), SDKInfo.GameVersionId);
    BBXSetCrashGameData(TEXT("build_id"), SDKInfo.BuildId);
    BBXSetCrashGameData(TEXT("namespace"), SDKInfo.Namespace);
#endif
}

void FAccelByteCrashReporterModule::SetOSInfoCrashContextXML()
{
#if BLACKBOX_UE_WINDOWS || BLACKBOX_UE_XBOXONEGDK || BLACKBOX_UE_XSX || BLACKBOX_UE_LINUX || BLACKBOX_UE_MAC || BLACKBOX_UE_XSX || BLACKBOX_UE_XBOXONE
    AccelByteCrashReporterOSInformation& OSInfo = InfoManager->GetOSInformation();
    BBXSetCrashGameData(TEXT("AccelByteCrash.ComputerName"), OSInfo.ComputerName);
    BBXSetCrashGameData(TEXT("AccelByteCrash.UserName"), OSInfo.UserName);
#endif
}

void FAccelByteCrashReporterModule::GatherGPUInformation()
{
    AccelByteCrashReporterGPUInformation GpuInfo;
    GpuInfo.Model = GRHIAdapterName;
    GpuInfo.DriverVer = FPlatformMisc::GetGPUDriverInfo(GRHIAdapterName).UserDriverVersion;
    InfoManager->SetGPUInformation(GpuInfo);

#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_HITCH_REPORTER && UE_BUILD_DEVELOPMENT
    {
        const FString CpuBrand = FPlatformMisc::GetCPUBrand();
        const FString GpuModel = GRHIAdapterName;
        const float   RamGb    = static_cast<float>(
            FPlatformMemory::GetConstants().TotalPhysical) / (1024.0f * 1024.0f * 1024.0f);

        bbx_set_hitch_machine_info(
            TCHAR_TO_UTF8(*CpuBrand),
            TCHAR_TO_UTF8(*GpuModel),
            RamGb);
    }
#endif
}

void FAccelByteCrashReporterModule::GatherUserInformation()
{
    AccelByteCrashReporterUserInformation UserInfo;
#if BLACKBOX_UE_WINDOWS
    UserInfo.IAMUserId = FPlatformMisc::GetEnvironmentVariable(TEXT("BLACKBOX_VAR_IAM_USER_ID"));
    if (!UserInfo.IAMUserId.IsEmpty()) {
        BBX_LOG_INFO(TEXT("Got IAM User ID: %s"), *UserInfo.IAMUserId);
    }
    UserInfo.PlaytestId = FPlatformMisc::GetEnvironmentVariable(TEXT("BLACKBOX_VAR_PLAYTEST_ID"));
    if (!UserInfo.PlaytestId.IsEmpty()) {
        BBX_LOG_INFO(TEXT("Got Playtest ID: %s"), *UserInfo.PlaytestId);
    }
#endif

    UserInfo.DeviceId = GetDeviceId();
    if (!UserInfo.DeviceId.IsEmpty()) {
        BBX_LOG_INFO(TEXT("Got Device ID: %s"), *UserInfo.DeviceId);
    }

    InfoManager->SetUserInformation(UserInfo);
}

FString FAccelByteCrashReporterModule::GetDeviceId()
{
    FString PlatformDeviceId = FPlatformMisc::GetDeviceId();
    if (!PlatformDeviceId.IsEmpty()) {
        return PlatformDeviceId;
    }
    else {
        FString MacAddress;
        PRAGMA_DISABLE_DEPRECATION_WARNINGS
        const TArray<uint8> MacAddr = FPlatformMisc::GetMacAddress();
        PRAGMA_ENABLE_DEPRECATION_WARNINGS
        for (TArray<uint8>::TConstIterator it(MacAddr); it; ++it) { MacAddress += FString::Printf(TEXT("%02x"), *it); }
        if (MacAddress.IsEmpty()) {
            GConfig->SetString(TEXT("/Script/Engine.Engine"), TEXT("PersistentDeviceId"), *MacAddress, GGameUserSettingsIni);
            if (MacAddress.IsEmpty()) {
                MacAddress = FGuid::NewGuid().ToString();
                GConfig->SetString(TEXT("/Script/Engine.Engine"), TEXT("PersistentDeviceId"), *MacAddress, GGameUserSettingsIni);
                GConfig->Flush(false, GGameUserSettingsIni);
            }
            return MacAddress;
        }
        else {
            return MacAddress;
        }
    }
}

void FAccelByteCrashReporterModule::BBXGenerateDeviceIdCallback(char* buffer, int bufferSize)
{
    FString DeviceIdLocal = FAccelByteCrashReporterModule::GetDeviceId();

    FTCHARToUTF8 Converter(*DeviceIdLocal);
    int32 StringLength = Converter.Length();

    int CopyLength = FMath::Min(StringLength, bufferSize - 1);
    FMemory::Memcpy(buffer, Converter.Get(), CopyLength);
    buffer[CopyLength] = 0;
}

void FAccelByteCrashReporterModule::CheckAndSetAccelByteAccount()
{
    FString HubEnvUserId = FString(UTF8_TO_TCHAR(bbx_get_adt_hub_envvar_accelbyte_user_id()));
    FString HubEnvDisplayName = FString(UTF8_TO_TCHAR(bbx_get_adt_hub_env_accelbyte_display_name()));
    FString HubEnvEmailAddress = FString(UTF8_TO_TCHAR(bbx_get_adt_hub_envvar_accelbyte_email_address()));
    FString HubEnvUserRole = FString(UTF8_TO_TCHAR(bbx_get_adt_hub_envvar_accelbyte_user_role()));

    if (!HubEnvUserId.IsEmpty() && !HubEnvDisplayName.IsEmpty() && !HubEnvEmailAddress.IsEmpty() && !HubEnvUserRole.IsEmpty()) {
        BBX_LOG_INFO(TEXT("Using AccelByte as Thirdparty account"));

        BBX_LOG_INFO(TEXT("ADT User ID: %s"), *HubEnvUserId);
        BBX_LOG_INFO(TEXT("ADT Display Name: %s"), *HubEnvDisplayName);
        BBX_LOG_INFO(TEXT("ADT Email Address: %s"), *HubEnvEmailAddress);
        BBX_LOG_INFO(TEXT("ADT User Role: %s"), *HubEnvUserRole);

        bbx_config_set_thirdparty_platform("accelbyte");
        bbx_config_set_thirdparty_user_id(TCHAR_TO_ANSI(*HubEnvUserId));
        bbx_config_set_thirdparty_display_name(TCHAR_TO_ANSI(*HubEnvDisplayName));
        bbx_config_set_thirdparty_email_address(TCHAR_TO_ANSI(*HubEnvEmailAddress));
        bbx_config_set_thirdparty_accelbyte_user_role(TCHAR_TO_ANSI(*HubEnvUserRole));
    }
}

void FAccelByteCrashReporterModule::BBXSetThirdPartyAccount(FString platform, FString id, FString username, FString email)
{
    if (Self == nullptr || !Self->IsModuleLibraryLoaded()) {
        BBX_LOG_WARN(TEXT("BBXSetThirdPartyAccount: ADT is not running"));
        return;
    }
    /**
     * @param platform Thirdparty platform. Value (in lowercase): steam, epic, psn, xboxlive, nintendo
     * ps4, ps5 xbox, nintendo, accelbyte
     * @param id Thirdparty account id
     * @param username Thirdparty account username
     * @param email Thirdparty account email address
     *
     * @return bool Success or fail setting the thirdparty account
     */
    if (IsThirdPartyAssigned == false) {
      bbx_set_thirdparty_account(TCHAR_TO_UTF8(*platform), TCHAR_TO_UTF8(*id),
                                 TCHAR_TO_UTF8(*username), TCHAR_TO_UTF8(*email));
      IsThirdPartyAssigned = true;
    }
}

void FAccelByteCrashReporterModule::EnableLog(bool Enable)
{
    if (!IsModuleLibraryLoaded()) {
        return;
    }
    if (Enable) {
        auto log_cb = [](bbx_log_severity sev, const char* msg) {
            switch (sev) {
            case BBX_LOG_VERBOSE:
                UE_LOG(LogAccelByteCrashReporter, Verbose, TEXT("[VERBOSE] %s"), UTF8_TO_TCHAR(msg));
                break;
            case BBX_LOG_INFO:
                UE_LOG(LogAccelByteCrashReporter, Log, TEXT("[INFO] %s"), UTF8_TO_TCHAR(msg));
                break;
            case BBX_LOG_WARNING:
                UE_LOG(LogAccelByteCrashReporter, Warning, TEXT("[WARNING] %s"), UTF8_TO_TCHAR(msg));
                break;
            case BBX_LOG_ERROR:
                UE_LOG(LogAccelByteCrashReporter, Error, TEXT("[ERROR] %s"), UTF8_TO_TCHAR(msg));
                break;
            default:
                break;
            }
        };
        bbx_set_log_callback(log_cb);
    }
    else {
        bbx_set_log_callback(nullptr);
    }
}

void FAccelByteCrashReporterModule::SetLogCallbackSeverity(uint8 MaxLogSeverity)
{
    if (!IsModuleLibraryLoaded()) {
        return;
    }

    bbx_log_severity LogSeverity{};
    switch (static_cast<AccelByteCrashReporterLogSeverity>(MaxLogSeverity)) {
    case AccelByteCrashReporterLogSeverity::VERBOSE:
        LogSeverity = BBX_LOG_DEBUG;
        break;
    case AccelByteCrashReporterLogSeverity::WARNING:
        LogSeverity = BBX_LOG_WARNING;
        break;
    case AccelByteCrashReporterLogSeverity::ERROR_:
        LogSeverity = BBX_LOG_ERROR;
        break;
    case AccelByteCrashReporterLogSeverity::INFO:
        LogSeverity = BBX_LOG_INFO;
        break;
    default:
        // no log
        break;
    }
    bbx_set_log_severity(LogSeverity);
}

void FAccelByteCrashReporterModule::UpdateSessionWithExternalUserID(FString ExternalUserID)
{
#if BLACKBOX_SDK_USE_EXTERNAL_USER_ID_SUPPORT
    if (!IsModuleLibraryLoaded()) {
        return;
    }
    bbx_update_existing_session_with_external_user_id(TCHAR_TO_UTF8(*ExternalUserID));
#endif
}
void FAccelByteCrashReporterModule::UpdateSessionWithExternalSessionID(FString ExternalSessionID)
{
#if BLACKBOX_SDK_USE_EXTERNAL_USER_ID_SUPPORT
    if (!IsModuleLibraryLoaded()) {
        return;
    }
    bbx_update_existing_session_with_external_session_id(TCHAR_TO_UTF8(*ExternalSessionID));
#endif
}

[[deprecated]] void FAccelByteCrashReporterModule::Tick(float DeltaTime)
{
}

void FAccelByteCrashReporterModule::FeedKeyboardInput(APlayerController* PlayerController)
{
#if BLACKBOX_SDK_USE_CRASH_VIDEO
    if (!IsModuleLibraryLoaded()) {
        return;
    }
    if (!IsValid(PlayerController)) {
        return;
    }
    if (!InfoManager->IsKeyInformationPresent()) {
        InfoManager->SetupKeyInformation(PlayerController);
    }
    AccelByteCrashReporterInputInformation& InputInfo = InfoManager->GetKeyInformation();
    for (uint64 i = 0; i < InputInfo.ActionKeyPair.Num(); i++) {
#    if (ENGINE_MAJOR_VERSION == 4) && (ENGINE_MINOR_VERSION <= 25)
        if (InputInfo.ActionKeyPair[i].Value.IsFloatAxis()) {
#    else
        if (InputInfo.ActionKeyPair[i].Value.IsAxis1D()) {
#    endif
            continue;
        }
        bbx_update_key_input(i, PlayerController->IsInputKeyDown(InputInfo.ActionKeyPair[i].Value));
    }
#endif
}

void FAccelByteCrashReporterModule::OnIssueReporterTriggered()
{
#if BLACKBOX_UE_WINDOWS
    BBX_LOG_INFO(TEXT("CAPTURING SCREENSHOT"));
    if (IssueFolder == "" || IssueFolder.IsEmpty()) {
        BBX_LOG_WARN(TEXT("Issue Folder does not exist"));
    }
    bool is_screenshot_succeeded{};
    if (!bbx_config_get_use_engine_to_capture_screenshot()) {
        is_screenshot_succeeded = (bbx_capture_screenshot(TCHAR_TO_UTF8(*IssueFolder)) == 0);
    }
    if (!is_screenshot_succeeded || bbx_config_get_use_engine_to_capture_screenshot()) {
        // take_screenshoot_here
        BBX_LOG_INFO(TEXT("Taking screenshot with UE Screenshot"));
#    if (ENGINE_MAJOR_VERSION < 5 && ENGINE_MINOR_VERSION < 1) || WITH_EDITOR
        BBX_LOG_WARN(
            TEXT("Using Unreal Engine to capture screenshot is not recommended when using Unreal Engine 5.1 and below, "
                 "or when is in the editor window"));
#    endif
        size_t IssueReportDirLenBuffer = 512;
        std::vector<char> IssueReportDirBuffer;
        IssueReportDirBuffer.resize(IssueReportDirLenBuffer);
        if (bbx_get_issue_report_directory(
                TCHAR_TO_UTF8(*IssueFolder), IssueReportDirBuffer.data(), IssueReportDirLenBuffer)) {
            IssueReportDirectory = UTF8_TO_TCHAR(IssueReportDirBuffer.data());
        }

        if (!IssueReportDirectory.IsEmpty()) {
            is_screenshot_succeeded = (AccelByteCrashReporterIssueReporter::TakeStandardScreenshotWithUE(IssueReportDirectory) == 0);
            if (is_screenshot_succeeded) {
                bbx_launch_issue_reporter(TCHAR_TO_UTF8(*IssueFolder));
            }
            else {
                BBX_LOG_WARN(
                    TEXT("Capture screenshot failed - Unable to take screenshot with UE screenshot"));
            }
        }
        else {
            BBX_LOG_WARN(TEXT("Capture screenshot failed - Issue Report Directory does not exist"));
        }
    };
#else
    BBX_LOG_WARN(TEXT("Cannot capture screenshot - Platform not supported"))
#endif
}

void FAccelByteCrashReporterModule::DeleteAdditionalInfoField(FString FieldName)
{
#if BLACKBOX_SDK_USE_ADDITIONAL_KEY_VALUE_DATA_GATHERING
    if (!IsModuleLibraryLoaded()) {
        return;
    }
    bbx_delete_additional_info_field(TCHAR_TO_UTF8(*FieldName));
#endif
}

void FAccelByteCrashReporterModule::EmptyAdditionalInfo()
{
#if BLACKBOX_SDK_USE_ADDITIONAL_KEY_VALUE_DATA_GATHERING
    if (!IsModuleLibraryLoaded()) {
        return;
    }
    bbx_empty_additional_info();
#endif
}

bool FAccelByteCrashReporterModule::UpdateAdditionalInfo(FString FieldName, FString Value)
{
#if BLACKBOX_SDK_USE_ADDITIONAL_KEY_VALUE_DATA_GATHERING
    if (!IsModuleLibraryLoaded()) {
        return false;
    }
    bbx_update_additional_info(TCHAR_TO_UTF8(*FieldName), TCHAR_TO_UTF8(*Value));
    return true;
#else
    return false;
#endif
}

FString FAccelByteCrashReporterModule::GetAdditionalInfoValue(FString FieldName)
{
#if BLACKBOX_SDK_USE_ADDITIONAL_KEY_VALUE_DATA_GATHERING
    if (!IsModuleLibraryLoaded()) {
        return FString();
    }
    std::string Value = bbx_get_additional_info_value(TCHAR_TO_UTF8(*FieldName));
    FString Out = UTF8_TO_TCHAR(Value.c_str());
    return Out;
#else
    return FString();
#endif
}

void FAccelByteCrashReporterModule::RegisterViewportResizedCallback()
{
#if BLACKBOX_UE_WINDOWS
    if (GEngine) {
        OnViewportResizedHandle =
            FViewport::ViewportResizedEvent.AddRaw(this, &FAccelByteCrashReporterModule::ViewportResized);
    }
#endif
}

void FAccelByteCrashReporterModule::UnregisterViewportResizedCallback()
{
#if BLACKBOX_UE_WINDOWS
    if (OnViewportResizedHandle.IsValid()) {
        FViewport::ViewportResizedEvent.Remove(OnViewportResizedHandle);
    }
#endif
}

void FAccelByteCrashReporterModule::ViewportResized(FViewport*, uint32)
{
#if BLACKBOX_UE_WINDOWS
    bbx_notify_change_game_resolution();
#endif
}

void FAccelByteCrashReporterModule::EnableHitchDetection(bool /*bShouldEnable*/)
{
}

void FAccelByteCrashReporterModule::SetFPSDropEnabledForSession(bool bEnable, FOutputDevice& Ar)
{
#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_HITCH_REPORTER && UE_BUILD_DEVELOPMENT
    const bool bWasEnabled = bbx_config_get_enable_hitch_reporter();

    if (bbx_config_set_enable_hitch_reporter_session(bEnable) != 0) {
        Ar.Logf(TEXT("FPS Drop Detection cannot be turned on in this run; see the [FpsDrop] log line for why."));
        return;
    }

    const TCHAR* State = bEnable ? TEXT("ON") : TEXT("OFF");
    Ar.Logf(TEXT("FPS Drop Detection is now %s for this session."), State);
    if (!bEnable && bWasEnabled) {
        Ar.Logf(TEXT("Hitches already captured but not yet uploaded have been discarded."));
    }
    Ar.Logf(TEXT("This does not change the Web/SDK configuration; the next session reverts to it."));
    UE_LOG(LogAccelByteCrashReporter, Log, TEXT("FPS Drop Detection is now %s for this session."), State);
#else
    (void)bEnable;
    Ar.Logf(
        ELogVerbosity::Warning,
        TEXT("FPS Drop Detection is not available in this build (Windows Development builds only)."));
    UE_LOG(LogAccelByteCrashReporter, Warning, TEXT("FPS Drop Detection is not available in this build."));
#endif
}

void FAccelByteCrashReporterModule::RegisterFPSDropConsoleCommands()
{
    if (EnableFPSDropCommand == nullptr) {
        EnableFPSDropCommand = IConsoleManager::Get().RegisterConsoleCommand(
            TEXT("AccelByteCrash.EnableFPSDrop"),
            TEXT("Turn AccelByteCrashReporter FPS Drop Detection on for the rest of this session only."),
            FConsoleCommandWithOutputDeviceDelegate::CreateLambda([this](FOutputDevice& Ar) {
                SetFPSDropEnabledForSession(true, Ar);
            }));
    }

    if (DisableFPSDropCommand == nullptr) {
        DisableFPSDropCommand = IConsoleManager::Get().RegisterConsoleCommand(
            TEXT("AccelByteCrash.DisableFPSDrop"),
            TEXT("Turn AccelByteCrashReporter FPS Drop Detection off for the rest of this session only, discarding "
                 "any hitch not yet uploaded."),
            FConsoleCommandWithOutputDeviceDelegate::CreateLambda([this](FOutputDevice& Ar) {
                SetFPSDropEnabledForSession(false, Ar);
            }));
    }
}

void FAccelByteCrashReporterModule::UnregisterFPSDropConsoleCommands()
{
    if (EnableFPSDropCommand != nullptr) {
        IConsoleManager::Get().UnregisterConsoleObject(EnableFPSDropCommand);
        EnableFPSDropCommand = nullptr;
    }
    if (DisableFPSDropCommand != nullptr) {
        IConsoleManager::Get().UnregisterConsoleObject(DisableFPSDropCommand);
        DisableFPSDropCommand = nullptr;
    }
}

void FAccelByteCrashReporterModule::CheckHitches(int64 Frame)
{
#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_HITCH_REPORTER && UE_BUILD_DEVELOPMENT
    if (!InGameSession)
    {
        return;
    }

    //  when synced, this time will be the full time of the frame, whereas the above don't include any waits
    const FStatsThreadState& Stats = FStatsThreadState::GetLocalState();
    const float GameThreadTimeWithWaits =
        (float)FPlatformTime::ToMilliseconds64(Stats.GetFastThreadFrameTime(Frame, EThreadType::Game));
    const float RenderThreadTimeWithWaits =
        (float)FPlatformTime::ToMilliseconds64(Stats.GetFastThreadFrameTime(Frame, EThreadType::Renderer));
    const float FullFrameTime = FMath::Max(GameThreadTimeWithWaits, RenderThreadTimeWithWaits);

    const uint32_t ConfigMinFps = bbx_config_get_hitch_min_fps();
    FFrameRate MinimumFrameRate = FFrameRate(FMath::Max(1u, ConfigMinFps), 1);

    const float TimeThreshold = MinimumFrameRate.AsInterval() * 1000.0f;
    if (FullFrameTime > TimeThreshold) {
        const float GameThreadTime = FPlatformTime::ToMilliseconds(GGameThreadTime);
        const float RenderThreadTime = FPlatformTime::ToMilliseconds(GRenderThreadTime);
        const float GPUTime = FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles());
        float HitchedFPS = MinimumFrameRate.AsDecimal();
        if (!FMath::IsNearlyZero(FullFrameTime)) {
            HitchedFPS = 1000.0f / FullFrameTime;
        }

        UE_LOG(
            LogAccelByteCrashReporter,
            Log,
            TEXT("Hitch detected: FullFrameTime=%f, GameThreadTimeWithWaits=%f, RenderThreadTimeWithWaits=%f, "
                 "Threshold=%f, GameThreadTime=%f, RenderThreadTime=%f"),
            FullFrameTime,
            GameThreadTimeWithWaits,
            RenderThreadTimeWithWaits,
            TimeThreshold,
            GameThreadTime,
            RenderThreadTime);
    }
#endif
}

FString FAccelByteCrashReporterModule::GetPluginBasePath()
{
    return AccelByteCrashReporterPluginBaseDir();
}

FString FAccelByteCrashReporterModule::GetCrashGUID()
{
#if BLACKBOX_UE_WINDOWS
    auto CrashConfigPath = FPlatformCrashContext::GetCrashConfigFilePath();
    auto ParentPath = FPaths::GetPath(CrashConfigPath);
    return FPaths::GetPathLeaf(ParentPath);
#else
    return FString();
#endif
}

void FAccelByteCrashReporterModule::CreateMatch(
    const FString& PlatformMatchID,
    const FString& PlatformMatchIDType,
    const FOnAccelByteCrashReporterMatchIDRetrievedDelegate& Callback)
{
#if BLACKBOX_SDK_USE_ADT_SESSION_GROUPING
    if (!IsModuleLibraryLoaded()) {
        Callback.ExecuteIfBound(false, "DLL Library is not loaded.", "");
        return;
    }

    OnAccelByteCrashReporterMatchIDRetrieved = Callback;

    bbx_create_match(
        TCHAR_TO_UTF8(*PlatformMatchID), TCHAR_TO_UTF8(*PlatformMatchIDType), &AccelByteCrashReporter::MatchCreatedCallback);
#endif
}

void FAccelByteCrashReporterModule::BeginMatchSession(
    const FString& AccelByteCrashReporterMatchID, const FOnAccelByteCrashReporterMatchSessionStartedDelegate& Callback)
{
#if BLACKBOX_SDK_USE_ADT_SESSION_GROUPING
    if (!IsModuleLibraryLoaded()) {
        Callback.ExecuteIfBound(false, "DLL Library is not loaded.");
        return;
    }

    OnAccelByteCrashReporterMatchSessionStarted = Callback;

    bbx_begin_match_session(TCHAR_TO_UTF8(*AccelByteCrashReporterMatchID), &AccelByteCrashReporter::MatchSessionStartedCallback);
#endif
}

void FAccelByteCrashReporterModule::EndMatchSession(
    const FString& AccelByteCrashReporterMatchID, const FOnAccelByteCrashReporterMatchSessionStartedDelegate& Callback)
{
#if BLACKBOX_SDK_USE_ADT_SESSION_GROUPING
    if (!IsModuleLibraryLoaded()) {
        Callback.ExecuteIfBound(false, "DLL Library is not loaded.");
        return;
    }

    OnAccelByteCrashReporterMatchSessionEnded = Callback;

    bbx_end_match_session(TCHAR_TO_UTF8(*AccelByteCrashReporterMatchID), &AccelByteCrashReporter::MatchSessionEndedCallback);
#endif
}

void FAccelByteCrashReporterModule::ShowIssueReporter()
{
    if (!IsModuleLibraryLoaded()) {
        BBX_LOG_WARN(TEXT("ShowIssueReporter: ADT is not running"));
        return;
    }
    OnIssueReporterTriggered();
}

void FAccelByteCrashReporterModule::StartVideoRecording()
{
    if (!IsModuleLibraryLoaded()) {
        BBX_LOG_WARN(TEXT("StartVideoRecording: ADT is not running"));
        return;
    }
#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_ISSUE_REPORTER
    if (IssueFolder.IsEmpty()) {
        BBX_LOG_WARN(TEXT("StartVideoRecording: Issue Folder is empty - cannot record"));
        return;
    }
    const uint8_t state = bbx_get_video_recording_state();
    if (state == 1 /* RECORDING */ || state == 2 /* PAUSED */) {
        BBX_LOG_WARN(TEXT("StartVideoRecording: a recording is already active - ignoring"));
        return;
    }
    BBX_LOG_INFO(TEXT("[VideoRecorder] START (API)"));
    bbx_capture_video_start(TCHAR_TO_UTF8(*IssueFolder));
#else
    BBX_LOG_WARN(TEXT("StartVideoRecording: not supported on this platform/build"));
#endif
}

void FAccelByteCrashReporterModule::StopVideoRecording()
{
    if (!IsModuleLibraryLoaded()) {
        BBX_LOG_WARN(TEXT("StopVideoRecording: ADT is not running"));
        return;
    }
#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_ISSUE_REPORTER
    BBX_LOG_INFO(TEXT("[VideoRecorder] STOP (API)"));
    bbx_capture_video_stop();
#else
    BBX_LOG_WARN(TEXT("StopVideoRecording: not supported on this platform/build"));
#endif
}

uint8 FAccelByteCrashReporterModule::GetVideoRecordingState()
{
    if (!IsModuleLibraryLoaded()) {
        return 0;
    }
#if BLACKBOX_UE_WINDOWS && BLACKBOX_SDK_USE_ISSUE_REPORTER
    return static_cast<uint8>(bbx_get_video_recording_state());
#else
    return 0;
#endif
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FAccelByteCrashReporterModule, AccelByteCrashReporter)