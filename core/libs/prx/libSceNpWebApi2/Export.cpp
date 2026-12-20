#include "prx/libSceNetCtl/include/Online.hpp"
#include "prx/libSceNpWebApi2/include/InventoryExports.hpp"
#include "prx/libSceNpWebApi2/include/Api.hpp"
#include <cerrno>
#include <cstdint>
#include <cstddef>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"
#include <atomic>
#include <cstring>
#include <algorithm>
#include <cctype>
#include <deque>
#include <random>
#include <vector>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "prx/libc/include/general/ExportMacros.hpp"
#include "prx/libSceNpWebApi2/include/Firmware320Exports.hpp"

// The PSN web API has no service behind it: handles can be created, but requests fail.
static constexpr int SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT = static_cast<int>(0x80553402);
static constexpr int SCE_NP_WEBAPI2_ERROR_INVALID_LIB_CONTEXT_ID = static_cast<int>(0x80553403);
static constexpr int SCE_NP_WEBAPI2_ERROR_UNAVAILABLE = static_cast<int>(0x80553406);
static constexpr int SCE_NP_WEBAPI2_ERROR_INVALID_CONTEXT = static_cast<int>(0x80553404);
static constexpr int SCE_NP_WEBAPI2_ERROR_USER_CONTEXT_NOT_FOUND = static_cast<int>(0x80553405);
static constexpr int SCE_NP_WEBAPI2_ERROR_REQUEST_NOT_FOUND = static_cast<int>(0x80553406);
static constexpr int SCE_NP_WEBAPI2_ERROR_INVALID_HANDLE = static_cast<int>(0x8055340D);
static constexpr int SCE_NP_WEBAPI2_ERROR_INVALID_CONTENT_PARAMETER = static_cast<int>(0x80553408);
static constexpr int SCE_NP_WEBAPI2_ERROR_USER_CONTEXT_ALREADY_EXISTS = static_cast<int>(0x8055340A);
static constexpr int SCE_NP_WEBAPI2_ERROR_NOT_MULTIPART_REQUEST = static_cast<int>(0x80553414);
static std::atomic<int> g_nextHandle{1};

static_assert(sizeof(NpWebApi2PushContextId) == 37);

static_assert(sizeof(NpWebApi2MemoryPoolStats) == 32);

struct PushHandle {
    std::int32_t libraryContextId;
    std::uint32_t timeout = 0;
    bool aborted = false;
};

// Library, user and request contexts (upstream 873e7ac931); pushHandles is guarded by g_stateMutex too.
struct RequestState {
    bool isMultipart = false;
    bool aborted = false;
    std::uint32_t timeout = 0;
    std::vector<std::pair<std::string, std::string>> headers;
    std::vector<std::size_t> parts;
    std::string contentType;
    std::string boundary;
};

class FlatRequestMap {
public:
    struct Slot {
        std::int64_t key = 0;
        RequestState value{};
    };

    RequestState* find(std::int64_t key) {
        if (size_ == 0 || key == 0) return nullptr;
        const std::size_t mask = slots_.size() - 1;
        std::size_t index = hashKey(key) & mask;
        while (slots_[index].key != 0) {
            if (slots_[index].key == key) return &slots_[index].value;
            index = (index + 1) & mask;
        }
        return nullptr;
    }

    bool contains(std::int64_t key) const {
        if (size_ == 0 || key == 0) return false;
        const std::size_t mask = slots_.size() - 1;
        std::size_t index = hashKey(key) & mask;
        while (slots_[index].key != 0) {
            if (slots_[index].key == key) return true;
            index = (index + 1) & mask;
        }
        return false;
    }

    void emplace(std::int64_t key, RequestState&& value) {
        if ((size_ + 1) * 10 >= slots_.size() * 7) {
            rehash(slots_.empty() ? 16 : slots_.size() * 2);
        }
        const std::size_t mask = slots_.size() - 1;
        std::size_t index = hashKey(key) & mask;
        while (slots_[index].key != 0) {
            if (slots_[index].key == key) {
                slots_[index].value = std::move(value);
                return;
            }
            index = (index + 1) & mask;
        }
        slots_[index].key = key;
        slots_[index].value = std::move(value);
        ++size_;
    }

    bool erase(std::int64_t key) {
        if (size_ == 0 || key == 0) return false;
        const std::size_t mask = slots_.size() - 1;
        std::size_t index = hashKey(key) & mask;
        while (slots_[index].key != 0) {
            if (slots_[index].key == key) {
                eraseAt(index);
                return true;
            }
            index = (index + 1) & mask;
        }
        return false;
    }

private:
    static std::size_t hashKey(std::int64_t key) {
        std::uint64_t x = static_cast<std::uint64_t>(key);
        x ^= x >> 33;
        x *= 0xff51afd7ed558ccduLL;
        x ^= x >> 33;
        return static_cast<std::size_t>(x);
    }

    void eraseAt(std::size_t hole) {
        const std::size_t mask = slots_.size() - 1;
        std::size_t cur = (hole + 1) & mask;
        while (slots_[cur].key != 0) {
            const std::size_t home = hashKey(slots_[cur].key) & mask;
            if (((cur - home) & mask) >= ((cur - hole) & mask)) {
                slots_[hole] = std::move(slots_[cur]);
                hole = cur;
            }
            cur = (cur + 1) & mask;
        }
        slots_[hole].key = 0;
        slots_[hole].value = {};
        --size_;
    }

    void rehash(std::size_t capacity) {
        std::vector<Slot> grown(capacity);
        const std::size_t mask = capacity - 1;
        for (auto& slot : slots_) {
            if (slot.key == 0) continue;
            std::size_t index = hashKey(slot.key) & mask;
            while (grown[index].key != 0) {
                index = (index + 1) & mask;
            }
            grown[index] = std::move(slot);
        }
        slots_ = std::move(grown);
    }

    std::vector<Slot> slots_;
    std::size_t size_ = 0;
};

struct UserContext {
    int userId = -1;
    std::uint32_t nextRequestSlot = 1;
    FlatRequestMap requests;
};

struct LibraryContext {
    std::size_t poolSize = 0;
    std::uint16_t nextUserSlot = 1;
    std::vector<std::pair<int, UserContext>> userContexts;
};

static std::mutex g_stateMutex;
static std::uint16_t g_nextLibContextSlot = 1;
static std::vector<std::pair<int, LibraryContext>> g_libraryContexts;

template <typename Value>
static Value* FindById(std::vector<std::pair<int, Value>>& entries, int id) {
    for (auto& entry : entries) {
        if (entry.first == id) return &entry.second;
    }
    return nullptr;
}

template <typename Value>
static bool EraseById(std::vector<std::pair<int, Value>>& entries, int id) {
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].first == id) {
            if (i + 1 < entries.size()) entries[i] = std::move(entries.back());
            entries.pop_back();
            return true;
        }
    }
    return false;
}

static int UnpackLibContextIdFromUser(int userContextId) {
    return static_cast<int>(static_cast<std::uint32_t>(userContextId) >> 16);
}

static int UnpackLibContextIdFromRequest(std::int64_t requestId) {
    return static_cast<int>(static_cast<std::uint64_t>(requestId) >> 48);
}

static int UnpackUserContextIdFromRequest(std::int64_t requestId) {
    return static_cast<int>(static_cast<std::uint64_t>(requestId) >> 32);
}

static LibraryContext* FindLibraryContextLocked(int libCtxId) {
    return FindById(g_libraryContexts, libCtxId);
}

static int FindUserContextLocked(int userContextId, UserContext*& outUserCtx) {
    LibraryContext* libCtx = FindLibraryContextLocked(UnpackLibContextIdFromUser(userContextId));
    if (!libCtx) return SCE_NP_WEBAPI2_ERROR_INVALID_CONTEXT;
    UserContext* userCtx = FindById(libCtx->userContexts, userContextId);
    if (!userCtx) return SCE_NP_WEBAPI2_ERROR_USER_CONTEXT_NOT_FOUND;
    outUserCtx = userCtx;
    return 0;
}

static int FindRequestLocked(std::int64_t requestId, RequestState*& outRequest) {
    LibraryContext* libCtx = FindLibraryContextLocked(UnpackLibContextIdFromRequest(requestId));
    if (!libCtx) return SCE_NP_WEBAPI2_ERROR_INVALID_CONTEXT;
    UserContext* userCtx = FindById(libCtx->userContexts, UnpackUserContextIdFromRequest(requestId));
    if (!userCtx) return SCE_NP_WEBAPI2_ERROR_USER_CONTEXT_NOT_FOUND;
    RequestState* request = userCtx->requests.find(requestId);
    if (!request) return SCE_NP_WEBAPI2_ERROR_REQUEST_NOT_FOUND;
    outRequest = request;
    return 0;
}

static int AllocateLibraryContextIdLocked() {
    for (std::uint32_t attempt = 0; attempt < 0x7FFFu; ++attempt) {
        const int candidate = static_cast<int>(g_nextLibContextSlot);
        g_nextLibContextSlot = g_nextLibContextSlot >= 0x7FFFu ? 1u : static_cast<std::uint16_t>(g_nextLibContextSlot + 1u);
        if (!FindLibraryContextLocked(candidate)) return candidate;
    }
    return 0;
}

static int AllocateUserContextIdLocked(int libCtxId, LibraryContext& libCtx) {
    for (std::uint32_t attempt = 0; attempt < 0xFFFFu; ++attempt) {
        const std::uint16_t slot = libCtx.nextUserSlot;
        libCtx.nextUserSlot = libCtx.nextUserSlot == 0xFFFFu ? 1u : static_cast<std::uint16_t>(libCtx.nextUserSlot + 1u);
        const int candidate = static_cast<int>((static_cast<std::uint32_t>(libCtxId) << 16) | slot);
        if (!FindById(libCtx.userContexts, candidate)) return candidate;
    }
    return 0;
}

static std::int64_t AllocateRequestIdLocked(int userCtxId, UserContext& userCtx) {
    for (std::uint32_t attempt = 0; attempt < 0x7FFFFFFFu; ++attempt) {
        const std::uint32_t slot = userCtx.nextRequestSlot;
        userCtx.nextRequestSlot = userCtx.nextRequestSlot >= 0x7FFFFFFFu ? 1u : userCtx.nextRequestSlot + 1u;
        const std::int64_t candidate = static_cast<std::int64_t>((static_cast<std::uint64_t>(static_cast<std::uint32_t>(userCtxId)) << 32) | slot);
        if (!userCtx.requests.contains(candidate)) return candidate;
    }
    return 0;
}

static int CreateLibraryContext(size_t poolSize) {
    std::lock_guard lock(g_stateMutex);
    const int libCtxId = AllocateLibraryContextIdLocked();
    if (libCtxId == 0) return SCE_NP_WEBAPI2_ERROR_INVALID_CONTEXT;
    g_libraryContexts.emplace_back(libCtxId, LibraryContext{poolSize});
    return libCtxId;
}
static std::vector<std::pair<int, PushHandle>> pushHandles;

// Push events. Contexts, filters and callbacks are kept here; the launcher sends the events
// (session and invitation news) over the bridge, they are queued on the bridge's thread and handed
// to the game's callbacks on its own thread from sceNpCheckCallback. Nothing comes from Sony.
struct NpWebApi2PushEventDataType {
    char value[65];
};

struct NpWebApi2PushEventExtdDataKey {
    char value[33];
};

struct NpWebApi2PushEventFilterParameter {
    NpWebApi2PushEventDataType dataType;
    const NpWebApi2PushEventExtdDataKey* extdDataKey;
    std::size_t extdDataKeyNum;
};

static_assert(sizeof(NpWebApi2PushEventFilterParameter) == 88);

struct NpWebApi2PushEventExtdData {
    NpWebApi2PushEventExtdDataKey extdDataKey;
    const char* data;
    std::size_t dataLen;
};

static_assert(sizeof(NpWebApi2PushEventExtdData) == 56);

struct NpWebApi2PeerAddressA {
    std::uint64_t accountId;
    std::int32_t platform;
    std::int32_t reserved;
};

static_assert(sizeof(NpWebApi2PeerAddressA) == 16);

struct NpWebApi2OnlineId {
    char data[16];
    char term;
    char dummy[3];
};

static_assert(sizeof(NpWebApi2OnlineId) == 20);

using NpWebApi2PushEventCallback = void(APS5_VABI*)(std::int32_t userContextId, std::int32_t callbackId, const char* npServiceName, std::uint32_t npServiceLabel,
    const NpWebApi2PeerAddressA* to, const NpWebApi2OnlineId* toOnlineId, const NpWebApi2PeerAddressA* from, const NpWebApi2OnlineId* fromOnlineId,
    const NpWebApi2PushEventDataType* dataType, const char* data, std::size_t dataLen, const NpWebApi2PushEventExtdData* extdData, std::size_t extdDataNum,
    void* userArg);
using NpWebApi2PushEventPushContextCallback = void(APS5_VABI*)(std::int32_t userContextId, std::int32_t callbackId, const NpWebApi2PushContextId* pushContextId,
    std::int32_t callbackType, const char* npServiceName, std::uint32_t npServiceLabel, const NpWebApi2PeerAddressA* to, const NpWebApi2OnlineId* toOnlineId,
    const NpWebApi2PeerAddressA* from, const NpWebApi2OnlineId* fromOnlineId, const NpWebApi2PushEventDataType* dataType, const char* data, std::size_t dataLen,
    const NpWebApi2PushEventExtdData* extdData, std::size_t extdDataNum, void* userArg);

static constexpr std::int32_t PushContextCallbackReceived = 0;
static constexpr std::int32_t PlatformPs5 = 4;
static constexpr std::size_t MaxFilterParameters = 256;
static constexpr std::size_t MaxQueuedPushEvents = 256;

struct PushFilter {
    int libraryContextId = 0;
    std::optional<std::string> service;
    std::vector<std::string> dataTypes;
};

struct PushCallback {
    int userContextId = 0;
    int filterId = 0;
    void* function = nullptr;
    void* userArg = nullptr;
    bool pushContext = false;
};

struct PushContext {
    int userContextId = 0;
    bool started = false;
};

static std::mutex g_pushMutex;
static std::unordered_map<int, PushFilter> g_pushFilters;
static std::unordered_map<int, PushCallback> g_pushCallbacks;
static std::unordered_map<std::string, PushContext> g_pushContexts;
static std::deque<Online::Wire::PushEvent> g_pushQueue;

static std::string NewPushContextId() {
    static std::mutex randomMutex;
    static std::mt19937_64 random{std::random_device{}()};
    std::uint64_t high = 0;
    std::uint64_t low = 0;
    {
        std::lock_guard lock(randomMutex);
        high = random();
        low = random();
    }
    high = (high & ~0xF000ull) | 0x4000ull;
    low = (low & ~(0xC000ull << 48)) | (0x8000ull << 48);
    char text[37];
    std::snprintf(text, sizeof(text), "%08x-%04x-%04x-%04x-%012llx", static_cast<unsigned>(high >> 32), static_cast<unsigned>((high >> 16) & 0xFFFF),
        static_cast<unsigned>(high & 0xFFFF), static_cast<unsigned>(low >> 48), static_cast<unsigned long long>(low & 0xFFFFFFFFFFFFull));
    return text;
}

static bool FilterMatches(const PushFilter& filter, const Online::Wire::PushEvent& event) {
    if (filter.service && !filter.service->empty() && *filter.service != event.service) return false;
    return filter.dataTypes.empty() || std::find(filter.dataTypes.begin(), filter.dataTypes.end(), event.dataType) != filter.dataTypes.end();
}

static void QueuePushEvent(const Online::Wire::PushEvent& event) {
    std::lock_guard lock(g_pushMutex);
    if (g_pushQueue.size() >= MaxQueuedPushEvents) g_pushQueue.pop_front();
    g_pushQueue.push_back(event);
}

static void CopyText(char* out, std::size_t size, std::string_view text) {
    std::memset(out, 0, size);
    std::memcpy(out, text.data(), std::min(text.size(), size - 1));
}

static void DispatchPushEvents() {
    std::deque<Online::Wire::PushEvent> events;
    {
        std::lock_guard lock(g_pushMutex);
        events.swap(g_pushQueue);
    }
    if (events.empty()) return;
    const auto account = Online::CurrentAccount();
    for (const auto& event : events) {
        struct Target {
            int callbackId;
            PushCallback callback;
            std::string context;
        };
        std::vector<Target> targets;
        {
            std::lock_guard lock(g_pushMutex);
            for (const auto& [callbackId, callback] : g_pushCallbacks) {
                const auto filter = g_pushFilters.find(callback.filterId);
                if (filter == g_pushFilters.end() || !FilterMatches(filter->second, event)) continue;
                if (!callback.pushContext) {
                    if (event.pushContextId.empty()) targets.push_back({callbackId, callback, {}});
                    continue;
                }
                for (const auto& [contextId, context] : g_pushContexts) {
                    if (context.userContextId != callback.userContextId) continue;
                    if (!event.pushContextId.empty() && event.pushContextId != contextId) continue;
                    targets.push_back({callbackId, callback, contextId});
                }
            }
        }
        Online::Call call("libSceNpWebApi2", "PushEventDelivered");
        call.Args([&](Online::Fields& in) {
            in.Text("np_service_name", event.service).Text("data_type", event.dataType).Text("push_context_id", event.pushContextId).Data("data", event.data.data(), event.data.size());
        });
        const std::string data(event.data.begin(), event.data.end());
        NpWebApi2PushEventDataType dataType{};
        CopyText(dataType.value, sizeof(dataType.value), event.dataType);
        std::vector<NpWebApi2PushEventExtdData> extended(event.extended.size());
        for (std::size_t index = 0; index < event.extended.size(); ++index) {
            CopyText(extended[index].extdDataKey.value, sizeof(extended[index].extdDataKey.value), event.extended[index].first);
            extended[index].data = event.extended[index].second.c_str();
            extended[index].dataLen = event.extended[index].second.size();
        }
        NpWebApi2PeerAddressA to{account ? account->account.accountId : event.to, PlatformPs5, 0};
        if (event.to != 0) to.accountId = event.to;
        NpWebApi2OnlineId toOnlineId{};
        if (account) CopyText(reinterpret_cast<char*>(&toOnlineId), sizeof(toOnlineId.data) + 1, account->account.onlineId);
        NpWebApi2PeerAddressA from{event.from, PlatformPs5, 0};
        NpWebApi2OnlineId fromOnlineId{};
        CopyText(reinterpret_cast<char*>(&fromOnlineId), sizeof(fromOnlineId.data) + 1, event.fromOnlineId);
        const auto* extendedData = extended.empty() ? nullptr : extended.data();
        for (const auto& target : targets) {
            if (target.callback.pushContext) {
                NpWebApi2PushContextId context{};
                CopyText(context.value, sizeof(context.value), target.context);
                reinterpret_cast<NpWebApi2PushEventPushContextCallback>(target.callback.function)(target.callback.userContextId, target.callbackId, &context,
                    PushContextCallbackReceived, event.service.c_str(), event.label, &to, &toOnlineId, event.from ? &from : nullptr, event.from ? &fromOnlineId : nullptr,
                    &dataType, data.c_str(), data.size(), extendedData, extended.size(), target.callback.userArg);
            } else {
                reinterpret_cast<NpWebApi2PushEventCallback>(target.callback.function)(target.callback.userContextId, target.callbackId, event.service.c_str(),
                    event.label, &to, &toOnlineId, event.from ? &from : nullptr, event.from ? &fromOnlineId : nullptr, &dataType, data.c_str(), data.size(),
                    extendedData, extended.size(), target.callback.userArg);
            }
        }
        call.Done([&](Online::Fields& out) { out.Uint("callbacks", targets.size()); });
    }
}

static void ListenForPushEvents() {
    static std::once_flag once;
    if (!Online::Enabled()) return;
    std::call_once(once, [] {
        OnlineSetPushReceiver_nid_no_patch(QueuePushEvent);
        OnlineSetPushDispatcher_nid_no_patch(DispatchPushEvents);
    });
}

struct BridgedRequest {
    int userContextId = 0;
    std::string apiGroup;
    std::string path;
    std::string method;
    Online::Wire::Pairs headers;
    std::optional<Online::Wire::WebReply> reply;
    std::size_t readOffset = 0;
};

static constexpr std::size_t MaxBridgedHeaders = 64;
static constexpr std::size_t MaxBridgedBody = 8u * 1024u * 1024u;
static constexpr std::uint32_t BridgedTimeoutMilliseconds = 30000;
static std::mutex g_bridgedMutex;
static std::unordered_map<int, int> g_bridgedUsers;
static std::unordered_map<std::int64_t, BridgedRequest> g_bridgedRequests;

static std::string CopyText(const char* text) {
    return text ? std::string(text) : std::string();
}

static bool SameHeaderName(std::string_view left, std::string_view right) {
    return left.size() == right.size() && std::equal(left.begin(), left.end(), right.begin(), [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
    });
}

// A header of the launcher's reply. Every HTTP reply has a Content-Length, so when the launcher
// leaves it out it is the body's size.
static std::optional<std::string> ReplyHeader(std::int64_t requestId, const char* name) {
    if (!name) return std::nullopt;
    std::lock_guard lock(g_bridgedMutex);
    const auto found = g_bridgedRequests.find(requestId);
    if (found == g_bridgedRequests.end() || !found->second.reply) return std::nullopt;
    for (const auto& [field, value] : found->second.reply->headers) {
        if (SameHeaderName(field, name)) return value;
    }
    if (SameHeaderName("Content-Length", name)) return std::to_string(found->second.reply->body.size());
    return std::nullopt;
}

static bool CopyOutRequestId(int64_t* requestId, int64_t created) {
    const int savedErrno = errno;
    const bool copied = GuestCopyOut_nid_no_patch(requestId, &created, sizeof(created));
    errno = savedErrno;
    return copied;
}

static int RegisterRequestForUser(int userContextId, bool isMultipart, int64_t* requestId, std::int64_t* createdOut = nullptr) {
    std::lock_guard lock(g_stateMutex);
    UserContext* userCtx = nullptr;
    const int lookupError = FindUserContextLocked(userContextId, userCtx);
    if (lookupError != 0) return lookupError;
    const std::int64_t created = AllocateRequestIdLocked(userContextId, *userCtx);
    if (created == 0) return SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT;
    if (requestId != nullptr && !CopyOutRequestId(requestId, created)) return SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT;
    userCtx->requests.emplace(created, RequestState{isMultipart});
    if (createdOut) *createdOut = created;
    return 0;
}

static int CopyGuestStringPreservingErrno(const char* source, std::size_t maximum, std::string& out) {
    const int savedErrno = errno;
    const int status = CopyGuestString_nid_no_patch(source, maximum, out);
    errno = savedErrno;
    return status;
}

static int AppendCopiedRequestHeader(std::int64_t requestId, std::string fieldName, std::string value) {
    std::lock_guard lock(g_stateMutex);
    RequestState* request = nullptr;
    const int lookupError = FindRequestLocked(requestId, request);
    if (lookupError != 0) return lookupError;
    request->headers.emplace_back(std::move(fieldName), std::move(value));
    return 0;
}

extern "C" {

int APS5_VABI sceNpWebApi2IntGlobalPush2Initialize() {
    NotImplemented_nid_no_patch(__func__);
}

int APS5_VABI sceNpWebApi2IntGlobalPush2Terminate() {
    NotImplemented_nid_no_patch(__func__);
}


int APS5_VABI sceNpWebApi2AbortRequest(int64_t request_id) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("request_id", static_cast<std::int64_t>(request_id)); });
    std::lock_guard lock(g_stateMutex);
    RequestState* request = nullptr;
    const int lookupError = FindRequestLocked(request_id, request);
    if (lookupError != 0) return call.Return(lookupError);
    request->aborted = true;
    return call.Return(0);
}

int APS5_VABI sceNpWebApi2AddHttpRequestHeader(int64_t request_id, const char* field_name, const char* value) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("request_id", static_cast<std::int64_t>(request_id)).Str("field_name", field_name).Str("value", value); });
    if (!field_name || !value) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    std::string fieldNameCopy;
    std::string valueCopy;
    if (CopyGuestStringPreservingErrno(field_name, 4096, fieldNameCopy) != 0) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    if (CopyGuestStringPreservingErrno(value, 4096, valueCopy) != 0) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    const int added = AppendCopiedRequestHeader(request_id, fieldNameCopy, valueCopy);
    if (added != 0) return call.Return(added);
    if (Online::Enabled()) {
        std::lock_guard lock(g_bridgedMutex);
        const auto found = g_bridgedRequests.find(request_id);
        if (found != g_bridgedRequests.end() && found->second.headers.size() < MaxBridgedHeaders) found->second.headers.emplace_back(std::move(fieldNameCopy), std::move(valueCopy));
    }
    return call.Return(0);
}

int APS5_VABI sceNpWebApi2AddWebTraceTag(std::int64_t requestId, const char* value) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("requestId", static_cast<std::int64_t>(requestId)).Str("value", value); });
    if (!value) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    std::string tagCopy;
    if (CopyGuestStringPreservingErrno(value, 4096, tagCopy) != 0) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    return call.Return(AppendCopiedRequestHeader(requestId, "X-Psn-WebTrace-Tag", std::move(tagCopy)));
}

void APS5_VABI sceNpWebApi2CheckTimeout(void) {
    Online::Call call("libSceNpWebApi2", __func__);
}

int APS5_VABI sceNpWebApi2CreateRequest(int user_context_id, const char* api_group, const char* path, const char* method, const void* content_parameter, int64_t* request_id) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("user_context_id", static_cast<std::int64_t>(user_context_id)).Str("api_group", api_group).Str("path", path).Str("method", method).Ptr("content_parameter", content_parameter).Ptr("request_id", request_id); });
    if (!api_group || !path || !method) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    if (content_parameter) {
        const auto* fields = static_cast<const std::uint64_t*>(content_parameter);
        std::uint64_t first = 0;
        std::uint64_t second = 0;
        const int savedErrno = errno;
        const bool firstCopied = GuestCopyIn_nid_no_patch(&first, &fields[0], sizeof(first));
        const bool secondCopied = !firstCopied || first == 0 || GuestCopyIn_nid_no_patch(&second, &fields[1], sizeof(second));
        errno = savedErrno;
        if (!firstCopied || !secondCopied) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
        if (first != 0 && second == 0) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_CONTENT_PARAMETER);
    }
    if (!request_id) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    std::int64_t created = 0;
    const int registered = RegisterRequestForUser(user_context_id, false, request_id, &created);
    if (registered != 0) return call.Return(registered);
    if (Online::Enabled()) {
        std::lock_guard lock(g_bridgedMutex);
        g_bridgedRequests[created] = BridgedRequest{user_context_id, CopyText(api_group), CopyText(path), CopyText(method), {}, std::nullopt, 0};
    }
    return call.Return(0, [&](Online::Fields& out) { out.Int("request_id", created); });
}

int APS5_VABI sceNpWebApi2CreateUserContext(int lib_ctx_id, int user_id) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("lib_ctx_id", static_cast<std::int64_t>(lib_ctx_id)).Int("user_id", static_cast<std::int64_t>(user_id)); });
    if (lib_ctx_id <= 0 || lib_ctx_id >= 0x8000) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_LIB_CONTEXT_ID);
    if (user_id == -1) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    int userContextId = 0;
    {
        std::lock_guard lock(g_stateMutex);
        LibraryContext* libCtx = FindLibraryContextLocked(lib_ctx_id);
        if (!libCtx) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_CONTEXT);
        for (const auto& entry : libCtx->userContexts) {
            if (entry.second.userId == user_id) return call.Return(SCE_NP_WEBAPI2_ERROR_USER_CONTEXT_ALREADY_EXISTS);
        }
        userContextId = AllocateUserContextIdLocked(lib_ctx_id, *libCtx);
        if (userContextId == 0) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
        libCtx->userContexts.emplace_back(userContextId, UserContext{user_id});
    }
    if (Online::Enabled()) {
        std::lock_guard lock(g_bridgedMutex);
        g_bridgedUsers[userContextId] = user_id;
    }
    return call.Return(userContextId);
}

int APS5_VABI sceNpWebApi2DeleteRequest(int64_t request_id) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("request_id", static_cast<std::int64_t>(request_id)); });
    {
        std::lock_guard lock(g_stateMutex);
        LibraryContext* libCtx = FindLibraryContextLocked(UnpackLibContextIdFromRequest(request_id));
        if (!libCtx) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_CONTEXT);
        UserContext* userCtx = FindById(libCtx->userContexts, UnpackUserContextIdFromRequest(request_id));
        if (!userCtx) return call.Return(SCE_NP_WEBAPI2_ERROR_USER_CONTEXT_NOT_FOUND);
        if (!userCtx->requests.erase(request_id)) return call.Return(SCE_NP_WEBAPI2_ERROR_REQUEST_NOT_FOUND);
    }
    {
        std::lock_guard lock(g_bridgedMutex);
        g_bridgedRequests.erase(request_id);
    }
    return call.Return(0);
}

int APS5_VABI sceNpWebApi2DeleteUserContext(int user_context_id) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("user_context_id", static_cast<std::int64_t>(user_context_id)); });
    {
        std::lock_guard lock(g_stateMutex);
        LibraryContext* libCtx = FindLibraryContextLocked(UnpackLibContextIdFromUser(user_context_id));
        if (!libCtx) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_CONTEXT);
        if (!EraseById(libCtx->userContexts, user_context_id)) return call.Return(SCE_NP_WEBAPI2_ERROR_USER_CONTEXT_NOT_FOUND);
    }
    {
        std::lock_guard lock(g_bridgedMutex);
        g_bridgedUsers.erase(user_context_id);
        std::erase_if(g_bridgedRequests, [user_context_id](const auto& item) { return item.second.userContextId == user_context_id; });
    }
    return call.Return(0);
}

int APS5_VABI sceNpWebApi2GetHttpResponseHeaderValue(int64_t request_id, const char* field_name, char* value, size_t value_size) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("request_id", static_cast<std::int64_t>(request_id)).Str("field_name", field_name).Ptr("value", value).Uint("value_size", static_cast<std::uint64_t>(value_size)); });
    const auto header = ReplyHeader(request_id, field_name);
    if (!header) return call.Return(SCE_NP_WEBAPI2_ERROR_UNAVAILABLE);
    if (!value || value_size <= header->size()) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    std::memcpy(value, header->c_str(), header->size() + 1);
    return call.Return(0, [&](Online::Fields& out) { out.Text("value", *header); });
}

int APS5_VABI sceNpWebApi2GetHttpResponseHeaderValueLength(int64_t request_id, const char* field_name, size_t* value_length) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("request_id", static_cast<std::int64_t>(request_id)).Str("field_name", field_name).Ptr("value_length", value_length); });
    const auto header = ReplyHeader(request_id, field_name);
    if (!header) return call.Return(SCE_NP_WEBAPI2_ERROR_UNAVAILABLE);
    if (!value_length) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    *value_length = header->size();
    return call.Return(0, [&](Online::Fields& out) { out.Uint("value_length", *value_length); });
}

int APS5_VABI sceNpWebApi2Initialize(int lib_http_ctx_id, size_t pool_size) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("lib_http_ctx_id", static_cast<std::int64_t>(lib_http_ctx_id)).Uint("pool_size", static_cast<std::uint64_t>(pool_size)); });
    (void)lib_http_ctx_id;
    return call.Return(CreateLibraryContext(pool_size));
}

int APS5_VABI sceNpWebApi2GetMemoryPoolStats(int libraryContextId, NpWebApi2MemoryPoolStats* stats) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("libraryContextId", static_cast<std::int64_t>(libraryContextId)).Ptr("stats", stats); });
    std::lock_guard lock(g_stateMutex);
    const LibraryContext* libCtx = FindLibraryContextLocked(libraryContextId);
    if (!libCtx) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_CONTEXT);
    if (!stats) return call.Return(0);
    NpWebApi2MemoryPoolStats localStats{};
    localStats.pool_size = libCtx->poolSize;
    const int savedErrno = errno;
    const bool copied = GuestCopyOut_nid_no_patch(stats, &localStats, sizeof(localStats));
    errno = savedErrno;
    if (!copied) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    return call.Return(0);
}

int APS5_VABI sceNpWebApi2PushEventCreateFilter(int lib_ctx_id, int handle_id, const char* np_service_name, uint32_t np_service_label, const void* filter_param, size_t filter_param_num) {
    Online::Call call("libSceNpWebApi2", __func__);
    PushFilter filter;
    filter.libraryContextId = lib_ctx_id;
    if (np_service_name) filter.service = std::string(np_service_name, strnlen(np_service_name, 256));
    if (filter_param) {
        const auto* params = static_cast<const NpWebApi2PushEventFilterParameter*>(filter_param);
        for (std::size_t index = 0; index < std::min(filter_param_num, MaxFilterParameters); ++index)
            filter.dataTypes.emplace_back(params[index].dataType.value, strnlen(params[index].dataType.value, sizeof(params[index].dataType.value)));
    }
    call.Args([&](Online::Fields& in) {
        std::string types;
        for (const auto& type : filter.dataTypes) types += (types.empty() ? "" : ",") + type;
        in.Int("lib_ctx_id", static_cast<std::int64_t>(lib_ctx_id)).Int("handle_id", static_cast<std::int64_t>(handle_id)).Str("np_service_name", np_service_name).Uint("np_service_label", static_cast<std::uint64_t>(np_service_label)).Ptr("filter_param", filter_param).Uint("filter_param_num", static_cast<std::uint64_t>(filter_param_num)).Text("data_types", types);
    });
    (void)handle_id;
    (void)np_service_label;
    const int filterId = g_nextHandle.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard lock(g_pushMutex);
        g_pushFilters[filterId] = std::move(filter);
    }
    return call.Return(filterId);
}

int APS5_VABI sceNpWebApi2PushEventCreateHandle(int libraryContextId) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("libraryContextId", static_cast<std::int64_t>(libraryContextId)); });
    std::lock_guard lock(g_stateMutex);
    if (!FindLibraryContextLocked(libraryContextId)) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_CONTEXT);
    const int handleId = g_nextHandle.fetch_add(1, std::memory_order_relaxed);
    pushHandles.emplace_back(handleId, PushHandle{libraryContextId});
    return call.Return(handleId);
}

int APS5_VABI sceNpWebApi2PushEventAbortHandle(int libraryContextId, int handleId) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("libraryContextId", static_cast<std::int64_t>(libraryContextId)).Int("handleId", static_cast<std::int64_t>(handleId)); });
    std::lock_guard lock(g_stateMutex);
    if (!FindLibraryContextLocked(libraryContextId)) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_CONTEXT);
    PushHandle* handle = FindById(pushHandles, handleId);
    if (!handle || handle->libraryContextId != libraryContextId) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_HANDLE);
    handle->aborted = true;
    return call.Return(0);
}

int APS5_VABI sceNpWebApi2PushEventDeleteHandle(int libraryContextId, int handleId) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("libraryContextId", static_cast<std::int64_t>(libraryContextId)).Int("handleId", static_cast<std::int64_t>(handleId)); });
    std::lock_guard lock(g_stateMutex);
    if (!FindLibraryContextLocked(libraryContextId)) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_CONTEXT);
    PushHandle* handle = FindById(pushHandles, handleId);
    if (!handle || handle->libraryContextId != libraryContextId) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_HANDLE);
    EraseById(pushHandles, handleId);
    return call.Return(0);
}

int APS5_VABI sceNpWebApi2PushEventDeletePushContext(int user_context_id, const NpWebApi2PushContextId* push_context_id) {
    Online::Call call("libSceNpWebApi2", __func__);
    const std::string id = push_context_id ? std::string(push_context_id->value, strnlen(push_context_id->value, sizeof(push_context_id->value))) : std::string();
    call.Args([&](Online::Fields& in) { in.Int("user_context_id", static_cast<std::int64_t>(user_context_id)).Text("push_context_id", id); });
    if (!push_context_id) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    std::lock_guard lock(g_pushMutex);
    const auto found = g_pushContexts.find(id);
    if (found != g_pushContexts.end() && found->second.userContextId == user_context_id) g_pushContexts.erase(found);
    return call.Return(0);
}

int APS5_VABI sceNpWebApi2PushEventRegisterCallback(int user_context_id, int filter_id, void* callback, void* user_arg) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("user_context_id", static_cast<std::int64_t>(user_context_id)).Int("filter_id", static_cast<std::int64_t>(filter_id)).Ptr("callback", callback).Ptr("user_arg", user_arg); });
    if (!callback) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    const int callbackId = g_nextHandle.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard lock(g_pushMutex);
        g_pushCallbacks[callbackId] = PushCallback{user_context_id, filter_id, callback, user_arg, false};
    }
    ListenForPushEvents();
    return call.Return(callbackId);
}

int APS5_VABI sceNpWebApi2ReadData(int64_t request_id, void* data, size_t size) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("request_id", static_cast<std::int64_t>(request_id)).Ptr("data", data).Uint("size", static_cast<std::uint64_t>(size)); });
    std::lock_guard lock(g_bridgedMutex);
    const auto found = g_bridgedRequests.find(request_id);
    if (found == g_bridgedRequests.end() || !found->second.reply) return call.Return(SCE_NP_WEBAPI2_ERROR_UNAVAILABLE);
    if (!data && size != 0) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    auto& request = found->second;
    const auto& body = request.reply->body;
    const auto count = std::min(size, body.size() - request.readOffset);
    if (count != 0) std::memcpy(data, body.data() + request.readOffset, count);
    request.readOffset += count;
    return call.Return(static_cast<int>(count), [&](Online::Fields& out) { out.Data("data", data, count); });
}

int APS5_VABI sceNpWebApi2SendRequest(int64_t request_id, const void* data, size_t data_size, NpWebApi2ResponseInformationOption* response_info_option) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("request_id", static_cast<std::int64_t>(request_id)).Data("data", data, data_size, 64u * 1024u).Uint("data_size", static_cast<std::uint64_t>(data_size)).Ptr("response_info_option", response_info_option); });
    if (!Online::Enabled() || (!data && data_size != 0) || data_size > MaxBridgedBody) return call.Return(SCE_NP_WEBAPI2_ERROR_UNAVAILABLE);
    Online::Wire::WebRequest request;
    {
        std::lock_guard lock(g_bridgedMutex);
        const auto found = g_bridgedRequests.find(request_id);
        if (found == g_bridgedRequests.end()) return call.Return(SCE_NP_WEBAPI2_ERROR_UNAVAILABLE);
        const auto user = g_bridgedUsers.find(found->second.userContextId);
        request.userId = user == g_bridgedUsers.end() ? -1 : user->second;
        request.apiGroup = found->second.apiGroup;
        request.path = found->second.path;
        request.method = found->second.method;
        request.headers = found->second.headers;
    }
    if (data_size != 0) request.body.assign(static_cast<const std::uint8_t*>(data), static_cast<const std::uint8_t*>(data) + data_size);
    Online::Wire::WebReply reply;
    if (!OnlineWeb_nid_no_patch(request, BridgedTimeoutMilliseconds, reply)) return call.Return(SCE_NP_WEBAPI2_ERROR_UNAVAILABLE);
    const auto status = reply.status;
    const auto size = reply.body.size();
    // An HTTP error is still a sent request: the game sees the status, and the error object it
    // asked for gets the error body as text (as much as fits, terminated). The body stays readable.
    if (response_info_option && status >= 400 && response_info_option->error_object && response_info_option->error_object_size != 0) {
        const auto copied = std::min(size, response_info_option->error_object_size - 1);
        if (copied != 0) std::memcpy(response_info_option->error_object, reply.body.data(), copied);
        response_info_option->error_object[copied] = '\0';
    }
    {
        std::lock_guard lock(g_bridgedMutex);
        const auto found = g_bridgedRequests.find(request_id);
        if (found == g_bridgedRequests.end()) return call.Return(SCE_NP_WEBAPI2_ERROR_UNAVAILABLE);
        found->second.reply = std::move(reply);
        found->second.readOffset = 0;
    }
    if (response_info_option) {
        response_info_option->http_status = status;
        response_info_option->response_data_size = size;
    }
    return call.Return(0, [&](Online::Fields& out) { out.Uint("http_status", status).Uint("response_data_size", size); });
}

int APS5_VABI sceNpWebApi2Terminate(int lib_ctx_id) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("lib_ctx_id", static_cast<std::int64_t>(lib_ctx_id)); });
    std::lock_guard lock(g_stateMutex);
    if (!EraseById(g_libraryContexts, lib_ctx_id)) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_CONTEXT);
    std::erase_if(pushHandles, [lib_ctx_id](const auto& item) { return item.second.libraryContextId == lib_ctx_id; });
    {
        std::lock_guard pushLock(g_pushMutex);
        std::erase_if(g_pushFilters, [lib_ctx_id](const auto& item) { return item.second.libraryContextId == lib_ctx_id; });
    }
    return call.Return(0);
}

int APS5_VABI sceNpWebApi2PushEventCreatePushContext(std::int32_t userContextId, NpWebApi2PushContextId* pushContextId) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("userContextId", static_cast<std::int64_t>(userContextId)).Ptr("pushContextId", pushContextId); });
    if (!pushContextId) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    // Offline there is nobody to push anything, as before the bridge.
    if (!Online::Enabled()) return call.Return(SCE_NP_WEBAPI2_ERROR_UNAVAILABLE);
    const auto id = NewPushContextId();
    NpWebApi2PushContextId localPushContextId{};
    CopyText(localPushContextId.value, sizeof(localPushContextId.value), id);
    const int savedErrno = errno;
    const bool copied = GuestCopyOut_nid_no_patch(pushContextId, &localPushContextId, sizeof(localPushContextId));
    errno = savedErrno;
    if (!copied) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    {
        std::lock_guard lock(g_pushMutex);
        g_pushContexts[id] = PushContext{userContextId, false};
    }
    ListenForPushEvents();
    return call.Return(0, [&](Online::Fields& out) { out.Text("pushContextId", id); });
}

int APS5_VABI sceNpWebApi2PushEventDeleteFilter(std::int32_t libraryContextId, std::int32_t filterId) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("libraryContextId", static_cast<std::int64_t>(libraryContextId)).Int("filterId", static_cast<std::int64_t>(filterId)); });
    std::lock_guard lock(g_pushMutex);
    g_pushFilters.erase(filterId);
    return call.Return(0);
}

int APS5_VABI sceNpWebApi2PushEventSetHandleTimeout(int libraryContextId, int handleId, std::uint32_t timeout) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("libraryContextId", static_cast<std::int64_t>(libraryContextId)).Int("handleId", static_cast<std::int64_t>(handleId)).Uint("timeout", static_cast<std::uint64_t>(timeout)); });
    std::lock_guard lock(g_stateMutex);
    if (!FindLibraryContextLocked(libraryContextId)) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_CONTEXT);
    PushHandle* handle = FindById(pushHandles, handleId);
    if (!handle || handle->libraryContextId != libraryContextId) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_HANDLE);
    handle->timeout = timeout;
    return call.Return(0);
}

int APS5_VABI sceNpWebApi2PushEventRegisterPushContextCallback(std::int32_t userContextId, std::int32_t filterId, void* callback, void* userArg) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("userContextId", static_cast<std::int64_t>(userContextId)).Int("filterId", static_cast<std::int64_t>(filterId)).Ptr("callback", callback).Ptr("userArg", userArg); });
    if (!callback) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    const int callbackId = g_nextHandle.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard lock(g_pushMutex);
        g_pushCallbacks[callbackId] = PushCallback{userContextId, filterId, callback, userArg, true};
    }
    ListenForPushEvents();
    return call.Return(callbackId);
}

int APS5_VABI sceNpWebApi2PushEventStartPushContextCallback(std::int32_t userContextId, const NpWebApi2PushContextId* pushContextId) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("userContextId", static_cast<std::int64_t>(userContextId)); });
    if (!pushContextId) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    NpWebApi2PushContextId localPushContextId{};
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(&localPushContextId, pushContextId, sizeof(localPushContextId));
    errno = savedErrno;
    if (!copied) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    const std::string id(localPushContextId.value, strnlen(localPushContextId.value, sizeof(localPushContextId.value)));
    call.Args([&](Online::Fields& in) { in.Text("pushContextId", id); });
    std::lock_guard lock(g_pushMutex);
    const auto found = g_pushContexts.find(id);
    if (found != g_pushContexts.end() && found->second.userContextId == userContextId) found->second.started = true;
    return call.Return(0);
}

int APS5_VABI sceNpWebApi2PushEventUnregisterCallback(std::int32_t userContextId, std::int32_t callbackId) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("userContextId", static_cast<std::int64_t>(userContextId)).Int("callbackId", static_cast<std::int64_t>(callbackId)); });
    std::lock_guard lock(g_pushMutex);
    g_pushCallbacks.erase(callbackId);
    return call.Return(0);
}

int APS5_VABI sceNpWebApi2PushEventUnregisterPushContextCallback(std::int32_t userContextId, std::int32_t callbackId) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("userContextId", static_cast<std::int64_t>(userContextId)).Int("callbackId", static_cast<std::int64_t>(callbackId)); });
    std::lock_guard lock(g_pushMutex);
    g_pushCallbacks.erase(callbackId);
    return call.Return(0);
}

int APS5_VABI sceNpWebApi2SetRequestTimeout(int64_t request_id, uint32_t timeout) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("request_id", static_cast<std::int64_t>(request_id)).Uint("timeout", static_cast<std::uint64_t>(timeout)); });
    std::lock_guard lock(g_stateMutex);
    RequestState* request = nullptr;
    const int lookupError = FindRequestLocked(request_id, request);
    if (lookupError != 0) return call.Return(lookupError);
    request->timeout = timeout;
    return call.Return(0);
}

int APS5_VABI sceNpWebApi2AddMultipartPart(int64_t request_id, const void* part_parameter, int32_t* part_index) {
    if (!part_parameter) return SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT;
    std::uint64_t parameter[3]{};
    const int savedErrno = errno;
    const bool copied = GuestCopyIn_nid_no_patch(parameter, part_parameter, sizeof(parameter));
    errno = savedErrno;
    if (!copied) return SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(g_stateMutex);
    RequestState* request = nullptr;
    const int lookupError = FindRequestLocked(request_id, request);
    if (lookupError != 0) return lookupError;
    if (!request->isMultipart) return SCE_NP_WEBAPI2_ERROR_NOT_MULTIPART_REQUEST;
    if (parameter[1] != 0 && parameter[0] == 0) NotImplemented_nid_no_patch(__func__);
    request->parts.push_back(static_cast<std::size_t>(parameter[2]));
    if (part_index != nullptr) {
        const std::int32_t index = static_cast<std::int32_t>(request->parts.size());
        const int outputErrno = errno;
        const bool written = GuestCopyOut_nid_no_patch(part_index, &index, sizeof(index));
        errno = outputErrno;
        if (!written) {
            request->parts.pop_back();
            return SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT;
        }
    }
    return 0;
}

int APS5_VABI sceNpWebApi2CreateMultipartRequest(int user_ctx_id, const char* api_group, const char* path, const char* method, int64_t* request_id) {
    if (!api_group || !path || !method) return SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT;
    return RegisterRequestForUser(user_ctx_id, true, request_id);
}

int APS5_VABI sceNpWebApi2InitializeForPresence(int lib_http_ctx_id, uint64_t pool_size) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Int("lib_http_ctx_id", static_cast<std::int64_t>(lib_http_ctx_id)).Uint("pool_size", static_cast<std::uint64_t>(pool_size)); });
    (void)lib_http_ctx_id;
    return call.Return(CreateLibraryContext(pool_size));
}

int APS5_VABI sceNpWebApi2IntCreateRequest() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpWebApi2IntInitialize(const NpWebApi2IntInitializeArgs* args) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Ptr("args", args); });
    NpWebApi2IntInitializeArgs local{};
    const int savedErrno = errno;
    const bool copied = args != nullptr && GuestCopyIn_nid_no_patch(&local, args, sizeof(local));
    errno = savedErrno;
    if (!copied || local.struct_size != sizeof(NpWebApi2IntInitializeArgs)) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    return call.Return(CreateLibraryContext(local.pool_size));
}

int APS5_VABI sceNpWebApi2IntInitialize2(const NpWebApi2IntInitialize2Args* args) {
    Online::Call call("libSceNpWebApi2", __func__);
    call.Args([&](Online::Fields& in) { in.Ptr("args", args); });
    NpWebApi2IntInitialize2Args local{};
    const int savedErrno = errno;
    const bool copied = args != nullptr && GuestCopyIn_nid_no_patch(&local, args, sizeof(local));
    errno = savedErrno;
    if (!copied || local.struct_size != sizeof(NpWebApi2IntInitialize2Args)) return call.Return(SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT);
    return call.Return(CreateLibraryContext(local.pool_size));
}

int APS5_VABI sceNpWebApi2IntPushEventCreateCtxIndFilter() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpWebApi2IntPushEventCreateDestPs4CtxIndFilter() {
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI sceNpWebApi2SendMultipartRequest(int64_t request_id, int part_index, void* data, uint64_t data_size, void* resp_info_option) {
    (void)request_id;
    (void)resp_info_option;
    if (part_index <= 0 || !data || data_size == 0) return SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT;
    return SCE_NP_WEBAPI2_ERROR_UNAVAILABLE;
}

int APS5_VABI sceNpWebApi2SetMultipartContentType(int64_t request_id, const char* type_name, const char* boundary) {
    if (!type_name) return SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT;
    std::string contentType;
    std::string boundaryCopy;
    if (CopyGuestStringPreservingErrno(type_name, 64, contentType) != 0) return SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT;
    if (boundary != nullptr && CopyGuestStringPreservingErrno(boundary, 64, boundaryCopy) != 0) return SCE_NP_WEBAPI2_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(g_stateMutex);
    RequestState* request = nullptr;
    const int lookupError = FindRequestLocked(request_id, request);
    if (lookupError != 0) return lookupError;
    if (!request->isMultipart) return SCE_NP_WEBAPI2_ERROR_NOT_MULTIPART_REQUEST;
    request->contentType = std::move(contentType);
    request->boundary = std::move(boundaryCopy);
    return 0;
}

}

extern "C" {

int APS5_VABI libSceNpWebApi2Unknown_4N85o28Ifbk_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("4N85o28Ifbk", libSceNpWebApi2Unknown_4N85o28Ifbk_nid_no_patch);

int APS5_VABI libSceNpWebApi2Unknown_A9IoYzANK3M_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("A9IoYzANK3M", libSceNpWebApi2Unknown_A9IoYzANK3M_nid_no_patch);

int APS5_VABI libSceNpWebApi2Unknown_lylvdXiq1UE_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("lylvdXiq1UE", libSceNpWebApi2Unknown_lylvdXiq1UE_nid_no_patch);

int APS5_VABI libSceNpWebApi2Unknown_qaMcX2_plus_6ZiA_nid_no_patch() {
    NotImplemented_nid_no_patch(__func__);
}
APS5_EXPORT("qaMcX2+6ZiA", libSceNpWebApi2Unknown_qaMcX2_plus_6ZiA_nid_no_patch);

}
