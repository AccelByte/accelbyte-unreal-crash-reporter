// Copyright (c) 2026 AccelByte Inc. All Rights Reserved.
// This is licensed software from AccelByte Inc, for limitations
// and restrictions contact your company contract manager.

#include "AccelByteCrashReporterTraceCaptureUploader.h"

#include "AccelByteCrashReporterLog.h"
#include "AccelByteCrashReporterTraceCaptureHeartbeat.h"

#include "Async/Async.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformMisc.h"            // FPlatformMisc::GetSHA256Signature
#include "GenericPlatform/GenericPlatformMisc.h" // FSHA256Signature
#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

// Trace capture is a desktop-only (Windows/macOS/Linux) feature; on console and
// mobile this translation unit compiles to nothing. See AccelByteCrashReporterTraceCapture.h.
#if BLACKBOX_TRACE_CAPTURE_SUPPORTED

namespace blackbox {
namespace unreal {
namespace tracecapture {

namespace HeartbeatState
{
    const TCHAR* const Uploading  = TEXT("uploading");
    const TCHAR* const Initiated  = TEXT("initiated");
    const TCHAR* const FailedInit = TEXT("failed_init");
    const TCHAR* const DiskFull   = TEXT("disk_full");
    const TCHAR* const Offline    = TEXT("offline");
    const TCHAR* const AuthFailed = TEXT("auth_failed");
}

// ----------------------------------------------------------------------------
// SHA-256 (self-contained).
//
// SHA-256 is the §13 tamper defense for the long upload-presign TTL. We embed a
// small portable implementation because `FPlatformMisc::GetSHA256Signature` is
// NOT implemented on Windows in UE — it hits `check(false)` ("No SHA256 Platform
// implementation") and crashes. The file is streamed in chunks so large
// `.utrace` files never need to be fully loaded into memory. Hash is returned as
// 64 lowercase hex chars to match the server contract.
// ----------------------------------------------------------------------------
namespace {

struct FBbxSha256
{
    uint32 State[8];
    uint64 BitLen = 0;
    uint8  Buffer[64];
    uint32 BufLen = 0;

    static uint32 Rotr(uint32 X, uint32 N) { return (X >> N) | (X << (32 - N)); }

    void Init()
    {
        State[0] = 0x6a09e667; State[1] = 0xbb67ae85; State[2] = 0x3c6ef372; State[3] = 0xa54ff53a;
        State[4] = 0x510e527f; State[5] = 0x9b05688c; State[6] = 0x1f83d9ab; State[7] = 0x5be0cd19;
        BitLen = 0; BufLen = 0;
    }

    void Transform(const uint8* P)
    {
        static const uint32 K[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };

        uint32 W[64];
        for (int32 i = 0; i < 16; ++i)
        {
            W[i] = ((uint32)P[i * 4] << 24) | ((uint32)P[i * 4 + 1] << 16) | ((uint32)P[i * 4 + 2] << 8) | (uint32)P[i * 4 + 3];
        }
        for (int32 i = 16; i < 64; ++i)
        {
            const uint32 S0 = Rotr(W[i - 15], 7) ^ Rotr(W[i - 15], 18) ^ (W[i - 15] >> 3);
            const uint32 S1 = Rotr(W[i - 2], 17) ^ Rotr(W[i - 2], 19) ^ (W[i - 2] >> 10);
            W[i] = W[i - 16] + S0 + W[i - 7] + S1;
        }

        uint32 a = State[0], b = State[1], c = State[2], d = State[3];
        uint32 e = State[4], f = State[5], g = State[6], h = State[7];
        for (int32 i = 0; i < 64; ++i)
        {
            const uint32 S1 = Rotr(e, 6) ^ Rotr(e, 11) ^ Rotr(e, 25);
            const uint32 Ch = (e & f) ^ (~e & g);
            const uint32 T1 = h + S1 + Ch + K[i] + W[i];
            const uint32 S0 = Rotr(a, 2) ^ Rotr(a, 13) ^ Rotr(a, 22);
            const uint32 Maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32 T2 = S0 + Maj;
            h = g; g = f; f = e; e = d + T1; d = c; c = b; b = a; a = T1 + T2;
        }
        State[0] += a; State[1] += b; State[2] += c; State[3] += d;
        State[4] += e; State[5] += f; State[6] += g; State[7] += h;
    }

    void Update(const uint8* Data, uint64 Len)
    {
        BitLen += Len * 8;
        while (Len > 0)
        {
            const uint32 Take = (uint32)FMath::Min<uint64>(64 - BufLen, Len);
            FMemory::Memcpy(Buffer + BufLen, Data, Take);
            BufLen += Take; Data += Take; Len -= Take;
            if (BufLen == 64) { Transform(Buffer); BufLen = 0; }
        }
    }

    void Final(uint8 Out[32])
    {
        const uint64 SavedBits = BitLen;
        const uint8 Pad = 0x80;
        Update(&Pad, 1);
        const uint8 Zero = 0x00;
        while (BufLen != 56) { Update(&Zero, 1); }
        // Append the original message length (big-endian, 64-bit) directly, so
        // it isn't counted into BitLen again.
        for (int32 i = 0; i < 8; ++i) { Buffer[56 + i] = (uint8)(SavedBits >> ((7 - i) * 8)); }
        Transform(Buffer);
        for (int32 i = 0; i < 8; ++i)
        {
            Out[i * 4]     = (uint8)(State[i] >> 24);
            Out[i * 4 + 1] = (uint8)(State[i] >> 16);
            Out[i * 4 + 2] = (uint8)(State[i] >> 8);
            Out[i * 4 + 3] = (uint8)(State[i]);
        }
    }
};

} // namespace

static FString ComputeFileSha256Hex(const FString& AbsPath)
{
    TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*AbsPath));
    if (!Reader)
    {
        return FString();
    }

    FBbxSha256 Ctx;
    Ctx.Init();

    const int64 ChunkSize = 1 << 20; // 1 MB
    TArray<uint8> Chunk;
    Chunk.SetNumUninitialized((int32)ChunkSize);

    int64 Remaining = Reader->TotalSize();
    while (Remaining > 0)
    {
        const int64 ToRead = FMath::Min<int64>(ChunkSize, Remaining);
        Reader->Serialize(Chunk.GetData(), ToRead);
        if (Reader->IsError())
        {
            Reader->Close();
            return FString();
        }
        Ctx.Update(Chunk.GetData(), (uint64)ToRead);
        Remaining -= ToRead;
    }
    Reader->Close();

    uint8 Digest[32];
    Ctx.Final(Digest);
    return BytesToHex(Digest, 32).ToLower();
}

// ----------------------------------------------------------------------------
// In-flight upload state machine.
// ----------------------------------------------------------------------------

class FTraceCaptureUploader::FInFlight : public TSharedFromThis<FInFlight>
{
public:
    enum class EStage : uint8
    {
        Hashing,             // SHA-256 of the file, on a worker thread
        Init,                // POST /sessions/{id}/traces
        UploadingSingle,     // single PUT (file < 100 MB)
        UploadingMultipart,  // S3 multipart parts
        Finalize,            // POST /traces/{id}/finalize
        Done,
        Failed,
    };

    FInFlight(const FTraceCaptureBootstrap& InBootstrap, const FDetectedTrace& InDetected)
        : Bootstrap(InBootstrap), Detected(InDetected) {}

    void Start();

    // Game thread, from the uploader's Tick; once the hash is ready, go on with StepInit().
    void PollHash();

    bool IsTerminal() const { return Stage == EStage::Done || Stage == EStage::Failed; }

private:
    void StepInit();
    void StepSignAndUploadNextParts();
    void StepFinalize();
    void Fail(const FString& HeartbeatState, const FString& Reason);

    bool ParseInitResponse(const FString& Body);
    bool ParseSignPartsResponse(const FString& Body, const TArray<int32>& RequestedParts);

    // Upload helpers
    void UploadSinglePut(const FString& PresignedUrl);
    void UploadPart(int32 PartNumber, const FString& PresignedUrl);

    FTraceCaptureBootstrap Bootstrap;
    FDetectedTrace         Detected;
    FUploadSidecar         Sidecar;
    EStage                 Stage = EStage::Init;

    // Single-PUT presigned URL captured from init response.
    FString SinglePutUrl;

    // Multipart book-keeping
    int32 TotalParts        = 0;
    int32 NextPartToRequest = 1;
    int32 InflightParts     = 0;
    // part_number -> presigned URL (populated by /parts response).
    TMap<int32, FString> PartUrls;

    // Result of the worker-thread file hash.
    struct FHashResult
    {
        FString Sha256Hex;
        bool    bOffGameThread = false;
    };
    TFuture<FHashResult> HashResult;
    double               HashStartSeconds = 0.0;
};

void FTraceCaptureUploader::FInFlight::Start()
{
    Sidecar.FileSizeBytes = Detected.FileSizeBytes;

    // The hash reads the whole trace file (often hundreds of MB), so it runs on
    // a worker thread; PollHash() continues on the game thread. The task
    // captures only the path: the job may be destroyed while the hash runs.
    Stage            = EStage::Hashing;
    HashStartSeconds = FPlatformTime::Seconds();
    HashResult = Async(EAsyncExecution::ThreadPool, [Path = Detected.AbsolutePath]()
    {
        FHashResult Out;
        Out.bOffGameThread = !IsInGameThread();
        Out.Sha256Hex      = ComputeFileSha256Hex(Path);
        return Out;
    });
}

void FTraceCaptureUploader::FInFlight::PollHash()
{
    if (!(Stage == EStage::Hashing && HashResult.IsValid() && HashResult.IsReady()))
    {
        return;
    }

    const FHashResult Result = HashResult.Get();
    HashResult = TFuture<FHashResult>();

    BBX_LOG_INFO(TEXT("TraceCapture: hashed %s (%lld bytes) in %.2f s, off the game thread: %s"),
                 *Detected.AbsolutePath, Detected.FileSizeBytes,
                 FPlatformTime::Seconds() - HashStartSeconds,
                 Result.bOffGameThread ? TEXT("yes") : TEXT("no"));

    Stage              = EStage::Init;
    Sidecar.FileSha256 = Result.Sha256Hex;
    if (Sidecar.FileSha256.IsEmpty())
    {
        Fail(HeartbeatState::FailedInit, TEXT("failed to read trace file"));
        return;
    }
    StepInit();
}

void FTraceCaptureUploader::FInFlight::StepInit()
{
    // SDK authenticates with the per-game apikey, so init must hit the PUBLIC
    // (apikey) route — same as parts/finalize/fail/heartbeat below. The
    // non-public /profiling/namespaces/... init is IAM-only and 401s the apikey.
    // Requires BE to expose POST /profiling/public/.../sessions/{id}/traces.
    const FString Url = FString::Printf(
        TEXT("%s/profiling/public/namespaces/%s/sessions/%s/traces"),
        *Bootstrap.BaseUrl, *Bootstrap.Namespace, *Bootstrap.SessionId);

    TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
    Body->SetStringField(TEXT("capture_type"),
        Detected.CaptureType == ETraceCaptureType::Auto ? TEXT("auto") : TEXT("mid_session"));
    Body->SetStringField(TEXT("captured_at"), FDateTime::UtcNow().ToIso8601());
    Body->SetStringField(TEXT("platform"),       Bootstrap.Platform);
    Body->SetStringField(TEXT("engine_version"), Bootstrap.EngineVersion);
    Body->SetStringField(TEXT("sdk_version"),    Bootstrap.SdkVersion);
    Body->SetNumberField(TEXT("file_size_bytes_estimate"), (double)Detected.FileSizeBytes);
    Body->SetStringField(TEXT("file_sha256"), Sidecar.FileSha256);
    // Resolved retention (track override, else channel) — the BE sets
    // expires_at = captured_at + retention_days from this.
    Body->SetNumberField(TEXT("retention_days"), Bootstrap.RetentionDays);

    // Recording channels (resolved config) — so the web Traces tab shows them.
    TArray<TSharedPtr<FJsonValue>> ChannelsArr;
    ChannelsArr.Reserve(Bootstrap.Channels.Num());
    for (const FString& Ch : Bootstrap.Channels)
    {
        ChannelsArr.Add(MakeShared<FJsonValueString>(Ch));
    }
    Body->SetArrayField(TEXT("channels"), ChannelsArr);

    FString Serialised;
    const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Serialised);
    FJsonSerializer::Serialize(Body, Writer);

    TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
    Request->SetURL(Url);
    Request->SetVerb(TEXT("POST"));
    Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
    if (!Bootstrap.ApiKey.IsEmpty())
    {
        Request->SetHeader(TEXT("Authorization"), FString::Printf(TEXT("Bearer %s"), *Bootstrap.ApiKey));
    }
    Request->SetContentAsString(Serialised);

    TWeakPtr<FInFlight> WeakSelf = AsShared();
    Request->OnProcessRequestComplete().BindLambda(
        [WeakSelf](FHttpRequestPtr /*Req*/, FHttpResponsePtr Response, bool bSuccess)
    {
        TSharedPtr<FInFlight> Self = WeakSelf.Pin();
        if (!Self.IsValid()) { return; }

        if (!bSuccess || !Response.IsValid())
        {
            Self->Fail(HeartbeatState::Offline, TEXT("init request failed"));
            return;
        }
        const int32 Code = Response->GetResponseCode();
        if (Code == 401 || Code == 403)
        {
            Self->Fail(HeartbeatState::AuthFailed, FString::Printf(TEXT("init %d"), Code));
            return;
        }
        if (Code < 200 || Code >= 300)
        {
            Self->Fail(HeartbeatState::FailedInit,
                       FString::Printf(TEXT("init HTTP %d"), Code));
            return;
        }
        if (!Self->ParseInitResponse(Response->GetContentAsString()))
        {
            Self->Fail(HeartbeatState::FailedInit, TEXT("malformed init response"));
            return;
        }

        FTraceCaptureHeartbeat::Send(Self->Bootstrap, Self->Sidecar.TraceId,
                                     HeartbeatState::Initiated);

        if (Self->Sidecar.Mode == TEXT("single"))
        {
            Self->UploadSinglePut(Self->SinglePutUrl);
        }
        else
        {
            Self->Stage = EStage::UploadingMultipart;
            FTraceCaptureHeartbeat::Send(Self->Bootstrap, Self->Sidecar.TraceId,
                                         HeartbeatState::Uploading);
            Self->StepSignAndUploadNextParts();
        }
    });

    Request->ProcessRequest();
}

bool FTraceCaptureUploader::FInFlight::ParseInitResponse(const FString& BodyStr)
{
    TSharedPtr<FJsonObject> Root;
    const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(BodyStr);
    if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
    {
        return false;
    }
    Root->TryGetStringField(TEXT("trace_id"), Sidecar.TraceId);

    const TSharedPtr<FJsonObject>* UploadObj = nullptr;
    if (Root->TryGetObjectField(TEXT("upload"), UploadObj) && UploadObj && (*UploadObj).IsValid())
    {
        const TSharedPtr<FJsonObject>& U = *UploadObj;
        U->TryGetStringField(TEXT("mode"), Sidecar.Mode);
        U->TryGetStringField(TEXT("upload_id"), Sidecar.UploadId);
        int32 PartSize = MultipartPartSizeBytes;
        if (U->TryGetNumberField(TEXT("part_size_bytes"), PartSize))
        {
            Sidecar.PartSizeBytes = PartSize;
        }
        // Optional single-PUT URL (server may attach to the upload block or root).
        U->TryGetStringField(TEXT("url"), SinglePutUrl);
    }
    // Fallback: some deployments put the single-PUT URL at the JSON root.
    if (SinglePutUrl.IsEmpty())
    {
        Root->TryGetStringField(TEXT("url"), SinglePutUrl);
    }
    if (Sidecar.Mode.IsEmpty())
    {
        Sidecar.Mode = (Sidecar.FileSizeBytes < FTraceCaptureUploader::SinglePutThresholdBytes)
                       ? FString(TEXT("single")) : FString(TEXT("multipart"));
    }
    if (Sidecar.PartSizeBytes <= 0)
    {
        Sidecar.PartSizeBytes = MultipartPartSizeBytes;
    }
    TotalParts = (Sidecar.Mode == TEXT("multipart"))
                 ? (int32)((Sidecar.FileSizeBytes + Sidecar.PartSizeBytes - 1) / Sidecar.PartSizeBytes)
                 : 1;

    return !Sidecar.TraceId.IsEmpty();
}

void FTraceCaptureUploader::FInFlight::UploadSinglePut(const FString& PresignedUrl)
{
    if (PresignedUrl.IsEmpty())
    {
        Fail(HeartbeatState::FailedInit, TEXT("init returned no single-PUT URL"));
        return;
    }

    Stage = EStage::UploadingSingle;
    FTraceCaptureHeartbeat::Send(Bootstrap, Sidecar.TraceId, HeartbeatState::Uploading);

    TArray<uint8> Bytes;
    if (!FFileHelper::LoadFileToArray(Bytes, *Detected.AbsolutePath))
    {
        Fail(HeartbeatState::DiskFull, TEXT("could not read trace file for upload"));
        return;
    }

    TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
    Request->SetURL(PresignedUrl);
    Request->SetVerb(TEXT("PUT"));
    Request->SetHeader(TEXT("Content-Type"), TEXT("application/octet-stream"));
    Request->SetContent(Bytes);

    TWeakPtr<FInFlight> WeakSelf = AsShared();
    Request->OnProcessRequestComplete().BindLambda(
        [WeakSelf](FHttpRequestPtr /*Req*/, FHttpResponsePtr Response, bool bSuccess)
    {
        TSharedPtr<FInFlight> Self = WeakSelf.Pin();
        if (!Self.IsValid()) { return; }
        if (!bSuccess || !Response.IsValid())
        {
            Self->Fail(HeartbeatState::Offline, TEXT("single-PUT failed"));
            return;
        }
        const int32 Code = Response->GetResponseCode();
        if (Code < 200 || Code >= 300)
        {
            Self->Fail(HeartbeatState::FailedInit,
                       FString::Printf(TEXT("single-PUT HTTP %d"), Code));
            return;
        }

        // S3 ETag header used by finalize (single-part list has part_number=1).
        const FString ETag = Response->GetHeader(TEXT("ETag"));
        Self->Sidecar.CompletedParts.Add(1, ETag);
        Self->StepFinalize();
    });

    Request->ProcessRequest();
}

void FTraceCaptureUploader::FInFlight::StepSignAndUploadNextParts()
{
    // Count parts queued this round against the cap too, or the loop would launch
    // every remaining part at once instead of honoring MaxConcurrentParts.
    TArray<int32> ToRequest;
    while (NextPartToRequest <= TotalParts && (InflightParts + ToRequest.Num()) < MaxConcurrentParts)
    {
        if (!Sidecar.CompletedParts.Contains(NextPartToRequest))
        {
            ToRequest.Add(NextPartToRequest);
        }
        ++NextPartToRequest;
    }
    if (ToRequest.Num() == 0 && InflightParts == 0)
    {
        // All parts completed.
        StepFinalize();
        return;
    }
    if (ToRequest.Num() == 0)
    {
        // Wait for in-flight parts to complete; Tick() will revisit.
        return;
    }

    const FString Url = FString::Printf(
        TEXT("%s/profiling/public/namespaces/%s/traces/%s/parts"),
        *Bootstrap.BaseUrl, *Bootstrap.Namespace, *Sidecar.TraceId);

    TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
    Body->SetStringField(TEXT("upload_id"), Sidecar.UploadId);
    TArray<TSharedPtr<FJsonValue>> Nums;
    for (int32 N : ToRequest) { Nums.Add(MakeShared<FJsonValueNumber>(N)); }
    Body->SetArrayField(TEXT("part_numbers"), Nums);

    FString Serialised;
    const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Serialised);
    FJsonSerializer::Serialize(Body, Writer);

    TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
    Request->SetURL(Url);
    Request->SetVerb(TEXT("POST"));
    Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
    if (!Bootstrap.ApiKey.IsEmpty())
    {
        Request->SetHeader(TEXT("Authorization"), FString::Printf(TEXT("Bearer %s"), *Bootstrap.ApiKey));
    }
    Request->SetContentAsString(Serialised);

    TWeakPtr<FInFlight> WeakSelf = AsShared();
    TArray<int32> Requested = ToRequest;
    Request->OnProcessRequestComplete().BindLambda(
        [WeakSelf, Requested](FHttpRequestPtr /*Req*/, FHttpResponsePtr Response, bool bSuccess)
    {
        TSharedPtr<FInFlight> Self = WeakSelf.Pin();
        if (!Self.IsValid()) { return; }
        if (!bSuccess || !Response.IsValid())
        {
            Self->Fail(HeartbeatState::Offline, TEXT("sign-parts failed"));
            return;
        }
        const int32 Code = Response->GetResponseCode();
        if (Code < 200 || Code >= 300)
        {
            Self->Fail(HeartbeatState::FailedInit,
                       FString::Printf(TEXT("sign-parts HTTP %d"), Code));
            return;
        }
        if (!Self->ParseSignPartsResponse(Response->GetContentAsString(), Requested))
        {
            Self->Fail(HeartbeatState::FailedInit, TEXT("malformed sign-parts response"));
            return;
        }
        for (int32 N : Requested)
        {
            const FString* Url = Self->PartUrls.Find(N);
            if (Url && !Url->IsEmpty())
            {
                ++Self->InflightParts;
                Self->UploadPart(N, *Url);
            }
        }
    });

    Request->ProcessRequest();
}

bool FTraceCaptureUploader::FInFlight::ParseSignPartsResponse(const FString& BodyStr,
                                                              const TArray<int32>& RequestedParts)
{
    TSharedPtr<FJsonObject> Root;
    const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(BodyStr);
    if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
    {
        return false;
    }

    const TSharedPtr<FJsonObject>* UrlsObj = nullptr;
    if (!Root->TryGetObjectField(TEXT("presigned_part_urls"), UrlsObj) || !UrlsObj || !(*UrlsObj).IsValid())
    {
        return false;
    }
    for (const auto& Entry : (*UrlsObj)->Values)
    {
        int32 PartNumber = FCString::Atoi(*Entry.Key);
        FString Url;
        if (PartNumber > 0 && Entry.Value.IsValid() && Entry.Value->TryGetString(Url))
        {
            PartUrls.Add(PartNumber, Url);
        }
    }

    // Fail if any requested part lacks a URL: launching zero parts this batch would
    // wedge the state machine forever (nothing re-drives it), so returning false
    // (→ caller Fail()) is the only safe outcome.
    bool bAllRequestedPresent = true;
    for (int32 Requested : RequestedParts)
    {
        if (!PartUrls.Contains(Requested))
        {
            BBX_LOG_WARN(TEXT("TraceCapture: sign-parts response missing presigned URL for part %d"), Requested);
            bAllRequestedPresent = false;
        }
    }
    return bAllRequestedPresent;
}

void FTraceCaptureUploader::FInFlight::UploadPart(int32 PartNumber, const FString& PresignedUrl)
{
    // Read the slice for this part.
    const int64 Offset = (int64)(PartNumber - 1) * (int64)Sidecar.PartSizeBytes;
    const int64 RemainingBytes = Sidecar.FileSizeBytes - Offset;
    const int64 SliceBytes     = FMath::Min((int64)Sidecar.PartSizeBytes, RemainingBytes);

    TArray<uint8> Slice;
    Slice.SetNumUninitialized((int32)SliceBytes);

    TUniquePtr<IFileHandle> Handle(
        FPlatformFileManager::Get().GetPlatformFile().OpenRead(*Detected.AbsolutePath));
    if (!Handle.IsValid() || !Handle->Seek(Offset) || !Handle->Read(Slice.GetData(), SliceBytes))
    {
        --InflightParts;
        Fail(HeartbeatState::DiskFull, FString::Printf(TEXT("could not read part %d"), PartNumber));
        return;
    }

    TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
    Request->SetURL(PresignedUrl);
    Request->SetVerb(TEXT("PUT"));
    Request->SetHeader(TEXT("Content-Type"), TEXT("application/octet-stream"));
    Request->SetContent(MoveTemp(Slice));

    const int32 CapturedPart = PartNumber;
    TWeakPtr<FInFlight> WeakSelf = AsShared();
    Request->OnProcessRequestComplete().BindLambda(
        [WeakSelf, CapturedPart](FHttpRequestPtr /*Req*/, FHttpResponsePtr Response, bool bSuccess)
    {
        TSharedPtr<FInFlight> Self = WeakSelf.Pin();
        if (!Self.IsValid()) { return; }

        --Self->InflightParts;

        if (!bSuccess || !Response.IsValid())
        {
            Self->Fail(HeartbeatState::Offline,
                       FString::Printf(TEXT("part %d upload failed"), CapturedPart));
            return;
        }
        const int32 Code = Response->GetResponseCode();
        if (Code < 200 || Code >= 300)
        {
            Self->Fail(HeartbeatState::FailedInit,
                       FString::Printf(TEXT("part %d HTTP %d"), CapturedPart, Code));
            return;
        }
        Self->Sidecar.CompletedParts.Add(CapturedPart, Response->GetHeader(TEXT("ETag")));

        // Advance state machine: either request more part URLs or finalize.
        Self->StepSignAndUploadNextParts();
    });

    Request->ProcessRequest();
}

void FTraceCaptureUploader::FInFlight::StepFinalize()
{
    Stage = EStage::Finalize;

    const FString Url = FString::Printf(
        TEXT("%s/profiling/public/namespaces/%s/traces/%s/finalize"),
        *Bootstrap.BaseUrl, *Bootstrap.Namespace, *Sidecar.TraceId);

    TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
    Body->SetStringField(TEXT("upload_id"), Sidecar.UploadId);
    Body->SetStringField(TEXT("file_sha256"), Sidecar.FileSha256);

    TArray<TSharedPtr<FJsonValue>> PartsArr;
    Sidecar.CompletedParts.KeySort([](int32 A, int32 B) { return A < B; });
    for (const TPair<int32, FString>& P : Sidecar.CompletedParts)
    {
        TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
        O->SetNumberField(TEXT("part_number"), P.Key);
        O->SetStringField(TEXT("etag"), P.Value);
        PartsArr.Add(MakeShared<FJsonValueObject>(O));
    }
    Body->SetArrayField(TEXT("parts"), PartsArr);

    FString Serialised;
    const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Serialised);
    FJsonSerializer::Serialize(Body, Writer);

    TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
    Request->SetURL(Url);
    Request->SetVerb(TEXT("POST"));
    Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
    if (!Bootstrap.ApiKey.IsEmpty())
    {
        Request->SetHeader(TEXT("Authorization"), FString::Printf(TEXT("Bearer %s"), *Bootstrap.ApiKey));
    }
    Request->SetContentAsString(Serialised);

    TWeakPtr<FInFlight> WeakSelf = AsShared();
    Request->OnProcessRequestComplete().BindLambda(
        [WeakSelf](FHttpRequestPtr /*Req*/, FHttpResponsePtr Response, bool bSuccess)
    {
        TSharedPtr<FInFlight> Self = WeakSelf.Pin();
        if (!Self.IsValid()) { return; }
        if (!bSuccess || !Response.IsValid())
        {
            Self->Fail(HeartbeatState::Offline, TEXT("finalize failed"));
            return;
        }
        const int32 Code = Response->GetResponseCode();
        if (Code < 200 || Code >= 300)
        {
            Self->Fail(HeartbeatState::FailedInit,
                       FString::Printf(TEXT("finalize HTTP %d"), Code));
            return;
        }
        BBX_LOG_INFO(TEXT("TraceCapture: upload finalised — trace_id=%s"), *Self->Sidecar.TraceId);
        Self->Stage = EStage::Done;
    });

    Request->ProcessRequest();
}

void FTraceCaptureUploader::FInFlight::Fail(const FString& HbState, const FString& Reason)
{
    if (Stage == EStage::Failed) { return; }
    Stage = EStage::Failed;

    BBX_LOG_WARN(TEXT("TraceCapture: upload failed (trace=%s, state=%s) — %s"),
                 *Sidecar.TraceId, *HbState, *Reason);

    FTraceCaptureHeartbeat::Send(Bootstrap, Sidecar.TraceId, HbState, Reason);

    // Best-effort fail endpoint — only callable if we got a trace_id back.
    if (!Sidecar.TraceId.IsEmpty())
    {
        const FString Url = FString::Printf(
            TEXT("%s/profiling/public/namespaces/%s/traces/%s/fail"),
            *Bootstrap.BaseUrl, *Bootstrap.Namespace, *Sidecar.TraceId);

        TSharedRef<FJsonObject> Body = MakeShared<FJsonObject>();
        Body->SetStringField(TEXT("reason"), Reason);

        FString Serialised;
        const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Serialised);
        FJsonSerializer::Serialize(Body, Writer);

        TSharedRef<IHttpRequest, ESPMode::ThreadSafe> Request = FHttpModule::Get().CreateRequest();
        Request->SetURL(Url);
        Request->SetVerb(TEXT("POST"));
        Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
        if (!Bootstrap.ApiKey.IsEmpty())
        {
            Request->SetHeader(TEXT("Authorization"), FString::Printf(TEXT("Bearer %s"), *Bootstrap.ApiKey));
        }
        Request->SetContentAsString(Serialised);
        // Fire-and-forget — failure here is benign; sweep worker handles stragglers.
        Request->OnProcessRequestComplete().BindLambda(
            [](FHttpRequestPtr, FHttpResponsePtr, bool) {});
        Request->ProcessRequest();
    }
}

// ----------------------------------------------------------------------------
// FTraceCaptureUploader.
// ----------------------------------------------------------------------------

FTraceCaptureUploader::FTraceCaptureUploader(const FTraceCaptureBootstrap& InBootstrap)
    : Bootstrap(InBootstrap) {}

FTraceCaptureUploader::~FTraceCaptureUploader() = default;

void FTraceCaptureUploader::BeginUpload(const FDetectedTrace& Detected)
{
    // SessionId is assigned asynchronously by the server. Until SetSessionId()
    // delivers it we must not POST init (the URL embeds the session id), so the
    // detection is held and flushed later.
    if (Bootstrap.SessionId.IsEmpty())
    {
        BBX_LOG_INFO(TEXT("TraceCapture: holding trace %s until session id is known"),
                     *Detected.AbsolutePath);
        PendingTraces.Add(Detected);
        return;
    }

    BBX_LOG_INFO(TEXT("TraceCapture: starting upload for %s (%lld bytes)"),
                 *Detected.AbsolutePath, Detected.FileSizeBytes);

    TSharedRef<FInFlight> Job = MakeShared<FInFlight>(Bootstrap, Detected);
    Jobs.Add(Job);
    Job->Start();
}

void FTraceCaptureUploader::SetSessionId(const FString& SessionId)
{
    if (SessionId.IsEmpty() || !Bootstrap.SessionId.IsEmpty())
    {
        // Idempotent: ignore empty and ignore a second assignment.
        return;
    }
    Bootstrap.SessionId = SessionId;
    BBX_LOG_INFO(TEXT("TraceCapture: session id set to %s; flushing %d held trace(s)"),
                 *SessionId, PendingTraces.Num());

    // Flush held detections through the normal path now that the bootstrap
    // carries a valid session id.
    TArray<FDetectedTrace> ToFlush = MoveTemp(PendingTraces);
    PendingTraces.Reset();
    for (const FDetectedTrace& Detected : ToFlush)
    {
        BeginUpload(Detected);
    }
}

void FTraceCaptureUploader::Tick(float /*DeltaSeconds*/)
{
    // Hand finished file hashes over to the state machine, then reap terminal
    // jobs. Active state machines drive themselves from HTTP completion
    // callbacks; the only per-frame work is the hash hand-over and cleanup.
    for (const TSharedRef<FInFlight>& Job : Jobs)
    {
        Job->PollHash();
    }
    for (int32 i = Jobs.Num() - 1; i >= 0; --i)
    {
        if (Jobs[i]->IsTerminal())
        {
            Jobs.RemoveAtSwap(i);
        }
    }
}

void FTraceCaptureUploader::OnComplete(FInFlight& /*Job*/) {}
void FTraceCaptureUploader::OnHardFailure(FInFlight& /*Job*/, const FString& /*Reason*/) {}

} // namespace tracecapture
} // namespace unreal
} // namespace blackbox

#endif // BLACKBOX_TRACE_CAPTURE_SUPPORTED