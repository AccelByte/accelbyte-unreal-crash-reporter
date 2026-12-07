// Copyright (c) 2019-2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#include "AccelByteCrashReporterCrashCopy.h"

#include "AccelByteCrashReporterLog.h"
#include "Async/Async.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Misc/Compression.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Serialization/MemoryWriter.h"

namespace
{
// A crash is tried at most this many starts; a crash older than this many days, or one the scan skips for good, is dropped.
static constexpr int32 MaxTries = 5;
static constexpr int32 MaxAgeDays = 30;
// Per start, so a folder full of old crashes does not turn one start into a long upload.
static constexpr int32 MaxCopiesPerStart = 5;
// The minidump is left out above this size (the full dump of a crash can be far larger).
static constexpr int64 MaxMinidumpBytes = 50 * 1024 * 1024;

static const TCHAR* const StateSent = TEXT("sent");
static const TCHAR* const StateDropped = TEXT("dropped");
static const TCHAR* const StatePending = TEXT("pending");

// The AGS route marker. A Crash Report Client that already sent the crash to AGS has this in its DataRouterUrl.
static const TCHAR* const AgsCrashRoutePart = TEXT("/adt-core/v1/public/namespaces/");
// Key this plugin writes into the crash context, and the ADT v1 key that the copy must not carry.
static const TCHAR* const AgsSessionKeyName = TEXT("AccelByteCrash.SessionID");
static const TCHAR* const AdtV1SessionOpenTag = TEXT("<BlackBox.SessionID>");   // rename_plugin: keep
static const TCHAR* const AdtV1SessionCloseTag = TEXT("</BlackBox.SessionID>"); // rename_plugin: keep
static const TCHAR* const AdtV1HelperLogName = TEXT("blackbox_helper.log");     // rename_plugin: keep

// What the record holds for one crash folder.
struct FCopyEntry
{
    FString State;
    int32 Tries = 0;
    FString Last;
    int32 Http = 0;
    FString Reason;
};

typedef TMap<FString, FCopyEntry> FCopyRecord;

// One crash folder the worker thread has looked at. Empty State means: upload Body.
struct FCopyPlan
{
    FString Folder;
    FString State;
    FString Reason;
    FString Timestamp;
    TArray<uint8> Body;
};

// Everything one scan keeps between its steps on the game thread.
struct FScanState
{
    FAccelByteCrashReporterCrashCopy::FTarget Target;
    FCopyRecord Record;
    TArray<FCopyPlan> Uploads;
    int32 Next = 0;
};

// True from StartScan until the last answer of the scan; game thread only. One scan at a time.
static bool GScanRunning = false;

static FString RecordPath()
{
    return FPaths::ProjectSavedDir() / TEXT("AccelByteCrashReporter") / TEXT("CrashCopies.json");
}

static FCopyRecord LoadRecord()
{
    FCopyRecord Record;
    FString Text;
    if (!FFileHelper::LoadFileToString(Text, *RecordPath())) {
        return Record;
    }
    TSharedPtr<FJsonObject> Root;
    const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
    if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid()) {
        BBX_LOG_WARN(TEXT("Crash copy record %s is not valid JSON; starting a new one"), *RecordPath());
        return Record;
    }
    const TSharedPtr<FJsonObject>* Crashes = nullptr;
    if (!Root->TryGetObjectField(TEXT("crashes"), Crashes) || Crashes == nullptr || !Crashes->IsValid()) {
        return Record;
    }
    for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*Crashes)->Values) {
        const TSharedPtr<FJsonObject> Object = Pair.Value.IsValid() ? Pair.Value->AsObject() : nullptr;
        if (!Object.IsValid()) {
            continue;
        }
        FCopyEntry Entry;
        Object->TryGetStringField(TEXT("state"), Entry.State);
        Object->TryGetNumberField(TEXT("tries"), Entry.Tries);
        Object->TryGetStringField(TEXT("last"), Entry.Last);
        Object->TryGetNumberField(TEXT("http"), Entry.Http);
        Object->TryGetStringField(TEXT("reason"), Entry.Reason);
        Record.Add(Pair.Key, Entry);
    }
    return Record;
}

static void SaveRecord(const FCopyRecord& Record)
{
    const TSharedRef<FJsonObject> Crashes = MakeShared<FJsonObject>();
    for (const TPair<FString, FCopyEntry>& Pair : Record) {
        const TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
        Object->SetStringField(TEXT("state"), Pair.Value.State);
        Object->SetNumberField(TEXT("tries"), Pair.Value.Tries);
        Object->SetStringField(TEXT("last"), Pair.Value.Last);
        Object->SetNumberField(TEXT("http"), Pair.Value.Http);
        Object->SetStringField(TEXT("reason"), Pair.Value.Reason);
        Crashes->SetObjectField(Pair.Key, Object);
    }
    const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
    Root->SetObjectField(TEXT("crashes"), Crashes);

    FString Text;
    const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Text);
    if (!FJsonSerializer::Serialize(Root, Writer)) {
        BBX_LOG_WARN(TEXT("Crash copy record could not be serialized"));
        return;
    }
    const FString Path = RecordPath();
    IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
    if (!FFileHelper::SaveStringToFile(Text, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM)) {
        BBX_LOG_WARN(TEXT("Crash copy record %s could not be written"), *Path);
    }
}

static bool IsUuid(const FString& Value)
{
    if (Value.Len() != 36) {
        return false;
    }
    for (int32 Index = 0; Index < Value.Len(); ++Index) {
        const bool bDash = Index == 8 || Index == 13 || Index == 18 || Index == 23;
        if (bDash ? Value[Index] != TEXT('-') : !FChar::IsHexDigit(Value[Index])) {
            return false;
        }
    }
    return true;
}

// The text between <Name> and </Name>, trimmed; false when the element is not there.
static bool ReadElement(const FString& Xml, const FString& Name, FString& OutValue)
{
    const FString Open = FString::Printf(TEXT("<%s>"), *Name);
    const FString Close = FString::Printf(TEXT("</%s>"), *Name);
    const int32 Start = Xml.Find(Open, ESearchCase::CaseSensitive);
    if (Start == INDEX_NONE) {
        return false;
    }
    const int32 ValueStart = Start + Open.Len();
    const int32 End = Xml.Find(Close, ESearchCase::CaseSensitive, ESearchDir::FromStart, ValueStart);
    if (End == INDEX_NONE) {
        return false;
    }
    OutValue = Xml.Mid(ValueStart, End - ValueStart).TrimStartAndEnd();
    return true;
}

// The DataRouterUrl of a CrashReportClient.ini; empty when there is none.
static FString ReadDataRouterUrl(const FString& Ini)
{
    TArray<FString> Lines;
    Ini.ParseIntoArrayLines(Lines);
    for (const FString& Line : Lines) {
        FString Key;
        FString Value;
        if (Line.TrimStartAndEnd().Split(TEXT("="), &Key, &Value) && Key.TrimEnd().Equals(TEXT("DataRouterUrl"), ESearchCase::IgnoreCase)) {
            return Value.TrimStartAndEnd().TrimQuotes();
        }
    }
    return FString();
}

static TArray<uint8> ToUtf8Bytes(const FString& Text)
{
    const FTCHARToUTF8 Utf8(*Text);
    TArray<uint8> Bytes;
    Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
    return Bytes;
}

// Worker thread: reads one crash folder and decides what to do with it.
static void PlanFolder(const FString& FolderPath, const FString& XmlName, const FDateTime& XmlTime, FCopyPlan& Plan)
{
    FString Xml;
    FFileHelper::LoadFileToString(Xml, *(FolderPath / XmlName));
    FString Ini;
    FFileHelper::LoadFileToString(Ini, *(FolderPath / TEXT("CrashReportClient.ini")));

    FString SessionId;
    FString Reason;
    if (!FAccelByteCrashReporterCrashCopy::ShouldCopy(Xml, Ini, SessionId, Reason)) {
        Plan.State = StateDropped;
        Plan.Reason = Reason;
        return;
    }

    TArray<TPair<FString, TArray<uint8>>> Files;

    // The runtime XML without ADT v1's session key. When there is nothing to remove the file goes as it is.
    const FString Stripped = FAccelByteCrashReporterCrashCopy::StripAdtV1SessionKey(Xml);
    TArray<uint8> XmlBytes;
    if (Stripped.Len() == Xml.Len()) {
        FFileHelper::LoadFileToArray(XmlBytes, *(FolderPath / XmlName));
    }
    else {
        XmlBytes = ToUtf8Bytes(Stripped);
    }
    Files.Emplace(XmlName, MoveTemp(XmlBytes));

    TArray<FString> Logs;
    IFileManager::Get().FindFiles(Logs, *(FolderPath / TEXT("*.log")), true, false);
    for (const FString& Log : Logs) {
        if (Log.Equals(AdtV1HelperLogName, ESearchCase::IgnoreCase)) {
            continue;
        }
        TArray<uint8> Bytes;
        if (FFileHelper::LoadFileToArray(Bytes, *(FolderPath / Log))) {
            Files.Emplace(Log, MoveTemp(Bytes));
        }
    }

    const TCHAR* const OtherFiles[] = {
        TEXT("UEMinidump.dmp"), TEXT("additional_info.json"), TEXT("DxDiagOutput.txt"), TEXT("CrashReportClient.ini")};
    for (const TCHAR* Name : OtherFiles) {
        const FString Path = FolderPath / Name;
        if (IFileManager::Get().FileSize(*Path) < 0) {
            continue;
        }
        if (FCString::Strcmp(Name, TEXT("UEMinidump.dmp")) == 0 && IFileManager::Get().FileSize(*Path) > MaxMinidumpBytes) {
            continue;
        }
        TArray<uint8> Bytes;
        if (FFileHelper::LoadFileToArray(Bytes, *Path)) {
            Files.Emplace(Name, MoveTemp(Bytes));
        }
    }

    // This plugin's session, not the folder's own session_id file (either core may have written that last).
    Files.Emplace(TEXT("session_id"), ToUtf8Bytes(SessionId));

    Plan.Body = FAccelByteCrashReporterCrashCopy::BuildContainer(FPaths::GetCleanFilename(FolderPath), Files);
    if (Plan.Body.Num() == 0) {
        Plan.State = StateDropped;
        Plan.Reason = TEXT("the upload could not be built");
        return;
    }
    Plan.Timestamp = XmlTime.ToIso8601();
}

static void SendNext(const TSharedRef<FScanState>& Scan);

static void FinishScan()
{
    GScanRunning = false;
}

// Game thread: the answer (or no answer, code 0) for the upload at Scan->Next.
static void OnAnswer(const TSharedRef<FScanState>& Scan, int32 Code)
{
    const FCopyPlan& Plan = Scan->Uploads[Scan->Next];
    FCopyEntry& Entry = Scan->Record.FindOrAdd(Plan.Folder);
    Entry.Last = FDateTime::UtcNow().ToIso8601();
    Entry.Http = Code;
    bool bStop = false;
    switch (Code) {
        case 204:
            Entry.State = StateSent;
            Entry.Reason = TEXT("stored by AGS");
            break;
        case 404:
            Entry.State = StateDropped;
            Entry.Reason = TEXT("AGS has no session for this crash");
            break;
        case 400:
        case 413:
            Entry.State = StateDropped;
            Entry.Reason = TEXT("AGS refused the crash as invalid or too large");
            break;
        case 403:
            Entry.State = StateDropped;
            Entry.Reason = TEXT("crash reporting is off in AGS, or the client is not in the namespace");
            bStop = true;
            break;
        case 429:
            Entry.State = StatePending;
            Entry.Reason = TEXT("the AGS monthly crash limit is reached");
            bStop = true;
            break;
        default:
            Entry.Tries += 1;
            Entry.State = Entry.Tries >= MaxTries ? StateDropped : StatePending;
            Entry.Reason = Code == 0 ? FString(TEXT("no answer from AGS")) : FString::Printf(TEXT("AGS answered %d"), Code);
            break;
    }
    SaveRecord(Scan->Record);
    BBX_LOG_INFO(TEXT("AGS copy of crash %s: %s (HTTP %d)"), *Plan.Folder, *Entry.State, Code);

    if (bStop) {
        FinishScan();
        return;
    }
    Scan->Next += 1;
    SendNext(Scan);
}

// Game thread: sends the upload at Scan->Next, or ends the scan when there is none left.
static void SendNext(const TSharedRef<FScanState>& Scan)
{
    if (!Scan->Uploads.IsValidIndex(Scan->Next)) {
        FinishScan();
        return;
    }
    FCopyPlan& Plan = Scan->Uploads[Scan->Next];
    const FString Url = FString::Printf(
        TEXT("%s/adt-core/v1/public/namespaces/%s/crashreport/%s?Timestamp=%s"),
        *Scan->Target.BaseUrl,
        *Scan->Target.Namespace,
        *Scan->Target.ClientId,
        *Plan.Timestamp);

    const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
    Request->SetVerb(TEXT("POST"));
    Request->SetURL(Url);
    Request->SetHeader(TEXT("Content-Type"), TEXT("application/octet-stream"));
    Request->SetHeader(TEXT("User-Agent"), FString::Printf(TEXT("AGSCrashReporter/%s"), *Scan->Target.Version));
    Request->SetContent(MoveTemp(Plan.Body));
    Request->OnProcessRequestComplete().BindLambda(
        [Scan](FHttpRequestPtr, FHttpResponsePtr Response, bool bConnectedSuccessfully) {
            OnAnswer(Scan, bConnectedSuccessfully && Response.IsValid() ? Response->GetResponseCode() : 0);
        });
    if (!Request->ProcessRequest()) {
        OnAnswer(Scan, 0);
    }
}

// Game thread: takes what the worker found, records the skipped folders, then sends the uploads one by one.
static void TakeResults(const TSharedRef<FScanState>& Scan, TArray<FCopyPlan>&& Plans)
{
    bool bRecordChanged = false;
    for (FCopyPlan& Plan : Plans) {
        if (Plan.State.IsEmpty()) {
            Scan->Uploads.Add(MoveTemp(Plan));
            continue;
        }
        FCopyEntry& Entry = Scan->Record.FindOrAdd(Plan.Folder);
        Entry.State = Plan.State;
        Entry.Last = FDateTime::UtcNow().ToIso8601();
        Entry.Http = 0;
        Entry.Reason = Plan.Reason;
        bRecordChanged = true;
        BBX_LOG_INFO(TEXT("AGS copy of crash %s: %s (HTTP %d)"), *Plan.Folder, *Entry.State, 0);
    }
    if (bRecordChanged) {
        SaveRecord(Scan->Record);
    }
    SendNext(Scan);
}
} // namespace

void FAccelByteCrashReporterCrashCopy::StartScan(const FTarget& Target)
{
    if (!IsInGameThread() || GScanRunning) {
        return;
    }
    if (Target.BaseUrl.IsEmpty() || Target.Namespace.IsEmpty() || Target.ClientId.IsEmpty()) {
        return;
    }
    GScanRunning = true;

    const TSharedRef<FScanState> Scan = MakeShared<FScanState>();
    Scan->Target = Target;
    Scan->Target.BaseUrl.RemoveFromEnd(TEXT("/"));
    Scan->Record = LoadRecord();

    // A copy of the record for the worker, which only reads it.
    const FCopyRecord KnownRecord = Scan->Record;
    Async(EAsyncExecution::ThreadPool, [Scan, KnownRecord]() {
        struct FFolder
        {
            FString Name;
            FString XmlName;
            FDateTime XmlTime;
        };
        const FString CrashesDir = FPaths::ProjectSavedDir() / TEXT("Crashes");
        TArray<FString> Names;
        IFileManager::Get().FindFiles(Names, *(CrashesDir / TEXT("*")), false, true);

        TArray<FFolder> Folders;
        for (const FString& Name : Names) {
            TArray<FString> XmlFiles;
            IFileManager::Get().FindFiles(XmlFiles, *(CrashesDir / Name / TEXT("*.runtime-xml")), true, false);
            if (XmlFiles.Num() == 0) {
                continue;
            }
            const FDateTime XmlTime = IFileManager::Get().GetTimeStamp(*(CrashesDir / Name / XmlFiles[0]));
            if (XmlTime == FDateTime::MinValue()) {
                continue;
            }
            Folders.Add({Name, XmlFiles[0], XmlTime});
        }
        Folders.Sort([](const FFolder& Left, const FFolder& Right) { return Left.XmlTime > Right.XmlTime; });

        TArray<FCopyPlan> Plans;
        int32 Copies = 0;
        const FDateTime Now = FDateTime::UtcNow();
        for (const FFolder& Folder : Folders) {
            const FCopyEntry* Known = KnownRecord.Find(Folder.Name);
            if (Known != nullptr && (Known->State == StateSent || Known->State == StateDropped)) {
                continue;
            }
            FCopyPlan Plan;
            Plan.Folder = Folder.Name;
            if ((Now - Folder.XmlTime).GetTotalDays() > MaxAgeDays) {
                Plan.State = StateDropped;
                Plan.Reason = TEXT("older than 30 days");
                Plans.Add(MoveTemp(Plan));
                continue;
            }
            if (Copies >= MaxCopiesPerStart) {
                // Left for the next start; the plan is not made, so the crash stays as it is in the record.
                continue;
            }
            PlanFolder(CrashesDir / Folder.Name, Folder.XmlName, Folder.XmlTime, Plan);
            if (Plan.State.IsEmpty()) {
                Copies += 1;
            }
            Plans.Add(MoveTemp(Plan));
        }

        AsyncTask(ENamedThreads::GameThread, [Scan, Plans = MoveTemp(Plans)]() mutable { TakeResults(Scan, MoveTemp(Plans)); });
    });
}

bool FAccelByteCrashReporterCrashCopy::ShouldCopy(
    const FString& RuntimeXml, const FString& CrashReportClientIni, FString& OutSessionId, FString& OutReason)
{
    FString SessionId;
    if (!ReadElement(RuntimeXml, AgsSessionKeyName, SessionId) || !IsUuid(SessionId)) {
        OutReason = TEXT("no AGS session in this crash");
        return false;
    }
    if (ReadDataRouterUrl(CrashReportClientIni).Contains(AgsCrashRoutePart)) {
        OutReason = TEXT("the Crash Report Client sent it to AGS");
        return false;
    }
    OutSessionId = SessionId;
    OutReason.Reset();
    return true;
}

FString FAccelByteCrashReporterCrashCopy::StripAdtV1SessionKey(const FString& RuntimeXml)
{
    const int32 Start = RuntimeXml.Find(AdtV1SessionOpenTag, ESearchCase::CaseSensitive);
    if (Start == INDEX_NONE) {
        return RuntimeXml;
    }
    const int32 End = RuntimeXml.Find(AdtV1SessionCloseTag, ESearchCase::CaseSensitive, ESearchDir::FromStart, Start);
    if (End == INDEX_NONE) {
        return RuntimeXml;
    }
    const int32 After = End + FCString::Strlen(AdtV1SessionCloseTag);
    return RuntimeXml.Left(Start) + RuntimeXml.Mid(After);
}

TArray<uint8> FAccelByteCrashReporterCrashCopy::BuildContainer(
    const FString& FolderName, const TArray<TPair<FString, TArray<uint8>>>& Files)
{
    // The layout of CompressData in the engine's CrashUpload.cpp: header, then one entry per file.
    TArray<uint8> Uncompressed;
    FMemoryWriter Writer(Uncompressed, false, true);

    const FString UeCrashName = FolderName + TEXT(".uecrash");
    int32 UncompressedSize = 0;
    int32 FileCount = 0;
    const auto WriteHeader = [&](FArchive& Ar) {
        // The three bytes "CR1" tell the backend this is the current header layout.
        static const char Marker[] = "CR1";
        Ar.Serialize(const_cast<char*>(Marker), 3);
        FolderName.SerializeAsANSICharArray(Ar, 260);
        UeCrashName.SerializeAsANSICharArray(Ar, 260);
        Ar << UncompressedSize;
        Ar << FileCount;
    };

    // Placeholder sizes first, the real ones once the entries are written.
    WriteHeader(Writer);

    int32 Index = 0;
    for (const TPair<FString, TArray<uint8>>& File : Files) {
        Writer << Index;
        File.Key.SerializeAsANSICharArray(Writer, 260);
        // Saving does not change the array; the archive operator only takes a non-const reference.
        TArray<uint8>& Data = const_cast<TArray<uint8>&>(File.Value);
        Writer << Data;
        Index += 1;
    }

    UncompressedSize = Uncompressed.Num();
    FileCount = Index;
    FMemoryWriter HeaderWriter(Uncompressed);
    WriteHeader(HeaderWriter);

    TArray<uint8> Compressed;
    Compressed.SetNumUninitialized(FCompression::CompressMemoryBound(NAME_Zlib, UncompressedSize));
    int32 CompressedSize = Compressed.Num();
    if (!FCompression::CompressMemory(NAME_Zlib, Compressed.GetData(), CompressedSize, Uncompressed.GetData(), UncompressedSize)) {
        return TArray<uint8>();
    }
    Compressed.SetNum(CompressedSize);
    return Compressed;
}
