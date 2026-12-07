// Copyright (c) 2019-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "Modules/ModuleManager.h"

DECLARE_MULTICAST_DELEGATE_ThreeParams(
    FOnAccelByteCrashReporterMatchIDRetrieved, bool /*IsSuccessful*/, const FString& /*ErrorMessage*/, const FString& /*MatchID*/);
using FOnAccelByteCrashReporterMatchIDRetrievedDelegate = FOnAccelByteCrashReporterMatchIDRetrieved::FDelegate;

DECLARE_MULTICAST_DELEGATE_TwoParams(
    FOnAccelByteCrashReporterMatchSessionStarted, bool /*IsSuccessful*/, const FString& /*ErrorMessage*/);
using FOnAccelByteCrashReporterMatchSessionStartedDelegate = FOnAccelByteCrashReporterMatchSessionStarted::FDelegate;

DECLARE_MULTICAST_DELEGATE_TwoParams(
    FOnAccelByteCrashReporterMatchSessionEnded, bool /*IsSuccessful*/, const FString& /*ErrorMessage*/);
using FOnAccelByteCrashReporterMatchSessionEndedDelegate = FOnAccelByteCrashReporterMatchSessionEnded::FDelegate;

class ACCELBYTECRASHREPORTER_API IAccelByteCrashReporterModuleInterface : public IModuleInterface {
public:
    /**
     * @brief Get the AGS Crash Reporter, this is the entry point of the SDK
     *
     * @return IAccelByteCrashReporterModuleInterface&
     */
    static IAccelByteCrashReporterModuleInterface& Get()
    {
        return FModuleManager::LoadModuleChecked<IAccelByteCrashReporterModuleInterface>("AccelByteCrashReporter");
    }

    /**
     * @brief Check if the SDK module has been correctly loaded
     *
     * @return true
     * @return false
     */
    static bool IsAvailable() { return FModuleManager::Get().IsModuleLoaded("AccelByteCrashReporter"); }

    /**
     * @brief Tick the SDK
     *
     * @param DeltaTime
     */
    virtual void Tick(float DeltaTime) = 0;

    /**
     * @brief Call this at the start of the game
     *
     */
    virtual void Start() = 0;

    /**
     * @brief Call this at the end of the game
     *
     */
    virtual void Stop() = 0;

    /**
     * @brief Call this on every tick of the game to record the keypresses
     *
     * @param PlayerController
     */
    virtual void FeedKeyboardInput(APlayerController* PlayerController) = 0;

    /**
     * @brief Delete a field in additional info
     *
     * @param FieldName
     */
    virtual void DeleteAdditionalInfoField(FString FieldName) = 0;

    /**
     * @brief Empty the additional info
     *
     */
    virtual void EmptyAdditionalInfo() = 0;

    /**
     * @brief Update / register a new additional info
     *
     * @param FieldName
     * @param Value
     */
    virtual bool UpdateAdditionalInfo(FString FieldName, FString Value) = 0;

    /**
     * @brief Get a registered additional info
     *
     * @param FieldName
     */
    virtual FString GetAdditionalInfoValue(FString FieldName) = 0;

    /**
     * @brief Set true to enable logs from the SDK
     *
     * @param Enable
     */
    virtual void EnableLog(bool Enable) = 0;

    /**
     * @brief Set level of severity of returned logs
     *
     * @param LogSeverity
     */
    virtual void SetLogCallbackSeverity(uint8 MaxLogSeverity) = 0;

    /**
     * @brief update existing session with external user id
     *
     * @param external user id
     */
    virtual void UpdateSessionWithExternalUserID(FString ExternalUserID) = 0;

    /**
     * @brief update existing session with external session id
     *
     * @param external session id
     */
    virtual void UpdateSessionWithExternalSessionID(FString ExternalSessionID) = 0;

    /**
     * @brief Create AccelByteCrashReporter Match for session grouping function
     * 
     * @param PlatformMatchID The match provider id, might be AccelByte Multiplayer Service Session Id, Steam lobby Id, etc
     * @param PlatformMatchIDType The match provider name, might be AccelByte Multiplayer Service (AMS), Steam, etc
     * @param Callback The callback to call when the operation is completed
     * 
     */
    virtual void CreateMatch(
        const FString& PlatformMatchID,
        const FString& PlatformMatchIDType,
        const FOnAccelByteCrashReporterMatchIDRetrievedDelegate& Callback) = 0;

    /**
     * @brief Begin AccelByteCrashReporter Match Session for session grouping function
     * 
     * @param AccelByteCrashReporterMatchID The AccelByteCrashReporter match id returned by the callback in the CreateMatch function
     * @param Callback The callback to call when the operation is completed
     */
    virtual void
    BeginMatchSession(const FString& AccelByteCrashReporterMatchID, const FOnAccelByteCrashReporterMatchSessionStartedDelegate& Callback) = 0;

    /**
     * @brief End AccelByteCrashReporter Match Session for session grouping function
     *
     * @param AccelByteCrashReporterMatchID The AccelByteCrashReporter match id returned by the callback in the CreateMatch function
     * @param Callback The callback to call when the operation is completed
     */
    virtual void
    EndMatchSession(const FString& AccelByteCrashReporterMatchID, const FOnAccelByteCrashReporterMatchSessionEndedDelegate& Callback) = 0;


     /**
     * @brief Show Issue Reporter via API
     *
     */
     virtual void  ShowIssueReporter() = 0;

    /**
     * @brief Start recording an issue video into the SDK's issue folder.
     *
     * The AccelByteCrashReporter helper records until StopVideoRecording() is called or the
     * configured Video Max Duration is reached. No-op if a recording is already
     * active. Requires the issue reporter (and video reporter) to be enabled.
     */
    virtual void StartVideoRecording() = 0;

    /**
     * @brief Stop and save the active issue video recording.
     *
     * The helper transitions to PROCESSING then READY once the file is encoded;
     * poll GetVideoRecordingState() to know when the video-*.h264 is ready.
     */
    virtual void StopVideoRecording() = 0;

    /**
     * @brief Get the current issue video recording state from the helper.
     *
     * @return 0=IDLE, 1=RECORDING, 2=PAUSED, 3=PROCESSING, 4=READY, 5=FAILED.
     */
    virtual uint8 GetVideoRecordingState() = 0;

};
