// Copyright (c) 2022-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.
#pragma once

#include "AccelByteCrashReporterCommon.h"
#include "AccelByteCrashReporterSettings.h"
#include "CoreMinimal.h"
#include "Framework/Commands/InputChord.h"

class AccelByteCrashReporterIssueReporter {
    AccelByteCrashReporterIssueReporter();

private:
#if BLACKBOX_UE_WINDOWS
    static const inline TMap<AccelByteCrashReporterUsableKeysE, FKey> WindowsKeyMapping = {
        {AccelByteCrashReporterUsableKeysE::F1, EKeys::F1},
        {AccelByteCrashReporterUsableKeysE::F2, EKeys::F2},
        {AccelByteCrashReporterUsableKeysE::F3, EKeys::F3},
        {AccelByteCrashReporterUsableKeysE::F4, EKeys::F4},
        {AccelByteCrashReporterUsableKeysE::F5, EKeys::F5},
        {AccelByteCrashReporterUsableKeysE::F6, EKeys::F6},
        {AccelByteCrashReporterUsableKeysE::F7, EKeys::F7},
        {AccelByteCrashReporterUsableKeysE::F8, EKeys::F8},
        {AccelByteCrashReporterUsableKeysE::F9, EKeys::F9},
        {AccelByteCrashReporterUsableKeysE::F10, EKeys::F10},
        {AccelByteCrashReporterUsableKeysE::F11, EKeys::F11},
        {AccelByteCrashReporterUsableKeysE::F12, EKeys::F12},
        {AccelByteCrashReporterUsableKeysE::Unknown, EKeys::Invalid}};
#endif

public:
    static FInputChord GetIssueReporterHotkey();
    static FInputChord GetVideoRecordingHotkey();

    static FKey ConvertStringToFKey(FString KeyString);
    static AccelByteCrashReporterUsableKeysE ConvertStringToEnumKey(FString KeyString);
    static FString ConvertEnumKeyToString(AccelByteCrashReporterUsableKeysE EnumKey);

    static FKey ConvertEnumKeyToFKey(AccelByteCrashReporterUsableKeysE EnumKey);

    /**
     * Serialize an FInputChord to a string.
     *
     * @param InputChord The FInputChord to be serialized.
     * @return A serialized string representation of the FInputChord.
     */
    static FString SerializeInputChord(const FInputChord& InputChord);

    /**
     * Deserialize a string to an FInputChord.
     *
     * @param SerializedString The serialized string representation of an FInputChord.
     * @return The deserialized FInputChord.
     */
    static FInputChord DeserializeInputChord(const FString& SerializedString);

    /**
     * Check if the provided FInputChord combination is already used as a mappings in Unreal Engine.
     *
     * @param ChordToCheck The FInputChord combination to check.
     * @return true if the ChordToCheck is already in use, false otherwise.
     */
    static bool IsChordUsedAsMappings(const FInputChord& ChordToCheck);

    static const uint32 GetKeyCodes(const FKey& InputKey);

    static int TakeStandardScreenshotWithUE(FString IssueFolder);
};