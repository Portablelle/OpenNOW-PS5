// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdio>
#include "gfn.hpp"
#include "language.hpp"
#include "provider.hpp"
#include "region.hpp"
#include "subscription.hpp"
#include "stream/stream_settings.hpp"
struct cJSON;
namespace opennow {
using TrustEndpoint=bool(*)(void*,const char*);
// True when the host name has an address. Null assumes it does.
using ResolveHost=bool(*)(void*,const char*);
struct Game { char id[96]{}, title[160]{}, store[48]{}, art[160]{}, hero[160]{}; bool owned=false,supportsPersistence=false;
    // Catalog variant features (diagnostics, classic HDR log): how many, and the first key naming
    // HDR with its value (1 on, 0 off, -1 no such key). Not part of the forwarder entry.
    unsigned char catalogFeatures=0; signed char catalogHdr=-1; char catalogHdrKey[40]{}; };
// Shown when CloudMatch refuses a create with USER_STORAGE_NOT_AVAILABLE (statusCode 89), on either engine.
inline constexpr const char* storageUnavailable="NVIDIA cloud storage is temporarily unavailable (code 89)";
// The same for STREAMING_NOT_ALLOWED_IN_LIMITED_MODE (statusCode 81).
inline constexpr const char* limitedMode="GeForce NOW is in limited mode: NVIDIA refused streaming (code 81)";
// The plain message for a refused create, or null when CloudMatch's own error is shown.
constexpr const char* plainRefusal(int statusCode) noexcept {return statusCode==89?storageUnavailable:statusCode==81?limitedMode:nullptr;}
enum class CloudState { idle, loading, catalog, starting, queued, ready, failed };
enum class LibrarySyncStage { idle, checking, syncing, refreshing, done, partial, failed, cooldown };
struct LibrarySyncView {
    LibrarySyncStage stage=LibrarySyncStage::idle;
    unsigned total=0, completed=0, failed=0;
    unsigned revision=0;
    bool active=false;
    char message[160]{};
};
enum class CatalogSource { browse, library };
enum class RecoveryResult { none, pending, conflict, failed };
constexpr unsigned catalogPageSize=24;
constexpr unsigned catalogMaxPages=128;
constexpr unsigned emptyPageSkips=12;
enum class SignalingSource { none, explicitUrl, streamConnection, alternateConnection, sessionControl };
struct CloudView {
    CloudState state=CloudState::idle;
    Game games[60]{};
    unsigned count=0, selected=0;
    unsigned revision=0;
    unsigned page=0;
    int queuePosition=-1;
    int setupStep=-1;
    bool hasNext=false;
    bool launchError=false;
    bool sessionConflict=false;
    // NVIDIA refused the launch because the account is not entitled to this store version
    // (requestStatus 18, ENTITLEMENT_FAILURE_STATUS): not owned there, or the store account is not linked.
    bool notEntitled=false;
    // True only when ending the session was attempted and failed; a retained session that cannot continue leaves it false.
    bool stopFailed=false;
    // Set by the worker while it resumes a session left running when OpenNOW was closed (session.bin):
    // the launch screen then says it is resuming instead of starting.
    bool resuming=false;
    // GeForce NOW free tier: the queue only advances while the ads it lists are watched.
    // adsRequired: the session asks for ads now; queuePaused: the queue waits for an ad to resume.
    bool adsRequired=false;
    bool queuePaused=false;
    Game current{};
    char message[192]{};
    char refusalError[192]{}; // CloudMatch's own error behind a plainRefusal message
    // What a problem report carries: the message shown, or the error that a plainRefusal message stands for.
    const char* reportMessage() const noexcept {return std::strcmp(message,storageUnavailable)&&std::strcmp(message,limitedMode)?message:refusalError;}
};
struct Session {
    char id[128]{}, signaling[1024]{}, mediaIp[128]{};
    int mediaPort=0;
    SignalingSource signalingSource=SignalingSource::none;
    StreamSettings settings{};
    unsigned audioChannels=2;
    bool recovered=false;
    // Set when resuming a seat this console already streamed: signaling then registers with reconnect=1.
    bool signalingReconnect=false;
    // A classic (native NVST) seat: recovered from a classic session.bin record and resumed with
    // the native identity. The classic engine streams it; Cloud never polls it for WebRTC.
    bool classic=false;
};
static_assert(std::is_trivially_copyable_v<Session> && std::is_standard_layout_v<Session>);
// The first ad of the queued session (sessionAds[0]). urls are the HTTPS files the player may
// try, best first (MP4, unknown formats, HLS, WebM, VAST): the player tries them in order and
// keeps the first one it can really play. None: urls[0] is empty and the player
// reports the ad as failed. offered sums up what NVIDIA listed, for the media log.
struct QueueAd {
    static constexpr unsigned maxUrls=4;
    char id[128]{};
    char urls[maxUrls][2048]{};
    unsigned urlCount=0;
    unsigned lengthMs=0;
    char offered[256]{};
};
// Reads a MES v4/subscriptions answer. False (not 200, not JSON) keeps out as it was.
bool parseSubscription(const Response&,Subscription&) noexcept;
// adAction codes of the CloudMatch ad update (PUT v2/session, action 6).
enum class AdAction { start=1, pause=2, resume=3, finish=4, cancel=5 };
class Cloud {
public:
    Cloud(Request r,void* c,TrustEndpoint trust=nullptr,ResolveHost resolve=nullptr):request_(r),context_(c),trust_(trust),resolve_(resolve){}
    void load(const char* jwt,const char* device,const char* search="",bool next=false) noexcept;
    void loadPage(CatalogSource source,unsigned page,const char* jwt,const char* device,int direction=1) noexcept;
    void select(int delta) noexcept;
    void focus(unsigned index) noexcept;
    void launch(const char* jwt,const char* device,std::uint64_t now,const StreamSettings& settings={},unsigned audioChannels=2) noexcept;
    void launchEntry(CatalogSource source,unsigned index,const char* jwt,const char* device,std::uint64_t now,const StreamSettings& settings,unsigned audioChannels=2) noexcept;
    void launchId(const char* appId,const char* store,const char* jwt,const char* device,std::uint64_t now,const StreamSettings& settings,unsigned audioChannels=2) noexcept;
    void dismissLaunchError() noexcept;
    RecoveryResult recover(const char* jwt,const char* device,std::uint64_t now,const StreamSettings& settings,unsigned audioChannels=2,const Session* retained=nullptr,bool allowRetainedResume=true,const Game* requested=nullptr) noexcept;
    void tick(const char* jwt,const char* device,std::uint64_t now) noexcept;
    bool stop(const char* jwt,const char* device) noexcept;
    // The queued session's current ad, or an empty id when none is listed.
    const QueueAd& queueAd() const noexcept {return ad_;}
    // Reports an ad event for the current session. A refused report leaves the launch as it was
    // (the next poll decides); an accepted one applies the session it returns.
    bool reportAd(const char* adId,AdAction action,unsigned watchedMs,const char* cancelReason,const char* jwt,const char* device) noexcept;
    // Resolves (and trusts) the region origin a launch would allocate on (the classic launch). False
    // leaves view() (the catalog) as it was and puts the reason in allocationError(): the WebRTC
    // launch that may follow resolves again and reports a dismissible launch error itself.
    bool allocationOrigin(const char* jwt,const char* device,char* out,std::size_t capacity) noexcept;
    const char* allocationError() const noexcept {return allocationError_;}
    void reset() noexcept;
    void setProvider(const char* idpId) noexcept;
    const char* providerId() const noexcept {return *providerId_?providerId_:defaultProviderId;}
    bool fetchProviders(ProviderView& out) noexcept;
    bool fetchGameLanguages(GameLanguageView& out) noexcept;
    void setGameLanguage(const char* lang) noexcept {::opennow::setGameLanguage(gameLanguage_,lang);}
    const char* gameLanguage() const noexcept {return effectiveGameLanguage(gameLanguage_);}
    bool selectRegion(const char* name) noexcept;
    bool refreshRegions(const char* jwt,const char* device) noexcept;
    // Times one HTTPS request to each discovered region (bounded to about 12 s in total). Returns the number measured.
    unsigned measureRegions(const char* jwt,const char* device) noexcept;
    const NetworkView& network() const noexcept {return network_;}
    const CloudView& view() const {return view_;}
    const CloudView& library() const {return library_;}
    const Session& session() const {return session_;}
    // Origin that polls, resumes and deletes the current session (the classic engine's control base).
    const char* controlBase() const noexcept {return *controlBase_?controlBase_:base_;}
    // The classic engine is done with the recovered classic seat. Released: forget it and go back
    // to the catalog. Still held (DELETE failed): keep it, fail with message; Stop ends it and
    // retrying the launch checks it again (recovery).
    void classicEnded(bool released,const char* message=nullptr) noexcept;
    bool recoveryRequired() const {return recoveryBlocked_;}
    // After recover() returned conflict, for media.log: the requested app ID, how many sessions are
    // active and their app IDs. Never a session ID or an address.
    const char* conflictInfo() const noexcept {return conflictInfo_;}
    // The GeForce NOW keyboardLayout id the next session asks for (en-US_qwerty, fr-FR...).
    void setKeyboardLayout(const char* layout) noexcept {std::snprintf(keyboardLayout_,sizeof(keyboardLayout_),"%s",layout&&*layout?layout:"en-US_qwerty");}
    const char* keyboardLayout() const noexcept {return keyboardLayout_;}
    // Reads the account's membership from MES. False keeps out as it was.
    bool fetchSubscription(const char* jwt,const char* device,const char* userId,Subscription& out) noexcept;
    const LibrarySyncView& librarySync() const noexcept {return librarySyncView_;}
    void syncLibrary(const char* jwt,const char* device,std::uint64_t now,unsigned page=0) noexcept;
    void tickLibrarySync(const char* jwt,const char* device,std::uint64_t now) noexcept;
    void cancelLibrarySync() noexcept;
private:
    void fail(const char*) noexcept;
    void failLaunch(const char*) noexcept;
    void finishLibrarySync(LibrarySyncStage,const char*,unsigned page,const char* jwt,const char* device) noexcept;
    bool connect(const char* jwt,const char* device,CloudView& target,bool refresh=false) noexcept;
    bool allocationEndpoint(const char* jwt,const char* device,CloudView& target) noexcept;
    bool fetchPage(CatalogSource source,unsigned page,const char* jwt,const char* device) noexcept;
    void start(const Game& game,const char* jwt,const char* device,std::uint64_t now,const StreamSettings& settings,unsigned audioChannels) noexcept;
    bool parseSession(const Response&) noexcept;
    struct RemoteSeat {char id[128]{},appId[96]{},base[512]{},control[512]{};};
    void remoteSeat(const cJSON*,const char*) noexcept;
    void clearSession() noexcept;
    bool controlEndpoint(const cJSON*,char*,std::size_t) noexcept;
    void parseAds(const cJSON*) noexcept;
    Request request_;void* context_;
    QueueAd ad_{};
    TrustEndpoint trust_;
    ResolveHost resolve_;
    CloudView view_{},library_{};Session session_{};
    NetworkView network_{};
    StreamSettings allocationSettings_{};
    char base_[512]{},vpc_[128]{},search_[128]{};
    char providerId_[providerIdSize]{};
    char allocationBase_[512]{},regionOrigins_[maxRegions][272]{};
    char controlBase_[512]{};
    char allocationError_[192]{};
    char keyboardLayout_[32]="en-US_qwerty";
    char gameLanguage_[gameLanguageSize]{};
    RemoteSeat remote_{};
    char remoteIds_[32][128]{};
    int remoteApps_[32]{}; // app ID of each remoteIds_ entry, 0 when missing
    char conflictInfo_[128]{};
    unsigned remoteCount_=0,pollFailures_=0,resumePolls_=0,unusableReadyPolls_=0;
    unsigned audioCapacity_=2;
    bool recoveryBlocked_=false,resumePending_=false;
    std::uint64_t conflictUntil_=0,resumeDeadline_=0,currentNow_=0;
    char browseCursors_[catalogMaxPages][128]{},libraryCursors_[catalogMaxPages][128]{};
    std::uint64_t nextPoll_=0;
    static constexpr unsigned maxSyncStores=8;
    enum class StoreSyncState { pending, done, failed };
    struct SyncStore {
        char apiName[16]{};
        char label[24]{};
        char baselineDate[48]{};
        char baselineState[32]{};
        StoreSyncState state=StoreSyncState::pending;
    };
    LibrarySyncView librarySyncView_{};
    SyncStore syncStores_[maxSyncStores]{};
    unsigned syncStoreCount_=0;
    unsigned syncPosted_=0; // stores whose sync request was sent
    std::uint64_t syncStarted_=0,syncNextPoll_=0,syncCooldownUntil_=0,syncBannerUntil_=0;
};
bool trustedCloudUrl(const char*) noexcept;
bool parseProviders(const Response&,ProviderView&) noexcept;
bool parseGameLanguages(const Response&,GameLanguageView&) noexcept;
bool parseCatalog(const Response&,CloudView&,char*,std::size_t,bool ownedOnly=false) noexcept;
bool ownedLibraryStatus(const char* status) noexcept;
bool artworkUrl(const char* url) noexcept;
}
