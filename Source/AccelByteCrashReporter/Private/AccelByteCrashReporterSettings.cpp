// Copyright (c) 2020-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#include "AccelByteCrashReporterSettings.h"

#include "AccelByteCrashReporterLog.h"
#include "AccelByteCrashReporterCoreApi.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Misc/ConfigCacheIni.h"

namespace AccelByteCrashReporter {
bool IsAPIKeyOverriden = true;
bool IsGameVersionIDOverriden = true;
bool IsNamespaceOverriden = true;
} // namespace AccelByteCrashReporter

void AccelByteCrashReporterShowSettingsMessage(const FText& msg, const FText& title)
{
#if (ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION >= 3) || ENGINE_MAJOR_VERSION > 5
    FMessageDialog::Open(EAppMsgType::Type::Ok, msg, title);
#else
    FMessageDialog::Open(EAppMsgType::Type::Ok, msg, &title);
#endif
}

FString AccelByteCrashReporterConsoleCommand::ConvertConfigEnumToString(const AccelByteCrashReporterConfigValE& value)
{
    switch (value) {
    case AccelByteCrashReporterConfigValE::ON:
        return "1";
    case AccelByteCrashReporterConfigValE::OFF:
        return "0";
    default:
        return "webconfig";
    }
}

AccelByteCrashReporterConfigValE AccelByteCrashReporterConsoleCommand::ConvertConfigStringToEnum(const FString& value)
{
    if (value.Equals(TEXT("1")) || value.Equals(TEXT("True"), ESearchCase::IgnoreCase) ||
        value.Equals(TEXT("On"), ESearchCase::IgnoreCase)) {
        return AccelByteCrashReporterConfigValE::ON;
    }
    else if (
        value.Equals(TEXT("0")) || value.Equals(TEXT("False"), ESearchCase::IgnoreCase) ||
        value.Equals(TEXT("Off"), ESearchCase::IgnoreCase)) {
        return AccelByteCrashReporterConfigValE::OFF;
    }

    return AccelByteCrashReporterConfigValE::WEBCONFIG;
}

void UAccelByteCrashReporterSettings::ShowMustRestartDialog()
{
    const FText MustRestartTitle = FText::FromString("AccelByteCrashReporter Setting");
    const FText MustRestartMessage =
        FText::FromString("Unreal Editor must be restarted for the changes to take effect");
    AccelByteCrashReporterShowSettingsMessage(MustRestartMessage, MustRestartTitle);
}

void UAccelByteCrashReporterSettings::ShowDialog(const FString& DialogTitle, const FString& DialogMessage)
{
    const FText Title = FText::FromString(DialogTitle);
    const FText Message = FText::FromString(DialogMessage);
    AccelByteCrashReporterShowSettingsMessage(Message, Title);
}

UAccelByteCrashReporterSettings::UAccelByteCrashReporterSettings()
{
    ConsoleCommands.Add(AccelByteCrashReporterConsoleCommand{
        TEXT("AccelByteCrash.SetBasicProfiling"),
        TEXT("Set AccelByteCrashReporter enable profiling local config"),
        static_cast<uint8>(EnableBasicProfiling)});
    ConsoleCommands.Add(AccelByteCrashReporterConsoleCommand{
        TEXT("AccelByteCrash.SetCrashReporter"),
        TEXT("Set AccelByteCrashReporter enable crash reporter local config"),
        static_cast<uint8>(EnableCrashReporter)});
    ConsoleCommands.Add(AccelByteCrashReporterConsoleCommand{
        TEXT("AccelByteCrash.SetHardwareInformationGathering"),
        TEXT("Set AccelByteCrashReporter enable hardware info gathering local config"),
        static_cast<uint8>(EnableHardwareInformationGathering),
        true});
    ConsoleCommands.Add(AccelByteCrashReporterConsoleCommand{
        TEXT("AccelByteCrash.SetStoreCrashVideo"),
        TEXT("Set AccelByteCrashReporter enable store crash video local config"),
        static_cast<uint8>(EnableStoreCrashVideo)});

    for (auto& NewCommand : ConsoleCommands) { CreateConsoleCommand(NewCommand); }
}

void UAccelByteCrashReporterSettings::InitializeLocalConfigProperties()
{
    bbx_load_local_config(TCHAR_TO_UTF8(FApp::GetProjectName()));

    FString EnableCrashReporterStr = UTF8_TO_TCHAR(bbx_local_config_get_enable_crash_reporter());
    FString EnableStoreCrashVideoStr = UTF8_TO_TCHAR(bbx_local_config_get_store_crash_video());
    FString EnableHardwareGatheringStr = UTF8_TO_TCHAR(bbx_local_config_get_store_dxdiag());
    FString EnableProfilingStr = UTF8_TO_TCHAR(bbx_local_config_get_enable_basic_profiling());

    /*Backward Support*/
    EnableHardwareGatheringStr = "1";
    FString HardwareGatheringValue{};
    FString EngineConfig = FPaths::ProjectConfigDir() / TEXT("DefaultEngine.ini");
    if (GConfig->GetString(
            TEXT("/Script/AccelByteCrashReporter.AccelByteCrashReporterSettings"),
            TEXT("EnableHardwareInformationGathering"),
            HardwareGatheringValue,
            EngineConfig)) {
        if (HardwareGatheringValue.IsEmpty()) {
            EnableHardwareGatheringStr = "0";
        }
        else if (
            HardwareGatheringValue.Equals(TEXT("1")) ||
            HardwareGatheringValue.Equals(TEXT("True"), ESearchCase::IgnoreCase) ||
            HardwareGatheringValue.Equals(TEXT("On"), ESearchCase::IgnoreCase)) {
            EnableHardwareGatheringStr = "1";
            bbx_config_set_store_dxdiag(true);
        }
        else if (
            HardwareGatheringValue.Equals(TEXT("0")) ||
            HardwareGatheringValue.Equals(TEXT("False"), ESearchCase::IgnoreCase) ||
            HardwareGatheringValue.Equals(TEXT("Off"), ESearchCase::IgnoreCase)) {
            EnableHardwareGatheringStr = "0";
            bbx_config_set_store_dxdiag(false);
        }
        else if (HardwareGatheringValue.Equals(TEXT("webconfig"), ESearchCase::IgnoreCase)) {
            EnableHardwareGatheringStr = "webconfig";
        }
    }
    bbx_local_config_set_store_dxdiag(TCHAR_TO_UTF8(*EnableHardwareGatheringStr));

    EnableCrashReporter = AccelByteCrashReporterConsoleCommand::ConvertConfigStringToEnum(EnableCrashReporterStr);
    EnableStoreCrashVideo = AccelByteCrashReporterConsoleCommand::ConvertConfigStringToEnum(EnableStoreCrashVideoStr);
    EnableHardwareInformationGathering = AccelByteCrashReporterConsoleCommand::ConvertConfigStringToEnum(EnableHardwareGatheringStr);
    EnableBasicProfiling = AccelByteCrashReporterConsoleCommand::ConvertConfigStringToEnum(EnableProfilingStr);
}

void UAccelByteCrashReporterSettings::InitializeNeedToRestartOnChangeProperties()
{
    NeedToRestartOnChangedProperties.Add("ExperimentalServerBuildIdFeature", (int)ExperimentalServerBuildIdFeature);
    NeedToRestartOnChangedProperties.Add("EnableHardwareInformationGathering", (int)EnableHardwareInformationGathering);
    NeedToRestartOnChangedProperties.Add("bEnableAdt", (int)bEnableAdt);
}

bool UAccelByteCrashReporterSettings::CheckNeedToRestart(const FString& ChangedPropertiesName)
{
    if (ChangedPropertiesName == "AdtVersion" || ChangedPropertiesName == "AdtBuild") {
        return true;
    }

    if (!NeedToRestartOnChangedProperties.Contains(ChangedPropertiesName)) {
        return false;
    }

    if (ChangedPropertiesName == "ExperimentalServerBuildIdFeature" &&
        NeedToRestartOnChangedProperties["ExperimentalServerBuildIdFeature"] != (int)ExperimentalServerBuildIdFeature) {
        return true;
    }
    else if (
        ChangedPropertiesName == "bEnableAdt" && NeedToRestartOnChangedProperties["bEnableAdt"] != (int)bEnableAdt) {
        return true;
    }
    else if (
        ChangedPropertiesName == "EnableHardwareInformationGathering" &&
        NeedToRestartOnChangedProperties["EnableHardwareInformationGathering"] !=
            (int)EnableHardwareInformationGathering) {
        return true;
    }

    return false;
}

void UAccelByteCrashReporterSettings::ApplyLocalConfigProperties()
{
    bbx_local_config_set_enable_crash_reporter(
        TCHAR_TO_UTF8(*AccelByteCrashReporterConsoleCommand::ConvertConfigEnumToString(EnableCrashReporter)));
    bbx_local_config_set_store_dxdiag(
        TCHAR_TO_UTF8(*AccelByteCrashReporterConsoleCommand::ConvertConfigEnumToString(EnableHardwareInformationGathering)));
    bbx_local_config_set_store_crash_video(
        TCHAR_TO_UTF8(*AccelByteCrashReporterConsoleCommand::ConvertConfigEnumToString(EnableStoreCrashVideo)));
    bbx_local_config_set_enable_basic_profiling(
        TCHAR_TO_UTF8(*AccelByteCrashReporterConsoleCommand::ConvertConfigEnumToString(EnableBasicProfiling)));
}

void UAccelByteCrashReporterSettings::CreateConsoleCommand(AccelByteCrashReporterConsoleCommand& NewConsoleCommand)
{
    IConsoleManager::Get().RegisterConsoleCommand(
        *NewConsoleCommand.Name,
        *NewConsoleCommand.Help,
        FConsoleCommandWithArgsDelegate::CreateLambda([this, &NewConsoleCommand](const TArray<FString>& args) {
            if (args.Num() == 0) {
                UE_LOG(LogAccelByteCrashReporter, Warning, TEXT("Value must be not empty. Expected: [off, on, webconfig)"));
                return;
            }
            auto value = args[0].ToLower();

            if (value == "on") {
                NewConsoleCommand.SettingVar = static_cast<uint8>(AccelByteCrashReporterConfigValE::ON);
            }
            else if (value == "off") {
                NewConsoleCommand.SettingVar = static_cast<uint8>(AccelByteCrashReporterConfigValE::OFF);
            }
            else if (value == "webconfig") {
                NewConsoleCommand.SettingVar = static_cast<uint8>(AccelByteCrashReporterConfigValE::WEBCONFIG);
            }
            else {
                UE_LOG(LogAccelByteCrashReporter, Warning, TEXT("Value not recognized. Expected: [off, on, webconfig]"));
                return;
            }

            if (NewConsoleCommand.NeedRestartOnChange) {
                UE_LOG(LogAccelByteCrashReporter, Warning, TEXT("Unreal must be restarted for the changes to take effect"));
            }

            ApplyLocalConfigProperties();
            bbx_save_local_config(TCHAR_TO_UTF8(FApp::GetProjectName()));
        }));
}

#if WITH_EDITOR

#    if (ENGINE_MAJOR_VERSION == 4) && (ENGINE_MINOR_VERSION < 25)
bool UAccelByteCrashReporterSettings::CanEditChange(const UProperty* InProperty) const
#    else
bool UAccelByteCrashReporterSettings::CanEditChange(const FProperty* InProperty) const
#    endif
{
#    if PLATFORM_WINDOWS
    if (InProperty->GetName() == FString("APIKey"))
        return !AccelByteCrashReporter::IsAPIKeyOverriden;
    else if (InProperty->GetName() == FString("GameVersionID")) {
        return !AccelByteCrashReporter::IsGameVersionIDOverriden;
    }
    else if (InProperty->GetName() == FString("Namespace")) {
        return !AccelByteCrashReporter::IsNamespaceOverriden;
    }
    else
        return true;
#    else
    return false;
#    endif
}
#endif
