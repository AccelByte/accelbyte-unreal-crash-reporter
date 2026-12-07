// Copyright (c) 2019-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#pragma once

#include "CoreMinimal.h"

// Next to ADT v1 the Crash Report Client keeps sending each crash to ADT v1, so AGS gets its own copy of the
// crash at the next start of the game or the editor. The copy is the same upload the Crash Report Client builds
// (zlib-compressed "CR1" container), sent once per crash folder; the record of what was sent is kept in
// Saved/AccelByteCrashReporter/CrashCopies.json.
class FAccelByteCrashReporterCrashCopy
{
public:
    // Where the copy goes: the AGS crash route {BaseUrl}/adt-core/v1/public/namespaces/{Namespace}/crashreport/{ClientId}.
    struct FTarget
    {
        FString BaseUrl;
        FString Namespace;
        FString ClientId;
        // Plugin version, sent in the user agent "AGSCrashReporter/<Version>".
        FString Version;
    };

    // Starts one background scan of Saved/Crashes and returns at once. Files are read and compressed on the thread
    // pool; the record is updated and the HTTP requests run on the game thread, one after another. Call it on the
    // game thread only.
    static void StartScan(const FTarget& Target);

    // True when the crash holds an AGS session ID (OutSessionId) and the Crash Report Client did not send it to AGS.
    // When false, OutReason says why (the crash is then not copied and is recorded as dropped).
    static bool ShouldCopy(const FString& RuntimeXml, const FString& CrashReportClientIni, FString& OutSessionId, FString& OutReason);

    // Returns the XML without the whole ADT v1 session element, nothing else changed; unchanged if it is not there.
    static FString StripAdtV1SessionKey(const FString& RuntimeXml);

    // Builds the zlib-compressed crash container exactly as Unreal's Crash Report Client does
    // (CrashUpload.cpp, CompressData): "CR1" header, folder name, then one entry per file.
    static TArray<uint8> BuildContainer(const FString& FolderName, const TArray<TPair<FString, TArray<uint8>>>& Files);
};
