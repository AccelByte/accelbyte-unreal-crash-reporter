// Copyright (c) 2019-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#pragma once

#include "Misc/MessageDialog.h"
#include "CoreMinimal.h"
#include "Framework/Commands/InputChord.h"
#include "Runtime/Launch/Resources/Version.h"
#include "AccelByteCrashReporterFInputChord.h"
#include "AccelByteCrashReporterLogSeverity.h"
#include "AccelByteCrashReporterSettings.generated.h"

UENUM()
enum class AccelByteCrashReporterConfigValE : uint8 {
    OFF UMETA(DisplayName = "Off"),
    ON UMETA(DisplayName = "On"),
    WEBCONFIG UMETA(DisplayName = "Web Config")
};

struct AccelByteCrashReporterConsoleCommand {
    static FString ConvertConfigEnumToString(const AccelByteCrashReporterConfigValE& value);
    static AccelByteCrashReporterConfigValE ConvertConfigStringToEnum(const FString& value);

    FString Name{};
    FString Help{};
    uint8 SettingVar;
    bool NeedRestartOnChange{};
};

UENUM()
enum class AccelByteCrashReporterUsableKeysE : uint8 {
    F1 UMETA(DisplayName = "F1"),
    F2 UMETA(DisplayName = "F2"),
    F3 UMETA(DisplayName = "F3"),
    F4 UMETA(DisplayName = "F4"),
    F5 UMETA(DisplayName = "F5"),
    F6 UMETA(DisplayName = "F6"),
    F7 UMETA(DisplayName = "F7"),
    F8 UMETA(DisplayName = "F8"),
    F9 UMETA(DisplayName = "F9"),
    F10 UMETA(DisplayName = "F10"),
    F11 UMETA(DisplayName = "F11"),
    F12 UMETA(DisplayName = "F12"),
    Unknown UMETA(Hidden)
};

/**
 * @brief UObject for storing settings into configuration file.
 */
UCLASS(Config = Engine)
class ACCELBYTECRASHREPORTER_API UAccelByteCrashReporterSettings : public UObject {
    GENERATED_BODY()
public:
    UAccelByteCrashReporterSettings();

    UPROPERTY(
        VisibleAnywhere,
        Transient,
        Category = "From AccelByte Client Config",
        meta =
            (DisplayName = "Namespace",
             ToolTip = "From Project Settings > Plugins > AccelByte Unreal Engine 4 Client SDK.",
             EditCondition = "HideMergedAccelByteSettings",
             EditConditionHides,
             HideEditConditionToggle))
    FString InheritedNamespace{};

    UPROPERTY(
        VisibleAnywhere,
        Transient,
        Category = "From AccelByte Client Config",
        meta =
            (DisplayName = "Client Id",
             ToolTip = "From Project Settings > Plugins > AccelByte Unreal Engine 4 Client SDK.",
             EditCondition = "HideMergedAccelByteSettings",
             EditConditionHides,
             HideEditConditionToggle))
    FString InheritedClientId{};

    UPROPERTY(
        VisibleAnywhere,
        Transient,
        Category = "From AccelByte Client Config",
        meta =
            (DisplayName = "Base Url",
             ToolTip = "From Project Settings > Plugins > AccelByte Unreal Engine 4 Client SDK.",
             EditCondition = "HideMergedAccelByteSettings",
             EditConditionHides,
             HideEditConditionToggle))
    FString InheritedBaseUrl{};

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Features",
        meta =
            (DisplayName = "Enable ADT",
             EditCondition = "HideMergedAccelByteSettings",
             EditConditionHides,
             HideEditConditionToggle))
    bool bEnableAdt = false;

    UPROPERTY(GlobalConfig)
    bool bAdtEnableBasicProfiling = false;

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Features",
        meta =
            (DisplayName = "Enable Crash Reporter",
             EditCondition = "HideMergedAccelByteSettings && bEnableAdt",
             EditConditionHides,
             HideEditConditionToggle))
    bool bAdtEnableCrashReporter = true;

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Features",
        meta =
            (DisplayName = "Enable FPS Drop",
             ToolTip = "Allows FPS drop reports from this build. The game's FPS drop setting in the AGS Admin Portal must also be on. Development builds only.",
             EditCondition = "HideMergedAccelByteSettings && bEnableAdt",
             EditConditionHides,
             HideEditConditionToggle))
    bool bAdtEnableFpsDrop = true;

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Features",
        meta =
            (DisplayName = "Skip Session in Editor",
             ToolTip = "The editor creates no ADT session, so nothing from it, crashes included, reaches ADT.\nPackaged and -game builds are not affected. Takes effect the next time the editor starts.",
             EditCondition = "HideMergedAccelByteSettings && bEnableAdt",
             EditConditionHides,
             HideEditConditionToggle))
    bool bAdtSkipSessionInEditor = false;

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Version ID and Build ID (optional)",
        meta =
            (DisplayName = "Version ID",
             ToolTip = "Optional free text, for example 1.4.0. Shown on sessions and crashes so you can tell releases apart.",
             EditCondition = "HideMergedAccelByteSettings && bEnableAdt",
             EditConditionHides,
             HideEditConditionToggle))
    FString AdtVersion{};

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Version ID and Build ID (optional)",
        meta =
            (DisplayName = "Build ID",
             ToolTip = "Optional free text, for example 5521 or a CI build number.",
             EditCondition = "HideMergedAccelByteSettings && bEnableAdt",
             EditConditionHides,
             HideEditConditionToggle))
    FString AdtBuild{};

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Settings",
        meta = (EditCondition = "!HideMergedAccelByteSettings",
                EditConditionHides,
                HideEditConditionToggle))
    FString APIKey{};

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Settings",
        meta =
            (ToolTip = "Leave empty to inherit this value from the AccelByte SDK settings.",
             EditCondition = "!HideMergedAccelByteSettings",
             EditConditionHides,
             HideEditConditionToggle))
    FString ClientId{};

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Settings",
        meta = (EditCondition = "!HideMergedAccelByteSettings", EditConditionHides, HideEditConditionToggle))
    FString GameVersionID{};

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Settings",
        meta =
            (ToolTip = "Leave empty to inherit this value from the AccelByte SDK settings.",
             EditCondition = "!HideMergedAccelByteSettings",
             EditConditionHides,
             HideEditConditionToggle))
    FString Namespace{};

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Settings",
        meta = (EditCondition = "!HideMergedAccelByteSettings",
                EditConditionHides,
                HideEditConditionToggle))
    AccelByteCrashReporterLogSeverity LogSeverity = AccelByteCrashReporterLogSeverity::INFO;

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Settings",
        meta = (EditCondition = "!HideMergedAccelByteSettings",
                EditConditionHides,
                HideEditConditionToggle))
    bool EnableLog{};

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Local Overrides",
        meta = (EditCondition = "!HideMergedAccelByteSettings", EditConditionHides, HideEditConditionToggle))
    AccelByteCrashReporterConfigValE EnableBasicProfiling = AccelByteCrashReporterConfigValE::OFF;

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Local Overrides",
        meta = (EditCondition = "!HideMergedAccelByteSettings", EditConditionHides, HideEditConditionToggle))
    AccelByteCrashReporterConfigValE EnableCrashReporter = AccelByteCrashReporterConfigValE::ON;

    // Not supported through the merged AccelByte SDK yet, so it is hidden there and
    // kept for standalone AccelByteCrashReporter builds. Hiding only removes the editor row: the
    // feature still honours whatever Config/AccelByteCrashReporter.ini sets at runtime.
    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Local Overrides",
        meta = (EditCondition = "!HideMergedAccelByteSettings", EditConditionHides, HideEditConditionToggle))
    AccelByteCrashReporterConfigValE EnableHardwareInformationGathering = AccelByteCrashReporterConfigValE::ON;

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Local Overrides",
        meta = (EditCondition = "!HideMergedAccelByteSettings",
                EditConditionHides,
                HideEditConditionToggle))
    AccelByteCrashReporterConfigValE EnableStoreCrashVideo = AccelByteCrashReporterConfigValE::ON;

    UPROPERTY(GlobalConfig)
    bool HideIssueReporterSettings = false;

    // Set at startup when the AccelByteUe4Sdk module is part of this build. It switches the
    // page to its merged layout: credentials inherited from the AccelByte SDK and shown
    // read-only, the standalone-only fields hidden. Standalone AccelByteCrashReporter builds leave this
    // false and keep every field here.
    UPROPERTY(GlobalConfig)
    bool HideMergedAccelByteSettings = false;

    // The Issue Reporter is not supported through the merged AccelByte SDK yet, so the
    // whole category is hidden there and kept for standalone AccelByteCrashReporter builds. The child
    // rows gained EditConditionHides so they disappear with their master toggle rather
    // than sitting greyed out, which also tidies the standalone reporter-off case.
    // Hiding only removes the editor rows: Config/AccelByteCrashReporter.ini still drives the feature.
    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Issue Reporter",
        Meta =
            (EditCondition = "!HideIssueReporterSettings && !HideMergedAccelByteSettings",
             EditConditionHides,
             HideEditConditionToggle))
    bool EnableIssueReporter = false;

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Issue Reporter",
        Meta =
            (EditCondition =
                 "!HideIssueReporterSettings && !HideMergedAccelByteSettings && EnableIssueReporter",
             EditConditionHides,
             HideEditConditionToggle))
    FAccelByteCrashReporterInputChord IssueReporterHotkey = FAccelByteCrashReporterInputChord(EKeys::F8, false, false, false, false);

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Issue Reporter",
        Meta =
            (EditCondition =
                 "!HideIssueReporterSettings && !HideMergedAccelByteSettings && EnableIssueReporter",
             EditConditionHides,
             HideEditConditionToggle,
             DisplayName = "Video Recording Hotkey"))
    FAccelByteCrashReporterInputChord VideoRecordingHotkey = FAccelByteCrashReporterInputChord(EKeys::F9, false, false, false, false);

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Issue Reporter",
        Meta =
            (EditCondition =
                 "!HideIssueReporterSettings && !HideMergedAccelByteSettings && EnableIssueReporter",
             EditConditionHides,
             HideEditConditionToggle,
             DisplayName = "Enable Video Reporter"))
    bool EnableVideoReporter = true;

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Issue Reporter",
        Meta =
            // Kept on one line: UHT cannot concatenate adjacent string literals.
            (EditCondition = "!HideIssueReporterSettings && !HideMergedAccelByteSettings && EnableIssueReporter && EnableVideoReporter",
             EditConditionHides,
             HideEditConditionToggle,
             DisplayName = "Video Max Duration (sec)",
             ClampMin = "1",
             ClampMax = "300"))
    int32 VideoMaxDurationSec = 15;

    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Issue Reporter",
        Meta =
            (EditCondition =
                 "!HideIssueReporterSettings && !HideMergedAccelByteSettings && EnableIssueReporter",
             EditConditionHides,
             HideEditConditionToggle,
             DisplayName = "Include Log"))
    bool IncludeGameLogInIssueReport = true;

    bool UseUnrealToCaptureScreenshot = false;

    // Not supported through the merged AccelByte SDK yet, so it is hidden there and
    // kept for standalone AccelByteCrashReporter builds. Hiding only removes the editor row: the
    // feature still honours whatever Config/AccelByteCrashReporter.ini sets at runtime.
    UPROPERTY(
        EditAnywhere,
        GlobalConfig,
        Category = "Experimental",
        meta = (EditCondition = "!HideMergedAccelByteSettings", EditConditionHides, HideEditConditionToggle))
    bool ExperimentalServerBuildIdFeature = false;

    // <Property Name, Initial Value>
    TMap<FString, int> NeedToRestartOnChangedProperties{};

    TArray<AccelByteCrashReporterConsoleCommand> ConsoleCommands{};

    void InitializeLocalConfigProperties();

    void InitializeNeedToRestartOnChangeProperties();

    bool CheckNeedToRestart(const FString& ChangedPropertiesName);

    void ApplyLocalConfigProperties();

    void ShowMustRestartDialog();

    /**
     * Show unreal dialog window with customizable title and message.
     *
     * @param DialogTitle the title of the dialog window.
     * @param DialogMessage the message of the dialog window.
     */
    void ShowDialog(const FString& DialogTitle, const FString& DialogMessage);

#if defined(WITH_EDITOR) && WITH_EDITOR
#    if ((ENGINE_MAJOR_VERSION == 4) && (ENGINE_MINOR_VERSION < 25))
    virtual bool CanEditChange(const UProperty* InProperty) const override;
#    else
    virtual bool CanEditChange(const FProperty* InProperty) const override;
#    endif
#endif
private:
    void CreateConsoleCommand(AccelByteCrashReporterConsoleCommand& NewConsoleCommand);
};