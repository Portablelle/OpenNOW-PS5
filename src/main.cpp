// SPDX-License-Identifier: GPL-3.0-or-later
#include "demo_renderer.hpp"
#include "gfn.hpp"
#include "app_storage.h"
#include "store_choices.hpp"
#include "settings_file.hpp"
#include "session_file.hpp"
#include "ui/stream_store.hpp"
#include "http.hpp"
#include "random.hpp"
#include "cloud.hpp"
#include "forwarder/launch_args.hpp"
#ifndef OPENNOW_HOST_PREVIEW
#include "forwarder/forwarder.hpp"
#endif
#include "catalog_search.hpp"
#include "input/input_queue.hpp"
#include "input/stream_keyboard.hpp"
#include "input/touch_mouse.hpp"
#include "input/launcher_mouse.hpp"
#include "input/rumble_output.hpp"
#include "input/rumble_stats.hpp"
#include "input/physical_input.hpp"
#ifndef OPENNOW_HOST_PREVIEW
#include "input/physical_devices.hpp"
#endif
#include "ui/tv_ui.hpp"
#include "report.hpp"
#include "version.hpp"
#include "ui/artwork.hpp"
#include "stream/native/gpu_presenter.hpp"
#ifndef OPENNOW_HOST_PREVIEW
#include "stream/stream.hpp"
#include "stream/speaker_test.hpp"
#include "ad/ad_player.hpp"
#include "classic_probe.hpp"
#include "classic_play.hpp"
#include "stream/WebSocketClient.hpp"
#include <memory>
#include <arpa/inet.h>
#include <cerrno>
#include <netinet/in.h>
#include <map>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#endif
#include "vendor/qrcodegen.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <pthread.h>
#include <string_view>
extern "C" {
#include "platform/ps5-pad.h"
int sceUserServiceGetInitialUser(int*);
int sceNetInit();
int sceKernelUsleep(unsigned);
unsigned long long sceKernelGetProcessTime();
int sceSystemServiceLoadExec(const char*,const char**);
int sceSystemServiceParamGetInt(int,int*);
void opennow_media_note(const char*);
void opennow_classic_note(const char*);
void opennow_media_mirror_classic(int);
void opennow_classic_log_begin();
#ifndef OPENNOW_HOST_PREVIEW
int ps5_socket_close(int);
int ps5_socket_poll(struct pollfd*,nfds_t,int);
#endif
int scePthreadJoin(void*,void**);
int scePadClose(int);
int scePthreadCreate(void**,const void*,void* (*)(void*),void*,const char*);
int scePthreadAttrInit(void**);
int scePthreadAttrSetstacksize(void**,std::size_t);
int scePthreadAttrDestroy(void**);
}
#ifdef OPENNOW_HOST_PREVIEW
bool previewPad=false;
unsigned previewButtons=0;
unsigned long long previewTimeUs=1000000;
#endif
namespace {
using opennow::State;
using opennow::CloudState;
using opennow::CatalogSource;
using opennow::StreamProfile;
using opennow::ui::Section;
using opennow::ui::Screen;
using opennow::ui::SettingsPane;
using ps5::demo::Canvas;
opennow::View published;
opennow::CloudView publishedCloud;
opennow::CloudView publishedLibrary;
opennow::LibrarySyncView publishedLibrarySync;
PS5_PadData publishedPad{};
#ifdef OPENNOW_HOST_PREVIEW
bool previewQueueAd=false;
#endif
#ifndef OPENNOW_HOST_PREVIEW
opennow::Media media;
opennow::audio::SpeakerTest speakerTest; // Settings > Display & audio > Speaker test
// GeForce NOW free tier: the ad that plays while the session waits in line.
opennow::ad::Player queueAd;
bool drawQueueAd(ps5::demo::Canvas& c,int x,int y,float radius,void*) noexcept {return queueAd.draw(c,x,y,radius);}
#endif
bool publishedStream=false;
bool publishedInputReady=false;
bool publishedSession=false;
opennow::ProviderEntry publishedSessionProvider; // viewMutex: the provider the retained session belongs to, empty without one
bool publishedStreamFailure=false,publishedStartFailure=false; // start: the failure came before any stream ran
opennow::RumbleNotice publishedRumble{};
// Vibration mode set when the pad opens (render thread only), logged at each stream start.
// Measured live on a DualSense: 2 and 3 vibrate, 1 silences the motors although it returns 0,
// 0 returns 0x80920001, and a pad never set (main) stays silent too. 3 first, then 2.
int padVibrationMode=-1,padVibrationModeResult=-1,padVibrationFirstResult=-1;
// Settings > Controller > Test vibration (render thread only): a full-strength pulse until
// vibrationTestUntil; vibrationTestStatus is non-empty when the pad refused it.
std::uint64_t vibrationTestUntil=0;
char vibrationTestStatus[96]="";
PS5_PadVibration padMotors{}; // last motors the pad accepted (render thread only)
opennow::RumbleStats rumbleStats; // viewMutex
std::uint64_t publishedStreamGeneration=0;
opennow::StreamSettings publishedDefaults{};
opennow::StreamSettings publishedLaunch{};
bool artworkWanted=true;
bool closeConfirmWanted=true; // viewMutex: Circle asks before closing (settings.bin)
opennow::ui::SettingsInfo publishedSettings;
opennow::ui::AudioInfo publishedAudio;
opennow::NetworkView publishedNetwork;
opennow::ProviderView publishedProviders=opennow::defaultProviderView();
opennow::GameLanguageView publishedLanguages;
unsigned selectedProviderIndex=0;
opennow::Subscription publishedSubscription; // viewMutex: the signed-in account's plan (MES)
// Channels the AudioOut port accepted at startup (8 when the eight-channel port opens, else 2).
unsigned audioCapacity=2;
// One-line stream statistics for the launcher overlay (classic: per second; WebRTC: status).
char publishedStats[192]{};
char publishedLevels[160]{}; // classic surround test: per-channel level line under the statistics
pthread_mutex_t viewMutex=PTHREAD_MUTEX_INITIALIZER;
std::atomic_int command{0};
opennow::Http* activeHttp=nullptr; // Set before UI loop; lifetime is the process.
opennow::art::Cache* artCache=nullptr;
int storageError=0;
int pad=-1;
unsigned lastButtons=0;
opennow::CatalogSearch searchInput;
opennow::InputQueue inputQueue;
opennow::StreamKeyboard keyboard;
opennow::TouchMouse touchMouse;
opennow::LauncherMouse launcher;
unsigned sentMouse=0;
// The GeForce NOW keyboard layout, from the console's system language.
const char* keyboardLayout="en-US_qwerty";
opennow::physical::KeyboardForwarder physicalKeys;
opennow::physical::ButtonStates physicalButtons;
#ifndef OPENNOW_HOST_PREVIEW
opennow::physical::Devices physicalDevices;
#endif
unsigned suppressed=0;
bool backHeld=false;
// Touchpad click sends Select (Back/View) instead of a mouse click. Taken from the saved defaults when a
// stream starts; Options + L3 flips it until the stream ends. touchBack: the click being sent as Select.
bool touchpadSelect=true,touchBack=false,touchpadStreaming=false;
unsigned long long touchpadNoticeUntil=0;
constexpr unsigned long long touchpadNoticeUs=2500000;
bool padConnected=false;
char pendingSearch[128]{};
char shownSearch[128]{};
struct Request { int index=-1; int source=-1; int direction=1; bool hasSettings=false; opennow::StreamSettings settings{}; char region[opennow::regionNameSize]{}; unsigned regionRequest=0; char providerId[opennow::providerIdSize]{}; char providerName[opennow::providerNameSize]{}; char gameId[sizeof(opennow::Game::id)]{}; };
Request pendingRequest;
char pendingRegion[opennow::regionNameSize]{};
bool regionPending=false;
unsigned regionSequence=0;
unsigned supersededRegion=0; // Protected by viewMutex, like the command payload.
struct Browser { unsigned focus=0; unsigned revision=~0U; int target=0; int pending=-1; char id[96]{}; };
Browser browsers[2];
Section section=Section::library;
bool detailOpen=false;
Section detailSection=Section::library;
unsigned detailChoice=0;
SettingsPane settingsPane=SettingsPane::stream;
bool settingsContent=false;
unsigned settingsRow=0;
const char* detailAction=nullptr;
opennow::ui::HomeTile publishedTile;
opennow::Game tileGame;
std::atomic_bool tileCancel{false};
std::atomic_bool tileRunning{false};
bool confirmSignOut=false;
bool confirmClose=false; // the "Close OpenNOW?" sheet is open (render thread only)
// Store chosen on a game's detail page, by title, kept across launches in stores.bin (render thread only).
opennow::storeChoices::Choices storeChoices;
void rememberStore(const opennow::Game& game) noexcept {
    // Best effort: an unsaved choice still holds until OpenNOW closes.
    if(storeChoices.remember(game.title,game.store))(void)opennow::storeChoices::save(OPENNOW_STORE_CHOICES_PATH,storeChoices);
}
// The entry a game's poster stands for: the store last chosen for it, else the first store where it is owned.
unsigned preferredEntry(const opennow::CloudView& view,unsigned index) noexcept {
    unsigned siblings[16];
    const unsigned count=opennow::ui::storeSiblings(view,index,siblings,16);
    if(!count)return index;
    if(const char* store=storeChoices.find(view.games[index].title))
        for(unsigned i=0;i<count;++i)if(!std::strcmp(view.games[siblings[i]].store,store))return siblings[i];
    return siblings[0];
}
opennow::StreamSettings draft{};
opennow::StreamSettings proposal{};
unsigned draftRevision=0;
unsigned adjusted=0;
opennow::ui::NumberEdit numberEdit;
bool confirmClear=false;
bool confirmFixed=false;
Request lastLaunch;
bool hasLastLaunch=false;
unsigned artFrame=0;
opennow::forwarder::LaunchArgs launchArgs;
std::atomic_bool forwardLaunchMode{false};

#ifdef OPENNOW_HOST_PREVIEW
bool previewVideo=false;
struct PreviewPress {unsigned frame,buttons;};
PreviewPress previewScript[512];
unsigned previewPresses=0,previewHz=60;
void previewStep(unsigned frame) noexcept {
    previewTimeUs=1000000ULL+1000000ULL*frame/previewHz;
    previewButtons=0;
    for(unsigned i=0;i<previewPresses;++i)if(previewScript[i].frame==frame)previewButtons|=previewScript[i].buttons;
}
void parsePreviewScript(const char* script) noexcept {
    const struct {const char* name;unsigned bit;} names[]={{"left",PS5_PAD_BUTTON_LEFT},{"right",PS5_PAD_BUTTON_RIGHT},
        {"up",PS5_PAD_BUTTON_UP},{"down",PS5_PAD_BUTTON_DOWN},{"cross",PS5_PAD_BUTTON_CROSS},{"circle",PS5_PAD_BUTTON_CIRCLE},
        {"square",PS5_PAD_BUTTON_SQUARE},{"triangle",PS5_PAD_BUTTON_TRIANGLE},{"l1",PS5_PAD_BUTTON_L1},{"r1",PS5_PAD_BUTTON_R1}};
    for(const char* p=script;p&&*p&&previewPresses<std::size(previewScript);) {
        char* end=nullptr;
        const unsigned long frame=std::strtoul(p,&end,10);
        if(end==p||*end!=':')return;
        p=end+1;
        const std::size_t length=std::strcspn(p," ,");
        for(const auto& n:names)if(std::strlen(n.name)==length&&std::strncmp(n.name,p,length)==0)
            previewScript[previewPresses++]={static_cast<unsigned>(frame),n.bit};
        p+=length;
        while(*p==' '||*p==',')++p;
    }
}
void previewVideoFrame(Canvas& c) noexcept {
    for(unsigned y=0;y<1080;y+=4) {
        const unsigned t=y*255/1080;
        const auto color=static_cast<ps5::demo::Color>(0xff000000U|((0x3A+t/3)<<16)|((0x4A+t/5)<<8)|(0x55+t/6));
        c.rectangle(0,y,1920,4,color);
    }
}
#endif
void submit(int code,Request payload) noexcept {
    pthread_mutex_lock(&viewMutex);
    if(code!=20&&command.load()==20)supersededRegion=pendingRequest.regionRequest;
    // Sign in must not wait for partner discovery. The worker looks for a command after it publishes
    // loading, so whichever of the two takes the lock first, the discovery is cancelled or skipped.
    if(code==1&&publishedProviders.loading&&activeHttp)activeHttp->cancelled.store(true);
    pendingRequest=payload;command.store(code);pthread_mutex_unlock(&viewMutex);
}
int takeCommand(Request& payload) noexcept {
    pthread_mutex_lock(&viewMutex);
    const int action=command.exchange(0);
    payload=pendingRequest;pendingRequest=Request{};
    pthread_mutex_unlock(&viewMutex);
    return action;
}
bool acceptSettings(const opennow::StreamSettings& settings) noexcept {
    return opennow::validateSettings(settings)==opennow::SettingsError::none&&opennow::gpu::settingsAvailable(settings);
}
// Presets the PS5 can decode and the account's plan allows (render thread: reads ui::plan).
bool offeredSettings(const opennow::StreamSettings& settings) noexcept {
    return opennow::gpu::settingsAvailable(settings)&&opennow::ui::planAllows(settings);
}
opennow::ui::StreamCaps streamCaps() noexcept {
    using opennow::VideoMode;
    const auto mode=[](VideoMode m){return opennow::gpu::settingsAvailable(opennow::ui::modeProbe(m));};
    return {mode(VideoMode::h264Hardware),mode(VideoMode::hevcMain10SdrHardware),mode(VideoMode::hevcMain10HdrHardware)};
}
unsigned launchChoices(const opennow::StreamSettings& defaults,opennow::StreamSettings* out,unsigned capacity) noexcept {
    StreamProfile presets[static_cast<unsigned>(StreamProfile::count)];
    const unsigned count=opennow::ui::qualifiedPresets(presets,static_cast<unsigned>(StreamProfile::count),offeredSettings);
    unsigned n=0;
    out[n++]=defaults;
    for(unsigned i=0;i<count&&n<capacity;++i)out[n++]=opennow::ui::presetFor(presets[i],defaults);
    return n;
}
void rejectLaunch(opennow::CloudView& view,const char* reason,const opennow::Game& game,bool notEntitled=false) noexcept {
    view.launchError=true;view.notEntitled=notEntitled;view.current=game;
    std::snprintf(view.message,sizeof(view.message),"Not started: %s",reason);
}
#ifndef OPENNOW_HOST_PREVIEW
// Classic NVST streamer (docs/CLASSIC_STREAMER.md). Production: the "Streaming engine" setting
// (Auto/Classic/WebRTC) picks the transport; Auto tries classic first and falls back to WebRTC
// when classic fails before the first frame. Debug builds (OPENNOW_CLASSIC_DEBUG) keep the
// probe levels: a "classic-probe" file in the storage folder, or OPENNOW_CLASSIC_PROBE_DEFAULT,
// turns a launch into a CloudMatch probe (1, "3840x2160@120 [sdr|8bit|hevc]"), adds the HEVC
// hint (2), runs the bounded 75 s stream attempt (3, word "stream") or a playable session at
// the marker's profile (4, word "play").
#ifdef OPENNOW_CLASSIC_DEBUG
#ifndef OPENNOW_CLASSIC_PROBE_DEFAULT
#define OPENNOW_CLASSIC_PROBE_DEFAULT 0
#endif
bool classicProbeRequested(opennow::classic::ProbeTarget& target) noexcept {
    const int fd=opennow::accountFile::open(opennow_storage_file("classic-probe"),O_RDONLY|O_NOFOLLOW);
    if(fd<0) {
        target={};target.hevcHint=OPENNOW_CLASSIC_PROBE_DEFAULT==2;
        if(OPENNOW_CLASSIC_PROBE_DEFAULT>=3){target.stream=true;target.hdr=false;}
        if(OPENNOW_CLASSIC_PROBE_DEFAULT>=4)target.play=true;
        return OPENNOW_CLASSIC_PROBE_DEFAULT!=0;
    }
    char text[64]{};
    auto n=opennow::accountFile::read(fd,text,sizeof(text)-1);
    opennow::accountFile::close(fd);
    text[n>0?n:0]=0;
    if(!opennow::classic::parseTarget(text,target)) {
        opennow_classic_note("CLASSIC-PROBE marker text not understood, using 3840x2160@120 hdr");
        target={};
    }
    return true;
}
#endif
void classicProbeNote(void*,const char* line) {opennow_classic_note(line);}
// Per-message RTSP, SDP and per-packet traces in classic-stream.log: debug builds only.
#ifdef OPENNOW_CLASSIC_DEBUG
constexpr bool classicVerbose=true;
#else
constexpr bool classicVerbose=false;
#endif
void classicProbeSleep(void*,unsigned milliseconds) {sceKernelUsleep(milliseconds*1000);}
// Milestone 2 transport: NVST RTSP text messages over the signaling WebSocket client (TLS verified).
struct ClassicRtspSocket {std::unique_ptr<WebSocketClient> ws;std::string inbox;unsigned frames=0,messages=0;bool overflow=false;};
bool classicRtspOpen(void* p,const char* url,const char* session,char* error,std::size_t size) {
    auto& s=*static_cast<ClassicRtspSocket*>(p);s.inbox.clear();s.frames=0;s.messages=0;s.overflow=false;
    s.ws=std::make_unique<WebSocketClient>(url);
    s.ws->set_custom_headers({std::string("x-nv-sessionid: ")+session,"content-length: 0"});
    // DESCRIBE exceeds the 64 KiB WebRTC signaling default; upstream nvst_rtsp.rs allows 4 MiB.
    s.ws->set_max_incoming_message(4*1024*1024);
    s.ws->set_on_message([&s](const std::string& message){
        if(classicVerbose&&s.messages++<12){char line[96];std::snprintf(line,sizeof(line),"CLASSIC-RTSP message size=%zu",message.size());opennow_classic_note(line);}
        // Never a partial result: past 8 MiB the channel fails instead of dropping a reply.
        if(s.overflow||s.inbox.size()+message.size()>8*1024*1024){s.overflow=true;return;}
        s.inbox+=message;
    });
    s.ws->set_on_frame([&s](std::uint8_t opcode,std::size_t size,bool final){
        // Frame shape only (first 12): tells text/binary/ping framing apart if parsing fails.
        if(classicVerbose&&s.frames++<12){char line[96];std::snprintf(line,sizeof(line),"CLASSIC-RTSP frame opcode=%u size=%zu fin=%d",static_cast<unsigned>(opcode),size,final?1:0);opennow_classic_note(line);}
    });
    if(s.ws->connect()){opennow_classic_note("CLASSIC-RTSP websocket upgraded");return true;}
    std::snprintf(error,size,"%s",s.ws->get_last_error().c_str());s.ws.reset();return false;
}
bool classicRtspSend(void* p,const std::string& text) {
    auto& s=*static_cast<ClassicRtspSocket*>(p);if(!s.ws)return false;
    s.ws->send_message(text);return s.ws->is_connected();
}
bool classicRtspReceive(void* p,std::string& buffer,unsigned timeoutMs) {
    auto& s=*static_cast<ClassicRtspSocket*>(p);if(!s.ws)return false;
    for(unsigned waited=0;;waited+=10) {
        s.ws->poll();
        if(s.overflow){opennow_classic_note("CLASSIC-RTSP inbox overflow (over 8 MiB unread): channel failed");return false;}
        if(!s.inbox.empty()){buffer+=s.inbox;s.inbox.clear();return true;}
        if(!s.ws->is_connected()){
            char line[256];std::snprintf(line,sizeof(line),"CLASSIC-RTSP websocket closed: %.200s",s.ws->get_last_error().c_str());opennow_classic_note(line);
            return false;
        }
        if(waited>=timeoutMs)return true;
        sceKernelUsleep(10000);
    }
}
void classicRtspClose(void* p) {auto& s=*static_cast<ClassicRtspSocket*>(p);if(s.ws){s.ws->disconnect();s.ws.reset();}s.inbox.clear();}
bool classicRtspPing(void* p) {
    auto& s=*static_cast<ClassicRtspSocket*>(p);if(!s.ws)return false;
    static std::uint64_t sequence=0;std::uint8_t payload[8];const auto value=++sequence;
    for(int i=0;i<8;++i)payload[i]=static_cast<std::uint8_t>(value>>(56-8*i));
    return s.ws->send_ping(payload,sizeof(payload));
}
// Milestones 3-4 media path: plain UDP sockets (PS5 socket adapter) and the native Media pipeline.
// FreeBSD/sceNet sockaddr_in carries sin_len; libpeer sets it explicitly on PS5, so do the same.
sockaddr_in classicAddress(std::uint32_t ip,std::uint16_t port) {
    sockaddr_in address{};
    if constexpr(requires{address.sin_len;})address.sin_len=sizeof(address);
    address.sin_family=AF_INET;address.sin_port=htons(port);address.sin_addr.s_addr=htonl(ip);return address;
}
void classicUdpNote(const char* what,int fd,std::uint16_t port,int error) {
    char line[128];std::snprintf(line,sizeof(line),"CLASSIC-STREAM udp %s failed fd=%d port=%u errno=%d (%s)",what,fd,port,error,std::strerror(error));
    opennow_classic_note(line);
}
// Per-socket receive counters, logged when the socket closes (is the PS5 receive path alive?).
struct ClassicUdpCounters {unsigned long long calls=0,ok=0,bytes=0,empty=0,errors=0;int lastErrno=0;};
std::map<int,ClassicUdpCounters> classicUdpCounters;
int classicUdpOpen(void*,std::uint16_t port) {
    // Non-blocking like libpeer's sockets: receive never depends on sceNet epoll readiness.
    const int fd=socket(AF_INET,SOCK_DGRAM|SOCK_NONBLOCK,IPPROTO_UDP);
    if(fd<0){classicUdpNote("socket",fd,port,errno);return -1;}
    // Upstream asks for 8 MiB; the PS5 live run accepted 512 KiB at most (4 MiB: ENOBUFS), so start there.
    static constexpr int sizes[]{512<<10,256<<10,128<<10};
    int accepted=0,lastError=0;
    for(const int size:sizes){if(setsockopt(fd,SOL_SOCKET,SO_RCVBUF,&size,sizeof(size))==0){accepted=size;break;}lastError=errno;}
    const auto address=classicAddress(INADDR_ANY,port);
    if(bind(fd,reinterpret_cast<const sockaddr*>(&address),sizeof(address))<0){
        const int error=errno;classicUdpNote("bind",fd,port,error);ps5_socket_close(fd);errno=error;return -1;
    }
    int actual=0;socklen_t length=sizeof(actual);getsockopt(fd,SOL_SOCKET,SO_RCVBUF,&actual,&length);
    sockaddr_in local{};socklen_t localLength=sizeof(local);
    const int named=getsockname(fd,reinterpret_cast<sockaddr*>(&local),&localLength);
    const int nameError=named<0?errno:0;
    char line[192];std::snprintf(line,sizeof(line),"CLASSIC-STREAM udp bound fd=%d requested=%u local=%u getsockname=%d errno=%d len=%u family=%u rcvbuf requested=%d actual=%d lastRejectErrno=%d",
        fd,port,named==0?ntohs(local.sin_port):0u,named,nameError,static_cast<unsigned>(localLength),static_cast<unsigned>(local.sin_family),accepted,actual,lastError);
    static unsigned boundLines=0;if(boundLines++<4)opennow_classic_note(line); // the ephemeral pool binds up to 64 sockets
    classicUdpCounters[fd]={};
    return fd;
}
std::uint16_t classicUdpPort(void*,int fd) {
    sockaddr_in address{};socklen_t length=sizeof(address);
    if(getsockname(fd,reinterpret_cast<sockaddr*>(&address),&length)!=0){classicUdpNote("getsockname",fd,0,errno);return 0;}
    return ntohs(address.sin_port);
}
bool classicUdpRoute(void*,const char* peer,char* out,std::size_t size) {
    const int fd=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);if(fd<0){classicUdpNote("route socket",fd,9,errno);return false;}
    auto address=classicAddress(0,9);
    bool ok=inet_pton(AF_INET,peer,&address.sin_addr)==1&&connect(fd,reinterpret_cast<sockaddr*>(&address),sizeof(address))==0;
    if(!ok)classicUdpNote("route connect",fd,9,errno);
    sockaddr_in local{};socklen_t length=sizeof(local);
    ok=ok&&getsockname(fd,reinterpret_cast<sockaddr*>(&local),&length)==0&&local.sin_addr.s_addr!=0;
    if(ok){const auto ip=ntohl(local.sin_addr.s_addr);std::snprintf(out,size,"%u.%u.%u.%u",ip>>24,(ip>>16)&255,(ip>>8)&255,ip&255);}
    ps5_socket_close(fd);return ok;
}
bool classicUdpSend(void*,int fd,const std::uint8_t* data,std::size_t size,std::uint32_t ip,std::uint16_t port) {
    const auto address=classicAddress(ip,port);
    const auto sent=sendto(fd,data,size,0,reinterpret_cast<const sockaddr*>(&address),sizeof(address));
    if(sent!=static_cast<ssize_t>(size)){
        static unsigned failures=0;
        if(failures++<8)classicUdpNote("sendto",fd,port,errno);
        return false;
    }
    return true;
}
long classicUdpReceive(void*,int fd,std::uint8_t* data,std::size_t size,std::uint32_t& ip,std::uint16_t& port,unsigned timeoutMs) {
    auto& counters=classicUdpCounters[fd];
    // Plain non-blocking recvfrom (no MSG_DONTWAIT, no epoll); a short sleep stands in for the wait.
    for(int attempt=0;attempt<2;++attempt) {
        ++counters.calls;
        sockaddr_in from{};socklen_t length=sizeof(from);
        const auto n=recvfrom(fd,data,size,0,reinterpret_cast<sockaddr*>(&from),&length);
        if(n>=0){++counters.ok;counters.bytes+=static_cast<unsigned long long>(n);ip=ntohl(from.sin_addr.s_addr);port=ntohs(from.sin_port);return static_cast<long>(n);}
        const int error=errno;
        if(error!=EAGAIN&&error!=EWOULDBLOCK&&error!=EINTR&&error!=ECONNREFUSED) {
            if(++counters.errors<=4)classicUdpNote("recvfrom",fd,0,error);
            counters.lastErrno=error;return -1;
        }
        ++counters.empty;
        if(error==ECONNREFUSED)counters.lastErrno=error;
        if(!timeoutMs||attempt)return 0;
        sceKernelUsleep(std::min(timeoutMs,2u)*1000);
    }
    return 0;
}
bool classicUdpResolve(void*,const char* host,std::uint32_t& ip) {
    addrinfo hints{};hints.ai_family=AF_INET;hints.ai_socktype=SOCK_DGRAM;addrinfo* found=nullptr;
    const int r=getaddrinfo(host,"0",&hints,&found);
    bool ok=false;
    if(!r&&found&&found->ai_addr&&found->ai_addr->sa_family==AF_INET){ip=ntohl(reinterpret_cast<const sockaddr_in*>(found->ai_addr)->sin_addr.s_addr);ok=ip!=0;}
    if(found)freeaddrinfo(found);
    if(!ok){char line[160];std::snprintf(line,sizeof(line),"CLASSIC-STREAM resolve %s failed rc=%d",host,r);opennow_classic_note(line);}
    return ok;
}
void classicUdpClose(void*,int fd) {
    if(const auto it=classicUdpCounters.find(fd);it!=classicUdpCounters.end()) {
        const auto& c=it->second;
        if(c.calls>c.empty||c.errors||c.ok) {
            char line[192];std::snprintf(line,sizeof(line),"CLASSIC-STREAM udp closed fd=%d recv calls=%llu ok=%llu bytes=%llu empty=%llu errors=%llu lastErrno=%d",
                fd,c.calls,c.ok,c.bytes,c.empty,c.errors,c.lastErrno);
            opennow_classic_note(line);
        } else if(c.calls) {
            char line[160];std::snprintf(line,sizeof(line),"CLASSIC-STREAM udp closed fd=%d recv calls=%llu ok=0 (nothing ever arrived) lastErrno=%d",fd,c.calls,c.lastErrno);
            opennow_classic_note(line);
        }
        classicUdpCounters.erase(it);
    }
    ps5_socket_close(fd);
}
std::uint64_t classicClock(void*) {return sceKernelGetProcessTime();}
std::atomic<unsigned> classicAudioChannels{2}; // set before each classic run (probeTarget.audioChannels)
bool classicSinkStart(void*,bool hevc,bool hdr,unsigned width,unsigned height,unsigned fps) {
    using opennow::VideoMode;
    // HDR: the WebRTC HDR path (Media in HEVC Main10 HDR mode takes an HDR10 or an SDR SPS and the
    // presenter switches the scanout per picture), so a seat that stays SDR still plays.
    const opennow::StreamSettings settings{static_cast<int>(width),static_cast<int>(height),static_cast<int>(fps),100000,
        hevc?(hdr?VideoMode::hevcMain10HdrHardware:VideoMode::hevcMain10SdrHardware):VideoMode::h264Hardware,opennow::QualityMode::original,opennow::NetworkPolicy::fixed};
    const bool qualified=acceptSettings(settings);
    // Decoder notes (NATIVE decode rc/error, HEVC SPS, VIDEO units) also go to classic-stream.log.
    opennow_media_mirror_classic(1);
    // The audio output opens for the channel count the seat was asked for (5.1 and 7.1 use the
    // eight-channel port); configureAudio later drops to stereo if the seat sends stereo.
    auto withAudio=settings;const unsigned channels=classicAudioChannels.load();
    withAudio.audio_mode=channels==8?opennow::audio::Mode::surround71:channels==6?opennow::audio::Mode::surround51:opennow::audio::Mode::stereo;
    const bool started=qualified&&media.start(withAudio,channels==6||channels==8?channels:2);
    char line[160];std::snprintf(line,sizeof(line),"CLASSIC-PROBE stream decoder qualified=%d started=%d mode=%s %ux%u@%u",
        qualified,started,hevc?(hdr?"hevc-main10-hdr":"hevc-main10-sdr"):"h264",width,height,fps);opennow_classic_note(line);
    if(!started)return false;
    // The render loop draws Media while publishedStream is set; nothing else streams meanwhile.
    pthread_mutex_lock(&viewMutex);publishedStream=true;publishedInputReady=false;pthread_mutex_unlock(&viewMutex);
    return true;
}
bool classicSinkFrame(void*,const std::uint8_t* data,std::size_t size,bool) {return media.video(data,size);}
// Classic audio: Opus stereo (upstream's audioTrack), or multistream Opus for 5.1/7.1 with the
// layouts GFN's WebRTC multiopus offers use; RED primary extracted by the receiver. A surround
// decoder that cannot start falls back to stereo, and Media's receiver drops back to stereo
// when the server sends stereo packets anyway.
bool classicSinkAudioStart(void*,int payload,int redPayload,unsigned channels) {
    opennow::audio::Format format;format.payload=payload;format.redPayload=redPayload;
    if(channels==6){format.channels=6;format.streams=4;format.coupled=2;format.mapping={0,4,1,2,3,5};}
    else if(channels==8){format.channels=8;format.streams=5;format.coupled=3;format.mapping={0,6,1,2,3,4,5,7};}
    if(format.channels&&opennow::audio::validFormat(format)&&media.configureAudio(format))return true;
    if(format.channels){char line[96];std::snprintf(line,sizeof(line),"CLASSIC-STREAM audio %u channels unavailable, using stereo",channels);opennow_classic_note(line);}
    format.channels=2;format.streams=1;format.coupled=1;format.mapping={0,1};
    return media.configureAudio(format);
}
void classicSinkAudio(void*,const std::uint8_t* data,std::size_t size,std::uint16_t sequence,std::uint8_t payloadType,std::uint32_t timestamp) {
    media.audio(data,size,sequence,payloadType,timestamp);
}
void classicSinkStats(void*,opennow::classic::stream::SinkStats& stats) {
    stats.decoded=media.frames.load();stats.presented=media.presented.load();stats.dropped=media.dropped.load();stats.idr=media.idrFrames.load();
    stats.error=media.decodeError.load();stats.width=media.decodedWidth.load();stats.height=media.decodedHeight.load();
    stats.queueDepth=media.queueDepth.load();stats.queuePeak=media.queuePeak.load();stats.queueDrops=media.queueDrops.load();
    stats.recoveryResets=media.recoveryResets.load();stats.decodeCalls=media.decodeCalls.load();
    stats.audioPackets=media.audioPackets.load();stats.audioErrors=media.audioErrors.load();stats.audioSamples=media.audioSamples.load();
    stats.audioUnderruns=media.audioUnderruns.load();stats.audioConcealed=media.audioConcealed.load();stats.audioChannels=media.audioChannels.load();
    stats.audioQueue=media.audioQueueFrames.load();
    stats.hdr=media.presented.load()?(media.actualHdr.load()?1:0):-1;
}
// Playable classic session (level 4): the render thread's pad state and input queue become
// classic input, rumble goes back to the pad, and the usual quit (Options + touchpad) or app
// exit ends the stream. The worker thread is inside classic::run meanwhile.
struct ClassicPlay {opennow::classic::play::InputSource source;opennow::classic::play::InputSettings settings;};
bool classicQuitRequested(void*) {
    const int pending=command.load();
    if(pending!=2&&pending!=10&&pending!=11)return false;
    // The quit also cancelled HTTP; the seat release (CloudMatch DELETE) still has to go out.
    if(activeHttp)activeHttp->cancelled.store(false);
    return true;
}
void classicInputReady(void*,bool ready) {
    if(ready)inputQueue.clear();
    pthread_mutex_lock(&viewMutex);publishedInputReady=ready;pthread_mutex_unlock(&viewMutex);
}
void classicCollectInput(void* p,std::uint64_t stamp,bool final,std::vector<std::vector<std::uint8_t>>& packets) {
    auto& play=*static_cast<ClassicPlay*>(p);
    if(final){play.source.release(stamp,packets);return;}
    PS5_PadData pad{};pthread_mutex_lock(&viewMutex);pad=publishedPad;pthread_mutex_unlock(&viewMutex);
    play.source.collect(pad,inputQueue,play.settings,sceKernelGetProcessTime(),stamp,packets);
}
void classicSonyMode(void* p,bool active) {
    static_cast<ClassicPlay*>(p)->source.setSonyHid(active);
}
bool classicCollectSony(void* p,std::uint64_t stamp,bool final,opennow::classic::sony::Snapshot& out) {
    if(final)return false;
    auto& play=*static_cast<ClassicPlay*>(p);
    PS5_PadData pad{};pthread_mutex_lock(&viewMutex);pad=publishedPad;pthread_mutex_unlock(&viewMutex);
    out=opennow::classic::play::sonySnapshotFromPad(pad,play.settings,stamp);
    return true;
}
std::atomic<unsigned> classicRumbleLogs{0};
void classicControl(void*,const std::uint8_t* data,std::size_t size) {
    const auto rumble=opennow::wire::decodeRumble(data,size);
    bool any=false;for(const auto& r:rumble)any=any||r.has_value();
    if(any&&classicRumbleLogs.fetch_add(1)<8) {
        char line[200];int n=std::snprintf(line,sizeof(line),"CLASSIC-STREAM rumble decoded");
        for(const auto& r:rumble)if(r&&n>0&&n<static_cast<int>(sizeof(line)))
            n+=std::snprintf(line+n,sizeof(line)-n," [pad=%u low=%u high=%u ms=%u]",r->controllerId,r->lowFrequency,r->highFrequency,r->durationMs);
        if(!rumble[0]&&n>0&&n<static_cast<int>(sizeof(line)))std::snprintf(line+n,sizeof(line)-n," (no pad 0 record: not played)");
        opennow_classic_note(line);
    }
    if(!any)return;
    const auto now=sceKernelGetProcessTime();
    pthread_mutex_lock(&viewMutex);
    // Every command counts, even one a later command for the same pad overrides below.
    opennow::wire::forEachRumble(data,size,[](const opennow::Rumble& r,bool first){rumbleStats.command(r,first);});
    if(rumble[0])publishedRumble={*rumble[0],now,publishedRumble.revision+1,publishedStreamGeneration};
    pthread_mutex_unlock(&viewMutex);
}
void classicSonyRumble(void*,std::uint16_t low,std::uint16_t high) {
    const opennow::Rumble rumble{0,low,high,1000};
    const auto now=sceKernelGetProcessTime();
    pthread_mutex_lock(&viewMutex);
    rumbleStats.command(rumble,true);
    publishedRumble={rumble,now,publishedRumble.revision+1,publishedStreamGeneration};
    pthread_mutex_unlock(&viewMutex);
}
void classicStats(void*,const opennow::classic::stream::LiveStats& s) {
    {
        // Every 5 s while rumble arrives: counts and peaks, decoded and sent to the pad.
        char summary[200];
        pthread_mutex_lock(&viewMutex);const bool due=rumbleStats.summary(sceKernelGetProcessTime(),summary,sizeof(summary));pthread_mutex_unlock(&viewMutex);
        if(due)opennow_classic_note(summary);
    }
    char line[sizeof(publishedStats)];
    // Dynamic range of what is on screen. HDR announced but SDR pictures: the seat switches to HDR10
    // when the game turns its own HDR on (seen live), so point there.
    const char* range=s.hdr==1?" HDR":s.hdr==0&&s.hdrRequested?" SDR (enable HDR in game)":s.hdr==0?" SDR":s.hdrRequested?" HDR?":"";
    std::snprintf(line,sizeof(line),"CLASSIC %ux%u %s%s%s %u fps \xC2\xB7 recv %.0f / dec %.0f / shown %.0f fps \xC2\xB7 %.1f Mb/s \xC2\xB7 lost %llu \xC2\xB7 FEC %llu \xC2\xB7 RFI %llu IDR %llu \xC2\xB7 %uch",
        s.width,s.height,s.hevc?"HEVC":"H.264",s.hevc?(s.bitDepth>=10?" 10-bit":" 8-bit"):"",range,s.targetFps,s.receivedFps,s.decodedFps,s.presentedFps,s.kbps/1000.0,
        s.lostFrames,s.fecRepaired,s.rfi,s.idr,s.audioChannels);
    // Per-channel levels (dBFS over the last second, in the AudioOut port's order): the overlay line,
    // and a log line every second in surround (every 10 s in stereo) to read the placement afterwards.
    char levels[sizeof(publishedLevels)]{};
    {
        float dbfs[8];const unsigned count=media.audioLevels(dbfs);
        static const char* const eight[]={"FL","FR","C","LFE","SL","SR","BL","BR"};static const char* const two[]={"L","R"};
        const auto* names=count==8?eight:two;
        int n=std::snprintf(levels,sizeof(levels),"%s",s.audioChannels>2?"LEVELS dBFS":"LEVELS dBFS (stereo)");
        for(unsigned c=0;c<count&&n>0&&n<static_cast<int>(sizeof(levels));++c) {
            if(dbfs[c]<=-90)n+=std::snprintf(levels+n,sizeof(levels)-n," \xC2\xB7 %s --",names[c]);
            else n+=std::snprintf(levels+n,sizeof(levels)-n," \xC2\xB7 %s %.0f",names[c],dbfs[c]);
        }
        if(!count)levels[0]=0;
        static unsigned tick=0;
        if(count&&(s.audioChannels>2||++tick%10==0)) {
            char note[200];int m=std::snprintf(note,sizeof(note),"CLASSIC-AUDIO levels decoded=%uch out=%uch",s.audioChannels,count);
            for(unsigned c=0;c<count&&m>0&&m<static_cast<int>(sizeof(note));++c)m+=std::snprintf(note+m,sizeof(note)-m," %s=%.1f",names[c],dbfs[c]);
            opennow_classic_note(note);
        }
    }
    pthread_mutex_lock(&viewMutex);std::memcpy(publishedStats,line,sizeof(line));std::memcpy(publishedLevels,levels,sizeof(levels));
    // Settings > Display & audio, "Last session audio": what the classic seat really sent.
    if(s.audioChannels)publishedAudio.negotiated=s.audioChannels;
    publishedAudio.fallback=media.audioStereoFallbacks.load()>0;
    pthread_mutex_unlock(&viewMutex);
}
// One line per classic run: what was asked, what CloudMatch answered, what was announced and shown.
void classicHdrResult(const opennow::classic::Result& r) {
    if(!r.hdrRequested)return;
    const char* outcome=r.hdrPresented==1?"HDR on screen":r.hdrPresented==0?"SDR on screen (HDR off in the game, or refused by the seat)":"no picture";
    char line[256];std::snprintf(line,sizeof(line),"CLASSIC-HDR result requested=1 shape=%s cloudmatch=%s announced=%d presented=%d -> %s",
        opennow::classic::hdrRequestName(r.hdrShape),r.hdrEcho==1?"HDR":r.hdrEcho==0?"SDR":"unreported",r.hdrAnnounced?1:0,r.hdrPresented,outcome);
    opennow_classic_note(line);
}
void classicProgress(void*,const char* line) {
    pthread_mutex_lock(&viewMutex);std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"%s",line);pthread_mutex_unlock(&viewMutex);
}
// Worker thread, inside classic::run: the same CloudView fields the WebRTC poll publishes, so the
// launch screen walks Session requested, Waiting for a rig, Setting up the rig, Connecting the stream.
void classicStage(void*,const opennow::classic::SeatProgress& p) {
    pthread_mutex_lock(&viewMutex);
    publishedCloud.state=p.stage==opennow::classic::Stage::connecting?CloudState::ready:CloudState::queued;
    publishedCloud.queuePosition=p.queuePosition;publishedCloud.setupStep=p.setupStep;
    if(p.stage==opennow::classic::Stage::connecting)std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"Classic stream: seat ready, connecting the stream...");
    pthread_mutex_unlock(&viewMutex);
}
void classicStageReset(const char* message) {
    pthread_mutex_lock(&viewMutex);
    publishedCloud.state=CloudState::starting;publishedCloud.queuePosition=publishedCloud.setupStep=-1;
    std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"%s",message);
    pthread_mutex_unlock(&viewMutex);
}
// Worker thread, inside classic::run/resume once the seat is created, then ready: a classic session.bin record
// (version 2), so a crash or kill leaves a seat the next start resumes on the classic engine.
// The launcher removes it once the run released the seat. The session ID is never logged.
struct ClassicSeatRecord {const char* owner=nullptr;opennow::StreamSettings settings{};unsigned audioChannels=2;bool saved=false;};
void classicSeatRecord(void* p,const char* sessionId) {
    auto& record=*static_cast<ClassicSeatRecord*>(p);
    opennow::Session seat;std::snprintf(seat.id,sizeof(seat.id),"%s",sessionId);
    seat.settings=record.settings;seat.audioChannels=record.audioChannels;seat.classic=true;
    const int error=record.owner&&*record.owner?opennow::sessionFile::save(OPENNOW_SESSION_PATH,record.owner,seat):EINVAL;
    record.saved=record.saved||!error;
    char line[96];std::snprintf(line,sizeof(line),"CLASSIC-STREAM seat %s for resume (error %d)",error?"not recorded":"recorded",error);
    opennow_classic_note(line);
}
// Worker thread, inside classic::run/resume: the launch screen's "Streaming server" line. The worker
// loop that normally republishes the network view is blocked for the whole classic session.
void classicServer(void*,const char* address) {
    pthread_mutex_lock(&viewMutex);std::snprintf(publishedNetwork.server,sizeof(publishedNetwork.server),"%s",address);pthread_mutex_unlock(&viewMutex);
}
void classicSinkStop(void*) {
    // The level line is classic-only: drop it so a later WebRTC overlay doesn't show stale levels.
    pthread_mutex_lock(&viewMutex);publishedStream=false;publishedLevels[0]=0;pthread_mutex_unlock(&viewMutex);
    sceKernelUsleep(100000);media.stop();
    opennow_media_mirror_classic(0);
}
#endif
void setArtwork(bool enabled) noexcept {
    pthread_mutex_lock(&viewMutex);const bool changed=artworkWanted!=enabled;artworkWanted=enabled;pthread_mutex_unlock(&viewMutex);
    if(changed&&artCache)artCache->setDiskEnabled(enabled);
}
void publishTile(opennow::ui::HomeTile tile) noexcept {
    pthread_mutex_lock(&viewMutex);tile.revision=publishedTile.revision+1;publishedTile=tile;pthread_mutex_unlock(&viewMutex);
}
#ifndef OPENNOW_HOST_PREVIEW
void* tileThread=nullptr;
char tileProgressStep[96]{};
bool tileAvailable() noexcept {return opennow::forwarder::available();}
void tileProgress(void*,const opennow::forwarder::Progress& progress) noexcept {
    using Phase=opennow::forwarder::Phase;
    const char* step=progress.phase==Phase::checking?"Checking for a free tile":progress.phase==Phase::downloadingIcon?"Downloading the icon":
        progress.phase==Phase::downloadingBackground?"Downloading the background":progress.phase==Phase::writing?"Writing the tile":
        progress.phase==Phase::publishing?"Preparing installation":progress.phase==Phase::installing?"Installing the tile":"Finishing";
    pthread_mutex_lock(&viewMutex);
    if(progress.phase==Phase::installing&&progress.total) {
        std::snprintf(tileProgressStep,sizeof(tileProgressStep),"Installing: %u / %u KiB",progress.completed/1024,progress.total/1024);
        step=tileProgressStep;
    }
    publishedTile.step=step;publishedTile.percent=progress.total?static_cast<unsigned>(std::uint64_t(progress.completed)*100/progress.total):0;++publishedTile.revision;
    pthread_mutex_unlock(&viewMutex);
}
void* tileWorker(void*) {
    const opennow::forwarder::Job job{&tileCancel,tileProgress,nullptr};
    const auto result=opennow::forwarder::create(tileGame,{},job);
    pthread_mutex_lock(&viewMutex);
    auto& tile=publishedTile;
    tile.stage=opennow::ui::HomeTile::Stage::done;tile.ok=result.ok();tile.error=result.error;tile.percent=100;
    tile.message=opennow::forwarder::message(result.code);
    std::memcpy(tile.titleId,result.titleId,sizeof(tile.titleId));tile.titleId[sizeof(tile.titleId)-1]=0;
    ++tile.revision;
    pthread_mutex_unlock(&viewMutex);
    tileRunning.store(false);
    return nullptr;
}
bool launchTile() noexcept {
    if(tileThread){(void)scePthreadJoin(tileThread,nullptr);tileThread=nullptr;}
    void* attributes=nullptr;
    if(scePthreadAttrInit(&attributes)!=0)return false;
    int result=scePthreadAttrSetstacksize(&attributes,1024*1024);
    if(result==0)result=scePthreadCreate(&tileThread,&attributes,tileWorker,nullptr,"opennow-tile");
    scePthreadAttrDestroy(&attributes);
    if(result!=0)tileThread=nullptr;
    return result==0;
}
#else
bool previewTileAvailable=false;
bool tileAvailable() noexcept {return previewTileAvailable;}
bool launchTile() noexcept {return true;}
#endif

// Problem reports (report.hpp, server/reports): Triangle on a failure screen sends that failure;
// once signed in, the reports this console sent are asked for their status, and a change shows
// once on the home screen. The send and the check run on their own thread, one at a time.
enum class ReportStage { idle, sending, sent, failed };
struct ReportState {
    ReportStage stage=ReportStage::idle;
    char code[11]{};
    char error[96]{};
    unsigned failure=0;  // the failure screen this state belongs to (render thread's count)
    bool busy=false;     // render thread only: a report job is running, so Triangle waits
    bool operator==(const ReportState&) const=default;
};
ReportState publishedReport;            // viewMutex
// A sent report's new revision that has something to say. Shown one at a time on the home
// screen; its revision is recorded in reports.bin only once the player has seen it, so a
// notice the app closes over shows again next time.
struct ReportNotice { char code[11]{}; char revision[12]{}; char text[320]{}; };
constexpr unsigned reportNoticeCapacity=opennow::report::Book::capacity;
ReportNotice publishedNotices[reportNoticeCapacity];  // viewMutex, oldest first
unsigned publishedNoticeCount=0;                      // viewMutex
std::atomic_bool reportRunning{false};
std::atomic_bool reportStop{false};
// Render thread: the last frame drawn showed the status pill. The pill's timer and its "seen"
// record only run while this holds, so a pill hidden by a page opened the same frame stays unseen.
bool reportNoticeOnScreen=false;     // the app is closing: stop the report thread's requests
enum class ReportTask { send, check, acknowledge };
struct ReportJob {
    ReportTask task=ReportTask::send;
    ReportNotice seen[reportNoticeCapacity]{};  // acknowledge: the revisions the player saw
    unsigned seenCount=0;
    unsigned failure=0;  // send: the failure screen it was sent from
    opennow::report::Kind kind=opennow::report::Kind::launchFailed;
    char message[256]{};
    char firmware[16]{};
    char plan[24]{};
    char provider[opennow::providerNameSize]{};
    opennow::StreamSettings settings{};
};
ReportJob reportJob;                    // written only while no report thread runs
void publishReport(ReportStage stage,const char* code,const char* error,unsigned failure) noexcept {
    pthread_mutex_lock(&viewMutex);
    publishedReport.stage=stage;publishedReport.failure=failure;
    std::snprintf(publishedReport.code,sizeof(publishedReport.code),"%s",code?code:"");
    std::snprintf(publishedReport.error,sizeof(publishedReport.error),"%s",error?error:"");
    pthread_mutex_unlock(&viewMutex);
}
#ifndef OPENNOW_HOST_PREVIEW
extern "C" int sysctlbyname(const char*,void*,std::size_t*,const void*,std::size_t);
void* reportThread=nullptr;
void firmwareVersion(char* out,std::size_t size) noexcept {
    std::uint32_t version=0;std::size_t length=sizeof(version);
    if(sysctlbyname("kern.sdk_version",&version,&length,nullptr,0)==0&&length==sizeof(version)&&version)
        std::snprintf(out,size,"%x.%02x",(version>>24)&0xff,(version>>16)&0xff);
    else if(size)out[0]=0;
}
// The newest `limit` bytes of a storage file (the logs only grow while the app runs).
std::string readTail(const char* name,std::size_t limit) {
    std::string text;
    const int fd=opennow::accountFile::open(opennow_storage_file(name),O_RDONLY|O_NOFOLLOW);
    if(fd<0)return text;
    char chunk[16384];
    for(;;) {
        const auto n=opennow::accountFile::read(fd,chunk,sizeof(chunk));
        if(n<=0)break;
        text.append(chunk,static_cast<std::size_t>(n));
        if(text.size()>2*limit)text.erase(0,text.size()-limit);
    }
    opennow::accountFile::close(fd);
    return opennow::report::tail(text,limit);
}
opennow::report::Book loadReports() {
    opennow::report::Book book;
    const std::string text=readTail("reports.bin",4096);
    if(!opennow::report::parseBook(text.c_str(),book))book={};
    return book;
}
// Written beside the book and renamed over it only once complete, so a full disk never
// costs the secrets of the reports already sent.
bool saveReports(const opennow::report::Book& book) {
    const auto text=opennow::report::serialize(book);
    char temporary[352];std::snprintf(temporary,sizeof(temporary),"%s.tmp",opennow_storage_file("reports.bin"));
    const int fd=opennow::accountFile::open(temporary,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0600);
    if(fd<0)return false;
    const bool written=opennow::accountFile::write(fd,text.data(),text.size())==static_cast<std::int64_t>(text.size())&&
                       opennow::accountFile::sync(fd)==0;
    const bool closed=opennow::accountFile::close(fd)==0;
    if(!written||!closed||opennow::accountFile::rename(temporary,opennow_storage_file("reports.bin"))!=0) {
        (void)opennow::accountFile::remove(temporary);
        return false;
    }
    return true;
}
void sendReport(const ReportJob& job) {
    unsigned char raw[32];
    if(!opennow::randomBytes(raw,sizeof(raw))){publishReport(ReportStage::failed,nullptr,"no random secret",job.failure);return;}
    char secret[65];
    for(unsigned i=0;i<sizeof(raw);++i)std::snprintf(secret+i*2,3,"%02x",raw[i]);
    opennow::report::Details details;
    details.kind=job.kind;details.app=OPENNOW_VERSION;details.firmware=job.firmware;details.plan=job.plan;details.provider=job.provider;
    details.message=job.message;details.settings=job.settings;details.settingsKnown=true;
    opennow::report::Logs logs;
    logs.media=readTail("media.log",opennow::report::mediaTail);
    logs.classic=readTail("classic-stream.log",opennow::report::classicTail);
    logs.network=readTail("network.log",opennow::report::networkTail);
    const auto body=opennow::report::body(details,logs,secret);
    const auto reply=body.empty()?opennow::report::Reply{0,{},"could not build the report"}:opennow::report::request("POST","/v1/reports",&body,nullptr,&reportStop);
    opennow::report::Entry entry;
    if(reply.status==201&&opennow::report::parseCode(reply.body.c_str(),entry.code,sizeof(entry.code))) {
        std::memcpy(entry.secret,secret,sizeof(entry.secret));
        auto book=loadReports();book.add(entry);
        // Sent either way; unsaved, the console just can't follow it up later.
        const bool saved=saveReports(book);
        publishReport(ReportStage::sent,entry.code,saved?nullptr:"not saved on the console, so its status won\xE2\x80\x99t show here",job.failure);
        char note[64];std::snprintf(note,sizeof(note),"REPORT sent %s",entry.code);opennow_media_note(note);
    } else {
        char why[96];
        if(!reply.error.empty())std::snprintf(why,sizeof(why),"%.80s",reply.error.c_str());
        else if(reply.status==429)std::snprintf(why,sizeof(why),"too many reports from this network, try again in a minute");
        else std::snprintf(why,sizeof(why),"the report server answered %ld",reply.status);
        publishReport(ReportStage::failed,nullptr,why,job.failure);
        char note[128];std::snprintf(note,sizeof(note),"REPORT not sent: %s",why);opennow_media_note(note);
    }
    opennow::secureErase(secret,sizeof(secret));opennow::secureErase(raw,sizeof(raw));
}
// Every report whose revision moved since the player last saw it: a status, fixed-in version or
// reply change queues a notice each; a revision with nothing to show is recorded at once.
void checkReports() {
    auto book=loadReports();
    if(!book.count)return;
    opennow::report::Book kept;bool changed=false;
    ReportNotice found[reportNoticeCapacity];unsigned foundCount=0;
    for(unsigned i=0;i<book.count;++i) {
        auto entry=book.entries[i];
        char path[48];std::snprintf(path,sizeof(path),"/v1/reports/%s",entry.code);
        if(reportStop.load()){kept.add(entry);continue;}  // closing: keep the rest for next time
        const auto reply=opennow::report::request("GET",path,nullptr,entry.secret,&reportStop);
        if(reply.status==404){changed=true;continue;}  // expired on the server (30 days)
        opennow::report::Status status;
        if(reply.status==200&&opennow::report::parseStatus(reply.body.c_str(),status)&&*status.revision&&std::strcmp(status.revision,entry.seen)) {
            if(opennow::report::worthShowing(status)&&foundCount<reportNoticeCapacity) {
                auto& notice=found[foundCount++];
                std::snprintf(notice.code,sizeof(notice.code),"%s",entry.code);
                std::snprintf(notice.revision,sizeof(notice.revision),"%s",status.revision);
                std::snprintf(notice.text,sizeof(notice.text),"%s",opennow::report::notice(entry.code,status).c_str());
            } else {std::snprintf(entry.seen,sizeof(entry.seen),"%s",status.revision);changed=true;}
        }
        kept.add(entry);
    }
    if(changed)saveReports(kept);
    if(foundCount) {
        pthread_mutex_lock(&viewMutex);
        for(unsigned i=0;i<foundCount&&publishedNoticeCount<reportNoticeCapacity;++i)publishedNotices[publishedNoticeCount++]=found[i];
        pthread_mutex_unlock(&viewMutex);
    }
}
void acknowledgeReports(const ReportJob& job) {
    auto book=loadReports();
    bool changed=false;
    for(unsigned i=0;i<job.seenCount;++i)changed=book.markSeen(job.seen[i].code,job.seen[i].revision)||changed;
    if(changed)saveReports(book);
}
void* reportWorker(void*) {
    if(reportJob.task==ReportTask::check)checkReports();
    else if(reportJob.task==ReportTask::acknowledge)acknowledgeReports(reportJob);
    else sendReport(reportJob);
    reportRunning.store(false);
    return nullptr;
}
bool startReport(const ReportJob& job) noexcept {
    if(reportRunning.exchange(true))return false;
    if(reportThread){(void)scePthreadJoin(reportThread,nullptr);reportThread=nullptr;}
    reportJob=job;
    if(job.task==ReportTask::send){firmwareVersion(reportJob.firmware,sizeof(reportJob.firmware));publishReport(ReportStage::sending,nullptr,nullptr,job.failure);}
    void* attributes=nullptr;
    int result=scePthreadAttrInit(&attributes);
    if(result==0) {
        result=scePthreadAttrSetstacksize(&attributes,256*1024);
        if(result==0)result=scePthreadCreate(&reportThread,&attributes,reportWorker,nullptr,"opennow-report");
        scePthreadAttrDestroy(&attributes);
    }
    if(result!=0) {
        reportThread=nullptr;reportRunning.store(false);
        if(job.task==ReportTask::send)publishReport(ReportStage::failed,nullptr,"could not start the report thread",job.failure);
        return false;
    }
    return true;
}
#else
const char* previewReportCode="OPN-7K2Q9M";
bool startReport(const ReportJob& job) noexcept {
    reportJob=job;
    if(job.task==ReportTask::send)publishReport(ReportStage::sent,previewReportCode,nullptr,job.failure);
    return true;
}
#endif
void beginTile(Section s,unsigned focus) noexcept {
    opennow::ui::HomeTile next;
    pthread_mutex_lock(&viewMutex);
    const auto& view=s==Section::library?publishedLibrary:publishedCloud;
    const bool found=focus<view.count;
    if(found)next.game=view.games[focus];
    pthread_mutex_unlock(&viewMutex);
    if(!found)return;
    next.stage=opennow::ui::HomeTile::Stage::working;next.step="Checking for a free tile";
    tileGame=next.game;tileCancel.store(false);tileRunning.store(true);
    publishTile(next);
    if(launchTile())return;
    tileRunning.store(false);
    next.stage=opennow::ui::HomeTile::Stage::done;next.message="Couldn\xE2\x80\x99t start the tile writer. Try again.";
    publishTile(next);
}
void publish(const opennow::View& v) {
    pthread_mutex_lock(&viewMutex); published=v; pthread_mutex_unlock(&viewMutex);
}
void* worker(void*) {
    if (storageError!=0) {
        opennow::View v;v.state=State::failed;
        std::snprintf(v.message,sizeof(v.message),"Persistent storage unavailable (code %d)",storageError);
        publish(v);
        while (command.exchange(0)!=10) sceKernelUsleep(10000);
        ps5::demo::requestStop();return nullptr;
    }
    auto& http=*activeHttp;
    static opennow::Http refreshHttp;
    // One process-lifetime worker owns these large bounded objects.
    static opennow::Login login(opennow::Http::request,&http,opennow::appStorage::accountPath());
    unsigned char random[16]; char id[37]{};
    if (!opennow::randomBytes(random,sizeof(random)) || !http.ready()) {
        opennow::View v; v.state=State::failed;
        std::snprintf(v.message,sizeof(v.message),"Unable to initialize secure networking"); publish(v); return nullptr;
    }
    random[6]=(random[6]&15)|64; random[8]=(random[8]&63)|128;
    std::snprintf(id,sizeof(id),"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",random[0],random[1],random[2],random[3],random[4],random[5],random[6],random[7],random[8],random[9],random[10],random[11],random[12],random[13],random[14],random[15]);
    static opennow::Cloud cloud(opennow::Http::request,&http,opennow::Http::allowCloudEndpoint,opennow::Http::resolves);
    cloud.setKeyboardLayout(keyboardLayout);
#ifndef OPENNOW_HOST_PREVIEW
    static opennow::Stream stream(media);
#endif
    opennow::View restoring; restoring.state=State::requesting;
    std::snprintf(restoring.message,sizeof(restoring.message),"Checking saved NVIDIA login...");
    publish(restoring);
    login.restore(id,sceKernelGetProcessTime()/1000000);
    cloud.setProvider(login.providerId());
    opennow::ProviderView providers=opennow::defaultProviderView();
    bool providersAttempted=false;
    opennow::GameLanguageView gameLanguages;
    bool languagesAttempted=false;
    opennow::ProviderEntry sessionProvider; // the signed-in provider, kept after its login expires
    const auto publishProviders=[&]{
        pthread_mutex_lock(&viewMutex);
        publishedProviders=providers;
        pthread_mutex_unlock(&viewMutex);
    };
    const auto publishLanguages=[&]{
        pthread_mutex_lock(&viewMutex);
        publishedLanguages=gameLanguages;
        pthread_mutex_unlock(&viewMutex);
    };
    publishProviders();
    publishLanguages();
    bool catalogLoaded=false,streamAttempted=false,skipCatalogRecovery=false;
    // The account's plan: read after the catalog, then every 10 minutes between sessions (play
    // time left changes); a failed read retries after a minute. Cleared with the catalog.
    opennow::Subscription subscription;
    std::uint64_t subscriptionDue=0;
    std::uint64_t streamGeneration=0;
    opennow::sessionFile::Saved retainedProfile;
    bool resumeAllowed=true,profileSaveFailed=false;
    // A session left running when OpenNOW was closed is being resumed: the launch screen says so
    // from the moment session.bin is found until that session ends.
    bool resuming=false;
    const auto retainProfile=[&] {
        const auto& session=cloud.session();
        if(!*session.id||(cloud.view().state!=CloudState::queued&&cloud.view().state!=CloudState::ready))return true;
        if(!*login.userId())return false;
        // session.bin does not store the button swap nor the touchpad click (both applied live from the saved
        // defaults) nor the engine (the record's classic flag picks the engine on resume), so ignore them here.
        auto retainedSettings=retainedProfile.settings;retainedSettings.swap_cross_circle=session.settings.swap_cross_circle;
        retainedSettings.touchpad_select=session.settings.touchpad_select;
        retainedSettings.engine=session.settings.engine;
        std::memcpy(retainedSettings.game_language,session.settings.game_language,sizeof(retainedSettings.game_language));
        if(!std::strcmp(retainedProfile.owner,login.userId())&&!std::strcmp(retainedProfile.sessionId,session.id)&&
           retainedSettings==session.settings&&retainedProfile.audioChannels==session.audioChannels&&retainedProfile.resumeAllowed==resumeAllowed&&retainedProfile.classic==session.classic)return true;
        return opennow::sessionFile::save(OPENNOW_SESSION_PATH,login.userId(),session,resumeAllowed)==0&&
            opennow::sessionFile::load(OPENNOW_SESSION_PATH,login.userId(),retainedProfile)==opennow::sessionFile::Status::loaded;
    };
    bool forwardPending=launchArgs.status==opennow::forwarder::LaunchArgsStatus::valid;
    char streamFailure[192]{};
    bool startFailed=false; // streamFailure is a stream that never started, not one that dropped
    // Auto engine: why classic was left for WebRTC, shown on the launch screen until WebRTC streams.
    char classicNotice[96]{};
    bool signOutCleanupFailed=false;
    opennow::ui::StreamStore store;
    pthread_mutex_lock(&viewMutex);const bool artworkStart=artworkWanted;pthread_mutex_unlock(&viewMutex);
    store.load(OPENNOW_SETTINGS_PATH,opennow::gpu::bestSettings(),artworkStart,opennow::gpu::settingsAvailable);
    cloud.setGameLanguage(store.defaults.game_language);
    bool regionApplied=false;
    int regionSaveError=0;
    unsigned regionAcknowledged=0;
    auto launchSettings=store.defaults;
    const auto recoverSession=[&](std::uint64_t now,bool savedOnly=false,const opennow::Game* requested=nullptr) {
        profileSaveFailed=false;
        if(!savedOnly) {
            // Recovery blocks while every region is checked; show the launch screen instead of the previous page.
            pthread_mutex_lock(&viewMutex);
            publishedCloud.state=CloudState::starting;if(requested)publishedCloud.current=*requested;
            std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"Checking for an existing cloud session...");
            pthread_mutex_unlock(&viewMutex);
        }
        opennow::Session retainedSession;
        const auto loadStatus=opennow::sessionFile::load(OPENNOW_SESSION_PATH,login.userId(),retainedProfile);
        const bool retained=loadStatus==opennow::sessionFile::Status::loaded;
#ifndef OPENNOW_HOST_PREVIEW
        // Startup resume diagnostics (media.log); the host preview has no media log.
        {
            static const char* const names[]={"missing","loaded","owner-mismatch","corrupt","unreadable"};
            char line[128];std::snprintf(line,sizeof(line),"RESUME check savedOnly=%d record=%s classic=%d resumeAllowed=%d",savedOnly?1:0,
                names[static_cast<unsigned>(loadStatus)],retained&&retainedProfile.classic?1:0,retained&&retainedProfile.resumeAllowed?1:0);
            opennow_media_note(line);
        }
#endif
        // A fresh login has no local session to resume. A global region outage
        // must not trap it in recovery; launch responses still enforce conflicts.
        if(savedOnly&&!retained)return;
        if(retained) {
            std::snprintf(retainedSession.id,sizeof(retainedSession.id),"%s",retainedProfile.sessionId);
            retainedSession.settings=retainedProfile.settings;retainedSession.audioChannels=retainedProfile.audioChannels;retainedSession.classic=retainedProfile.classic;
        }
        const auto result=cloud.recover(login.cloudToken(),id,now,store.defaults,audioCapacity,
            retained?&retainedSession:nullptr,!retained||retainedProfile.resumeAllowed,requested);
        resumeAllowed=!retained||std::strcmp(cloud.session().id,retainedSession.id)||retainedProfile.resumeAllowed;
        // The saved session came back (at startup or on a later retry): the launch screen tells it as a resume.
        if(retained&&*cloud.session().id&&!std::strcmp(cloud.session().id,retainedSession.id))resuming=true;
#ifndef OPENNOW_HOST_PREVIEW
        // Startup resume diagnostics (media.log); the host preview has no media log.
        {
            static const char* const names[]={"none","pending","conflict","failed"};
            const bool conflict=result==opennow::RecoveryResult::conflict;
            char line[352];std::snprintf(line,sizeof(line),"RESUME result=%s seat=%d classic=%d message=%.150s%s%s",names[static_cast<unsigned>(result)],
                *cloud.session().id?1:0,cloud.session().classic?1:0,cloud.view().message,conflict?" ":"",conflict?cloud.conflictInfo():"");
            opennow_media_note(line);
        }
#endif
        if(retained&&result==opennow::RecoveryResult::none){opennow::sessionFile::remove(OPENNOW_SESSION_PATH);retainedProfile={};}
        if(*cloud.session().id) {
            launchSettings=cloud.session().settings;
            pthread_mutex_lock(&viewMutex);publishedLaunch=launchSettings;pthread_mutex_unlock(&viewMutex);
        }
    };
    char rejected[128]{};
    bool rejectedNotEntitled=false; // rejected is a Classic-only entitlement refusal (status 18)
    opennow::Game rejectedGame{};
    pthread_mutex_lock(&viewMutex);publishedDefaults=store.defaults;publishedSettings=store.info;pthread_mutex_unlock(&viewMutex);
    unsigned publishTick=0;
    for (;;) {
        Request request;
        const int action=takeCommand(request);
        if(action==10||action==11||action==18) {
            skipCatalogRecovery=action==18;
            forwardPending=false;forwardLaunchMode.store(false);
            http.cancelled.store(false);
            refreshHttp.cancelled.store(true);
#ifndef OPENNOW_HOST_PREVIEW
            stream.stop();
            // Close, sign-out and stop end the queued session: its ad stops with it.
            queueAd.stop();
#endif
            streamAttempted=false;rejected[0]=0;rejectedNotEntitled=false;
            login.finishAsync(sceKernelGetProcessTime()/1000000);
            const bool hadSession=*cloud.session().id;
            const bool stopped=(action==11&&!hadSession)||cloud.stop(login.cloudToken(),id);
            if(hadSession&&stopped)signOutCleanupFailed=false;
            if((stopped||action==11)&&(hadSession||action==11)){opennow::sessionFile::remove(OPENNOW_SESSION_PATH);retainedProfile={};profileSaveFailed=false;}
            if(action==10) {
                // "Close, don't ask again" sets the choice just before this request: save it before leaving.
                pthread_mutex_lock(&viewMutex);const bool ask=closeConfirmWanted;pthread_mutex_unlock(&viewMutex);
                store.retry();store.confirmClose(OPENNOW_SETTINGS_PATH,ask);
                ps5::demo::requestStop();return nullptr;
            }
            if(stopped||action==11) {
                if(action==11&&hadSession&&!stopped)signOutCleanupFailed=true;
                if(action!=18){login.cancel();regionApplied=false;if(!providers.loaded)providersAttempted=false;}
                cloud.reset();catalogLoaded=false;streamFailure[0]=0;
            }
            refreshHttp.cancelled.store(false);
        }
        if (action==2) {
            forwardPending=false;forwardLaunchMode.store(false);
            http.cancelled.store(false);
#ifndef OPENNOW_HOST_PREVIEW
            stream.stop();
            queueAd.stop(); // Leave queue: the ad ends now, not after the DELETE below.
#endif
            streamAttempted=false;
            if(cloud.stop(login.cloudToken(),id)){opennow::sessionFile::remove(OPENNOW_SESSION_PATH);retainedProfile={};profileSaveFailed=false;}
        }
        if (action==1) {
            regionApplied=false;
            signOutCleanupFailed=false;
            http.cancelled.store(false);
            refreshHttp.cancelled.store(true);login.stopAsync();refreshHttp.cancelled.store(false);
            if(!*cloud.session().id) {cloud.reset();catalogLoaded=false;}
            streamAttempted=false;streamFailure[0]=0;
            const bool retained=*cloud.session().id;
            const char* targetId=retained?sessionProvider.idpId:*request.providerId?request.providerId:opennow::defaultProviderId;
            const char* targetName=retained?sessionProvider.name:*request.providerName?request.providerName:opennow::defaultProviderName;
            opennow::View v; v.state=State::requesting;
            std::snprintf(v.providerName,sizeof(v.providerName),"%s",targetName);
            std::snprintf(v.message,sizeof(v.message),"Contacting %s securely...",opennow::isDefaultProvider(targetId)?"NVIDIA":targetName); publish(v);
            if (!login.restore(id,sceKernelGetProcessTime()/1000000)) {
                cloud.setProvider(targetId);
                login.begin(id,sceKernelGetProcessTime()/1000000,targetId,targetName);
            } else {
                cloud.setProvider(login.providerId());
            }
        }
        if(action==16&&request.hasSettings){store.save(OPENNOW_SETTINGS_PATH,request.settings,opennow::gpu::settingsAvailable);cloud.setGameLanguage(store.defaults.game_language);}
        if(action==17){store.reset(OPENNOW_SETTINGS_PATH);cloud.setGameLanguage(store.defaults.game_language);}
        {
            pthread_mutex_lock(&viewMutex);const bool wanted=artworkWanted,ask=closeConfirmWanted;pthread_mutex_unlock(&viewMutex);
            store.artwork(OPENNOW_SETTINGS_PATH,wanted);
            store.confirmClose(OPENNOW_SETTINGS_PATH,ask);
        }
        const auto now=sceKernelGetProcessTime();
        login.tickAsync(now/1000000,opennow::Http::request,&refreshHttp);
        if(command.load()==18)continue;
        if(login.view().state==State::authenticated) {
            std::snprintf(sessionProvider.idpId,sizeof(sessionProvider.idpId),"%s",login.providerId());
            std::snprintf(sessionProvider.name,sizeof(sessionProvider.name),"%s",login.providerName());
            if(!regionApplied&&!*cloud.session().id) {
                cloud.setProvider(login.providerId());
                cloud.selectRegion(opennow::settingsFile::regionForProvider(store.saved,login.providerId()));
                regionApplied=true;
            }
            if(forwardPending) {
                forwardPending=false;
                launchSettings=store.defaults;
                const unsigned audioChannels=opennow::audio::requestedChannels(launchSettings.audio_mode,audioCapacity);
                pthread_mutex_lock(&viewMutex);
                publishedCloud.state=CloudState::starting;publishedLaunch=launchSettings;
                publishedAudio={audioCapacity,audioChannels,0,false};
                std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"Looking up forwarded game...");
                pthread_mutex_unlock(&viewMutex);
                cloud.launchId(launchArgs.appId,launchArgs.store,login.cloudToken(),id,now/1000000,launchSettings,audioChannels);
                streamAttempted=false;
            }
            if(!catalogLoaded&&!forwardLaunchMode.load()) {
                // A session record left by a closed app: show the resume screen now, not the library,
                // while the catalog loads and the saved session is looked up (several seconds).
                opennow::sessionFile::Saved pending;
                resuming=!skipCatalogRecovery&&!*cloud.session().id&&
                    opennow::sessionFile::load(OPENNOW_SESSION_PATH,login.userId(),pending)==opennow::sessionFile::Status::loaded;
                pthread_mutex_lock(&viewMutex);
                publishedLibrary.state=CloudState::loading;publishedCloud.state=CloudState::loading;
                if(resuming) {
                    publishedCloud.state=CloudState::starting;publishedCloud.resuming=true;publishedCloud.current={};
                    publishedCloud.queuePosition=publishedCloud.setupStep=-1;publishedCloud.launchError=false;
                    std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"Looking for the cloud session left running...");
                }
                pthread_mutex_unlock(&viewMutex);
                publish(login.view());
                subscription={};subscriptionDue=0;
                cloud.loadPage(CatalogSource::library,0,login.cloudToken(),id);
                pthread_mutex_lock(&viewMutex);publishedLibrary=cloud.library();pthread_mutex_unlock(&viewMutex);
                cloud.load(login.cloudToken(),id,"");
                catalogLoaded=true;
                if(!skipCatalogRecovery)recoverSession(now/1000000,true);
                skipCatalogRecovery=false;
                resuming=resuming&&*cloud.session().id;
            }
            if(catalogLoaded&&!*cloud.session().id&&now/1000000>=subscriptionDue) {
                const bool read=cloud.fetchSubscription(login.cloudToken(),id,login.userId(),subscription);
                subscriptionDue=now/1000000+(read?600:60);
            }
            if(action==5&&*request.gameId&&!*cloud.session().id) {
                // A store sync can reload the list after the press: launch that game, not its old position.
                const auto& list=request.source==1?cloud.library():cloud.view();
                request.index=-1;
                for(unsigned i=0;i<list.count;++i)if(!std::strcmp(list.games[i].id,request.gameId)){request.index=static_cast<int>(i);break;}
                if(request.index<0) {
                    streamFailure[0]=0;rejectedGame={};rejectedNotEntitled=false;
                    std::snprintf(rejected,sizeof(rejected),"the game list changed. Choose the game again");
                }
            }
            const auto chosen=action==5?store.launch(request.hasSettings,request.settings,opennow::gpu::settingsAvailable):std::optional<opennow::StreamSettings>{};
            if(action==5&&!*cloud.session().id&&request.index>=0&&!chosen) {
                streamFailure[0]=0;
                const auto& list=request.source==1?cloud.library():cloud.view();
                rejectedGame=static_cast<unsigned>(request.index)<list.count?list.games[request.index]:opennow::Game{};
                rejectedNotEntitled=false;std::snprintf(rejected,sizeof(rejected),"%s",opennow::ui::settingsProblem(request.settings,opennow::gpu::settingsAvailable(request.settings)));
                pthread_mutex_lock(&viewMutex);publishedLaunch=request.settings;pthread_mutex_unlock(&viewMutex);
            }
            if(action==5&&chosen&&!*cloud.session().id&&cloud.recoveryRequired()&&request.index>=0) {
                rejected[0]=0;rejectedNotEntitled=false;
                const auto& entries=request.source==1?cloud.library():cloud.view();
                if(static_cast<unsigned>(request.index)<entries.count)recoverSession(now/1000000,false,&entries.games[request.index]);
            }
            const bool idle=!*cloud.session().id;
            if(action==20) {
                regionAcknowledged=request.regionRequest;
                if(idle&&cloud.selectRegion(request.region)) {
                    regionSaveError=store.region(OPENNOW_SETTINGS_PATH,request.region,login.providerId());
                    if(regionSaveError)cloud.selectRegion(opennow::settingsFile::regionForProvider(store.saved,login.providerId()));
                    else cloud.refreshRegions(login.cloudToken(),id);
                } else regionSaveError=EBUSY;
            }
            if(action==21&&idle&&cloud.refreshRegions(login.cloudToken(),id))cloud.measureRegions(login.cloudToken(),id);
            bool probed=false;
            char fallback[160]{};
#ifndef OPENNOW_HOST_PREVIEW
            opennow::classic::ProbeTarget probeTarget;
            bool classicDebug=false,classicLaunch=false;
            if(action==5&&chosen&&idle&&!cloud.recoveryRequired()&&request.index>=0) {
#ifdef OPENNOW_CLASSIC_DEBUG
                classicDebug=classicProbeRequested(probeTarget);
#endif
                const char* skip=nullptr;
                classicLaunch=classicDebug||opennow::classic::targetFor(*chosen,probeTarget,skip,!opennow::isDefaultProvider(cloud.providerId()));
                if(classicLaunch&&!classicDebug&&probeTarget.hdr&&!acceptSettings(*chosen)) {
                    // The HDR decode/output path was not qualified on this console: ask for SDR 10-bit.
                    probeTarget.hdr=false;opennow_classic_note("CLASSIC-HDR not requested: HEVC Main10 HDR output is not qualified on this PS5 (SDR 10-bit)");
                }
                // Same channel request as the WebRTC launch (stereo while audioCapacity is 2).
                probeTarget.audioChannels=opennow::audio::requestedChannels(chosen->audio_mode,audioCapacity);
                if(!classicLaunch&&chosen->engine==opennow::StreamEngine::classic) {
                    // Classic only: say why instead of silently using WebRTC.
                    streamFailure[0]=0;
                    const auto& entries=request.source==1?cloud.library():cloud.view();
                    if(static_cast<unsigned>(request.index)<entries.count)rejectedGame=entries.games[request.index];
                    rejectedNotEntitled=false;std::snprintf(rejected,sizeof(rejected),"Classic engine: %s",skip?skip:"not available");
                    probed=true;
                } else if(!classicLaunch&&skip&&chosen->engine==opennow::StreamEngine::automatic) {
                    char line[160];std::snprintf(line,sizeof(line),"CLASSIC-STREAM not used: %s (WebRTC)",skip);opennow_classic_note(line);
                }
            }
            if(action==5)classicNotice[0]=0;
            // A classic seat recovered after a restart (session.bin version 2): the classic engine
            // streams it (no create, never WebRTC) and releases it at the end like a launch.
            opennow::StreamSettings resumeSettings{};
            const bool classicResume=!classicLaunch&&cloud.session().classic&&cloud.view().state==CloudState::queued;
            if(classicResume) {
                resumeSettings=cloud.session().settings;resumeSettings.engine=opennow::StreamEngine::classic;
                const char* skip=nullptr;
                classicLaunch=opennow::classic::targetFor(resumeSettings,probeTarget,skip);
                if(classicLaunch&&probeTarget.hdr&&!acceptSettings(resumeSettings)) {
                    probeTarget.hdr=false;opennow_classic_note("CLASSIC-HDR not requested: HEVC Main10 HDR output is not qualified on this PS5 (SDR 10-bit)");
                }
                probeTarget.audioChannels=cloud.session().audioChannels;
                if(!classicLaunch) {
                    char line[160];std::snprintf(line,sizeof(line),"CLASSIC-STREAM resume not possible: %s (seat kept)",skip?skip:"not available");opennow_classic_note(line);
                    cloud.classicEnded(false,"This classic session cannot be resumed on this console. Stop it to launch again");
                }
            }
            const opennow::StreamSettings* classicSettings=classicResume?&resumeSettings:chosen?&*chosen:nullptr;
            if(classicLaunch&&classicSettings) {
                streamFailure[0]=0;rejected[0]=0;rejectedNotEntitled=false;
                const auto& entries=request.source==1?cloud.library():cloud.view();
                const opennow::Game* game=classicResume?&cloud.view().current:static_cast<unsigned>(request.index)<entries.count?&entries.games[request.index]:nullptr;
                if(game) {
                    cloud.cancelLibrarySync();
                    rejectedGame=*game;
                    // Keep game settings: the same effective value as the WebRTC create request.
                    probeTarget.persistGameSettings=classicSettings->persist_game_settings&&rejectedGame.supportsPersistence;
                    opennow::setGameLanguage(probeTarget.gameLanguage,classicResume?store.defaults.game_language:classicSettings->game_language);
                    const bool play=probeTarget.play;
                    opennow_classic_log_begin();classicRumbleLogs=0;
                    pthread_mutex_lock(&viewMutex);rumbleStats.reset();pthread_mutex_unlock(&viewMutex);
                    {
                        char line[256];
                        std::snprintf(line,sizeof(line),"CLASSIC-STREAM session start engine=%s target=%dx%d@%d %s%s bitrate=%dkbps audio=%uch language=%s%s",
                            opennow::ui::engineName(classicSettings->engine),probeTarget.width,probeTarget.height,probeTarget.fps,probeTarget.h264?"h264":probeTarget.tenBit?"hevc-main10":"hevc",
                            probeTarget.hdr?" hdr":" sdr",probeTarget.bitrateKbps,probeTarget.audioChannels,opennow::effectiveGameLanguage(probeTarget.gameLanguage),
                            classicResume?" (resume)":classicDebug?" (debug probe)":"");
                        opennow_classic_note(line);
                    }
                    pthread_mutex_lock(&viewMutex);publishedCloud.current=rejectedGame;publishedCloud.launchError=false;pthread_mutex_unlock(&viewMutex);
                    {
                        char line[sizeof(publishedCloud.message)];
                        if(classicResume)std::snprintf(line,sizeof(line),"Classic stream: resuming your cloud session...");
                        else std::snprintf(line,sizeof(line),"%s: asking NVIDIA for %dx%d@%d%s...",play?"Classic stream":"Classic probe",probeTarget.width,probeTarget.height,probeTarget.fps,probeTarget.hdr?" HDR":"");
                        classicStageReset(line);
                    }
                    char origin[512]{};
                    opennow::classic::Result result;bool ran=false;
                    // session.bin: written by classicSeatRecord as soon as a playable seat is created.
                    ClassicSeatRecord seatRecord{login.userId(),*classicSettings,probeTarget.audioChannels,false};
                    classicAudioChannels=probeTarget.audioChannels;
                    pthread_mutex_lock(&viewMutex);publishedAudio={audioCapacity,probeTarget.audioChannels,0,false};pthread_mutex_unlock(&viewMutex);
                    // HDR not qualified here: the seat streams SDR 10-bit, and that is the profile a resume asks for.
                    if(!probeTarget.hdr&&seatRecord.settings.mode==opennow::VideoMode::hevcMain10HdrHardware)seatRecord.settings.mode=opennow::VideoMode::hevcMain10SdrHardware;
                    if(classicResume||cloud.allocationOrigin(login.cloudToken(),id,origin,sizeof(origin))) {
                        {
                            // The regional endpoint is known now (allocation or recovery): show it while the seat starts.
                            const auto& network=cloud.network();
                            pthread_mutex_lock(&viewMutex);
                            std::snprintf(publishedNetwork.endpoint,sizeof(publishedNetwork.endpoint),"%s",classicResume?cloud.controlBase():network.endpoint);publishedNetwork.server[0]=0; // resume: the region recovery found the seat in
                            pthread_mutex_unlock(&viewMutex);
                        }
                        opennow::classic::Environment env;
                        env.request=opennow::Http::requestNative;env.context=&http;env.trust=opennow::Http::allowCloudEndpoint;
                        env.note=classicProbeNote;env.sleep=classicProbeSleep;env.verbose=classicVerbose;
                        ClassicRtspSocket rtspSocket;
                        env.rtsp={&rtspSocket,classicRtspOpen,classicRtspSend,classicRtspReceive,classicRtspClose,classicRtspPing};
                        ClassicPlay classicPlay;
                        if(probeTarget.stream) {
                            env.level=3;env.streamMs=75000;
                            env.udp={nullptr,classicUdpOpen,classicUdpPort,classicUdpRoute,classicUdpSend,classicUdpReceive,classicUdpClose,classicUdpResolve};
                            env.sink={nullptr,classicSinkStart,classicSinkFrame,classicSinkStats,classicSinkStop};
                            env.clock=classicClock;
                        }
                        if(play) {
                            // Until the user quits; a queue may take a while (up to 30 min of polls).
                            env.level=4;env.streamMs=0;env.stallMs=15000;env.maxPolls=900;
                            env.sink={nullptr,classicSinkStart,classicSinkFrame,classicSinkStats,classicSinkStop,classicSinkAudioStart,classicSinkAudio};
                            classicPlay.settings={classicSettings->controller_left_deadzone,classicSettings->controller_right_deadzone,classicSettings->mouse_sensitivity,store.defaults.swap_cross_circle};
                            env.session={&classicPlay,classicQuitRequested,classicInputReady,classicCollectInput,classicControl,classicStats,classicSonyMode,classicCollectSony,classicSonyRumble};
                            pthread_mutex_lock(&viewMutex);publishedStats[0]=0;publishedLevels[0]=0;pthread_mutex_unlock(&viewMutex);
                            env.cancelled=classicQuitRequested;env.progress=classicProgress;env.stage=classicStage;
                            env.seatRecord=classicSeatRecord;env.seatContext=&seatRecord;
                            env.server=classicServer;
                            pthread_mutex_lock(&viewMutex);publishedLaunch=*classicSettings;pthread_mutex_unlock(&viewMutex);
                        }
                        if(classicResume) {
                            char seat[sizeof(opennow::Session{}.id)];std::snprintf(seat,sizeof(seat),"%s",cloud.session().id);
                            result=opennow::classic::resume(env,cloud.controlBase(),cloud.keyboardLayout(),login.cloudToken(),id,seat,rejectedGame,probeTarget);
                        } else result=opennow::classic::run(env,origin,cloud.keyboardLayout(),login.cloudToken(),id,rejectedGame,probeTarget);
                        ran=true;
                        classicHdrResult(result);
                        // A resumed seat keeps its profile: no SDR retry (it would allocate a new seat).
                        if(play&&!classicDebug&&!classicResume&&result.hdrAnnounced&&!result.pictureShown()&&!result.userQuit&&!result.conflict&&!result.seatHeld()) {
                            // The HDR attempt never showed a frame (the seat may refuse an HDR ANNOUNCE):
                            // keep the classic stream, once more in SDR 10-bit, before any WebRTC fallback.
                            char line[200];std::snprintf(line,sizeof(line),"CLASSIC-HDR attempt ended before the first frame (%.120s): retrying classic in SDR 10-bit",*result.reason?result.reason:result.message);
                            opennow_classic_note(line);
                            probeTarget.hdr=false;
                            // The first seat is released: its record must not outlive it if the retry records nothing.
                            if(seatRecord.saved)seatRecord.saved=opennow::sessionFile::remove(OPENNOW_SESSION_PATH)!=0; // failed: the final cleanup tries again
                            // session.bin then records the SDR 10-bit profile that this retry streams (a resume has no SDR retry).
                            if(seatRecord.settings.mode==opennow::VideoMode::hevcMain10HdrHardware)seatRecord.settings.mode=opennow::VideoMode::hevcMain10SdrHardware;
                            classicStageReset("Classic stream: HDR unavailable, asking for SDR...");
                            result=opennow::classic::run(env,origin,cloud.keyboardLayout(),login.cloudToken(),id,rejectedGame,probeTarget);
                        }
                        {
                            // After the optional SDR retry, so the total covers the session that played.
                            char line[200];
                            pthread_mutex_lock(&viewMutex);rumbleStats.total(line,sizeof(line));pthread_mutex_unlock(&viewMutex);
                            opennow_classic_note(line);
                        }
                    }
                    // Released: the classic record goes (a resumed seat also leaves Cloud). Still held
                    // (DELETE failed): the record stays, so the next start or a retry can resume it.
                    const bool released=ran&&(classicResume?result.released:!result.seatHeld()); // a recovered seat goes only on a confirmed DELETE
                    if(classicResume)cloud.classicEnded(released);
                    if(released&&(seatRecord.saved||classicResume)){opennow::sessionFile::remove(OPENNOW_SESSION_PATH);retainedProfile={};}
                    const char* why=ran?(*result.reason?result.reason:result.message):cloud.allocationError();
                    if(ran&&result.userQuit)opennow_classic_note("CLASSIC-STREAM session ended by the user");
                    else if(ran&&result.seatHeld()&&!result.pictureShown()) {
                        // DELETE failed: a replacement (SDR retry, WebRTC) would meet the seat still held.
                        rejectedNotEntitled=false;std::snprintf(rejected,sizeof(rejected),"Classic stream: %.70s (the cloud seat was not released; try again shortly)",why);
                        char line[224];std::snprintf(line,sizeof(line),"CLASSIC-STREAM session not started, seat not released (no fallback): %.150s",why);opennow_classic_note(line);
                    } else if(!classicDebug&&!classicResume&&classicSettings->engine==opennow::StreamEngine::automatic&&!(ran&&result.pictureShown())) {
                        // Nothing was shown yet and the seat is released: start the same game on WebRTC.
                        std::snprintf(fallback,sizeof(fallback),"Classic stream unavailable (%.100s). Starting WebRTC...",why);
                        std::snprintf(classicNotice,sizeof(classicNotice),"%.95s",why);
                        char line[224];std::snprintf(line,sizeof(line),"CLASSIC-STREAM fallback to WebRTC: %.160s",why);opennow_classic_note(line);
                    } else if(ran&&result.pictureShown()&&play) {
                        // The game was on screen: show it as an ended stream, not a failed launch.
                        std::snprintf(streamFailure,sizeof(streamFailure),"Classic stream ended: %.150s",why);startFailed=false;
                        char line[224];std::snprintf(line,sizeof(line),"CLASSIC-STREAM session ended: %.180s",why);opennow_classic_note(line);
                    } else {
                        rejectedNotEntitled=false;std::snprintf(rejected,sizeof(rejected),"%s: %.100s",classicDebug&&!play?"classic probe":"Classic stream",why);
                        rejectedNotEntitled=ran&&result.notEntitled;
                        char line[224];std::snprintf(line,sizeof(line),"CLASSIC-STREAM session not started: %.180s",why);opennow_classic_note(line);
                    }
                }
                probed=!*fallback;
            }
#endif
            if(action==5&&!probed&&chosen&&idle&&!cloud.recoveryRequired()&&request.index>=0) {
                streamFailure[0]=0;rejected[0]=0;rejectedNotEntitled=false;
                    resumeAllowed=true;profileSaveFailed=false;
                    launchSettings=*chosen;
                    pthread_mutex_lock(&viewMutex);
                    publishedCloud.state=CloudState::starting;publishedLaunch=launchSettings;
                    std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"%s",*fallback?fallback:"Starting cloud session...");
                    pthread_mutex_unlock(&viewMutex);
                    const unsigned audioChannels=opennow::audio::requestedChannels(launchSettings.audio_mode,audioCapacity);
                    pthread_mutex_lock(&viewMutex);publishedAudio={audioCapacity,audioChannels,0,false};pthread_mutex_unlock(&viewMutex);
                    cloud.launchEntry(request.source==1?CatalogSource::library:CatalogSource::browse,static_cast<unsigned>(request.index),
                                      login.cloudToken(),id,now/1000000,launchSettings,audioChannels);
                    streamAttempted=false;
                    if(request.source==1&&cloud.library().state==CloudState::failed) {
                        // launchEntry() starts nothing from a failed list, as a background refresh can leave it: say so.
                        rejectedGame={};std::snprintf(rejected,sizeof(rejected),"the library refresh failed. Refresh the library and try again");
                    }
            }
            if((action==6||action==7)&&idle){streamFailure[0]=0;cloud.loadPage(CatalogSource::browse,request.index>0?static_cast<unsigned>(request.index):0,login.cloudToken(),id,request.direction);}
            if(action==12&&idle)cloud.loadPage(CatalogSource::library,request.index>0?static_cast<unsigned>(request.index):0,login.cloudToken(),id,request.direction);
            if(action==24&&idle) {
                pthread_mutex_lock(&viewMutex);
                publishedLibrarySync.stage=opennow::LibrarySyncStage::checking;
                publishedLibrarySync.active=true;
                publishedLibrarySync.total=publishedLibrarySync.completed=publishedLibrarySync.failed=0;
                std::snprintf(publishedLibrarySync.message,sizeof(publishedLibrarySync.message),"Checking linked stores\xE2\x80\xA6");
                ++publishedLibrarySync.revision;
                pthread_mutex_unlock(&viewMutex);
                cloud.syncLibrary(login.cloudToken(),id,now/1000000,request.index>0?static_cast<unsigned>(request.index):0);
            }
            if(action==15&&idle) {
                streamFailure[0]=0;rejected[0]=0;rejectedNotEntitled=false;
                if(cloud.recoveryRequired())recoverSession(now/1000000);
                else cloud.dismissLaunchError();
            }
            if(action==23&&!idle&&*streamFailure) {
                // The stream ended but the cloud session is still held: reconnect to it as after a restart.
                streamFailure[0]=0;streamAttempted=false;
                recoverSession(now/1000000);
            }
            if(action==19&&idle) {
                streamFailure[0]=0;rejected[0]=0;rejectedNotEntitled=false;
                cloud.dismissLaunchError();
            }
            if(action==8&&idle){
                streamFailure[0]=0;
                char search[128];
                pthread_mutex_lock(&viewMutex);std::memcpy(search,pendingSearch,sizeof(search));pthread_mutex_unlock(&viewMutex);
                cloud.load(login.cloudToken(),id,search,false);
            }
            if(const int pending=command.load();pending==2||pending==10||pending==11||pending==18)continue;
            cloud.tick(login.cloudToken(),id,now/1000000);
            // A waiting command goes first, and the requests above may have taken a while.
            if(!command.load())cloud.tickLibrarySync(login.cloudToken(),id,sceKernelGetProcessTime()/1000000);
#ifndef OPENNOW_HOST_PREVIEW
            {
                static unsigned lastLoggedSyncRevision=0;
                const auto& sync=cloud.librarySync();
                if(sync.revision!=lastLoggedSyncRevision) {
                    lastLoggedSyncRevision=sync.revision;
                    if(sync.stage!=opennow::LibrarySyncStage::idle) {
                        char note[224];
                        std::snprintf(note,sizeof(note),"LIBRARY-SYNC stage=%d total=%u done=%u fail=%u msg=%s",
                            static_cast<int>(sync.stage),sync.total,sync.completed,sync.failed,sync.message);
                        opennow_media_note(note);
                    }
                }
            }
#endif
#ifndef OPENNOW_HOST_PREVIEW
            {
                // Free-tier queue ads: play the one NVIDIA lists, report what really happened to it.
                static opennow::ad::PlayerEvent unsent;static bool hasUnsent=false;static unsigned attempts=0;static std::uint64_t retryAt=0;
                const auto& ad=cloud.queueAd();
                const bool queued=cloud.view().state==CloudState::queued&&*cloud.session().id&&!cloud.session().classic;
                if(!queued||!*ad.id){if(*queueAd.adId())queueAd.stop();if(!queued)hasUnsent=false;}
                else if(std::strcmp(queueAd.adId(),ad.id))queueAd.start(ad);
                if(!hasUnsent&&queueAd.takeEvent(unsent)){hasUnsent=true;attempts=0;retryAt=0;queueAd.fireTrackers(unsent.action);}
                if(hasUnsent&&queued&&now>=retryAt) {
                    const bool sent=cloud.reportAd(unsent.adId,unsent.action,unsent.watchedMs,unsent.reason,login.cloudToken(),id);
                    char note[96];std::snprintf(note,sizeof(note),"AD report action=%d watched=%ums accepted=%d",static_cast<int>(unsent.action),unsent.watchedMs,sent?1:0);
                    opennow_media_note(note);
                    // A refused report is retried a few times; the queue state comes from the next poll either way.
                    if(sent||++attempts>=4)hasUnsent=false;else retryAt=now+2000000ull*attempts;
                }
            }
#endif
            if(const int pending=command.load();pending==2||pending==10||pending==11||pending==18)continue;
            if(!profileSaveFailed&&!retainProfile()) {
                profileSaveFailed=true;streamAttempted=true;startFailed=true;
                std::snprintf(streamFailure,sizeof(streamFailure),"Could not save the session resume profile");
            }
#ifndef OPENNOW_HOST_PREVIEW
            if(cloud.view().state==CloudState::ready&&!streamAttempted) {
                {
                    // What OpenNOW asked for and what the cloud service granted: a
                    // lower accepted size comes from the service (plan, seat or game).
                    const auto& requested=launchSettings;const auto& accepted=cloud.session().settings;
                    char note[160];
                    std::snprintf(note,sizeof(note),"STREAM requested=%dx%d@%d %s %dkbps accepted=%dx%d@%d %s %dkbps",
                                  requested.width,requested.height,requested.fps,requested.hdr()?"HDR":"SDR",requested.bitrate_kbps,
                                  accepted.width,accepted.height,accepted.fps,accepted.hdr()?"HDR":"SDR",accepted.bitrate_kbps);
                    opennow_media_note(note);
                }
                launchSettings=cloud.session().settings;
                pthread_mutex_lock(&viewMutex);publishedLaunch=launchSettings;pthread_mutex_unlock(&viewMutex);
                streamAttempted=true;startFailed=true;
                if(!acceptSettings(launchSettings))std::snprintf(streamFailure,sizeof(streamFailure),"The accepted session profile is not qualified for this PS5");
                else {++streamGeneration;inputQueue.clear();stream.start(cloud.session(),id);}
            }
#endif
        }
#ifndef OPENNOW_HOST_PREVIEW
        if(stream.active()) {
            stream.tick(now);PS5_PadData padState{};pthread_mutex_lock(&viewMutex);padState=publishedPad;pthread_mutex_unlock(&viewMutex);
            stream.setSwapCrossCircle(store.defaults.swap_cross_circle);stream.input(padState,now);stream.events(inputQueue,now);
        }
        if(stream.failed()) {
            std::snprintf(streamFailure,sizeof(streamFailure),"%s",stream.status());
            startFailed=!stream.answered();
            const auto termination=stream.serverTermination();
            stream.stop();
            if(termination.present&&termination.resumable==false) {
                resumeAllowed=false;retainProfile();
                if(cloud.stop(login.cloudToken(),id)){opennow::sessionFile::remove(OPENNOW_SESSION_PATH);retainedProfile={};}
            }
        }
#endif
        if(!*cloud.session().id)resuming=false;
        pthread_mutex_lock(&viewMutex);
        if(!publishedStream||++publishTick%50==0){publishedCloud=cloud.view();publishedLibrary=cloud.library();}
        else {
            publishedCloud.state=cloud.view().state;publishedCloud.queuePosition=cloud.view().queuePosition;
            publishedCloud.setupStep=cloud.view().setupStep;std::memcpy(publishedCloud.message,cloud.view().message,sizeof(publishedCloud.message));
        }
        publishedLibrarySync=cloud.librarySync();
        publishedCloud.resuming=resuming;
        publishedDefaults=store.defaults;publishedSettings=store.info;
        publishedNetwork=cloud.network();publishedNetwork.saveError=regionSaveError;
        publishedNetwork.selectionRequest=regionAcknowledged;
        publishedSubscription=login.view().state==State::authenticated?subscription:opennow::Subscription{};
#ifndef OPENNOW_HOST_PREVIEW
        if(stream.active()){publishedAudio.negotiated=media.audioChannels.load();publishedAudio.fallback=media.audioStereoFallbacks.load()>0;}
#endif
        if(*rejected)rejectLaunch(publishedCloud,rejected,rejectedGame,rejectedNotEntitled);
        if(*classicNotice&&(publishedCloud.state==CloudState::starting||publishedCloud.state==CloudState::queued||publishedCloud.state==CloudState::ready)) {
            char line[sizeof(publishedCloud.message)];
            std::snprintf(line,sizeof(line),"WebRTC fallback (classic: %.80s) | %.100s",classicNotice,publishedCloud.message);
            std::memcpy(publishedCloud.message,line,sizeof(line));
        }
        publishedSession=*cloud.session().id!=0;
        publishedSessionProvider=publishedSession?sessionProvider:opennow::ProviderEntry{};
        publishedStreamFailure=*streamFailure!=0;publishedStartFailure=publishedStreamFailure&&startFailed;
        if(*streamFailure) {
            if(publishedSession){publishedCloud.state=CloudState::failed;std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"%.150s | Session retained",streamFailure);}
            else std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"%s",streamFailure);
        }
#ifndef OPENNOW_HOST_PREVIEW
        publishedStream=stream.active();
        publishedInputReady=stream.inputReady();
        publishedStreamGeneration=streamGeneration;
        opennow::Rumble rumble;
        if(stream.takeRumble(rumble))publishedRumble={rumble,now,publishedRumble.revision+1,streamGeneration};
        if(stream.active()) {
            std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"%s",stream.status());
            std::snprintf(publishedStats,sizeof(publishedStats),"WEBRTC %dx%d %s%s %d fps \xC2\xB7 %s",launchSettings.width,launchSettings.height,
                launchSettings.tenBit()?"HEVC":"H.264",launchSettings.hdr()?" HDR":"",launchSettings.fps,stream.status());
            const auto& timer=stream.sessionTimer();
            if(timer.active) {
                const auto elapsed=now>=timer.receivedAt?(now-timer.receivedAt)/1000000:0;
                const auto left=elapsed<timer.secondsLeft?timer.secondsLeft-elapsed:0;
                std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"Idle warning: move a control within %llu seconds",static_cast<unsigned long long>(left));
            }
        }
#endif
        pthread_mutex_unlock(&viewMutex);
        // A cancellation during a blocking request must win over its response.
        if (command.load()==2||command.load()==10||command.load()==11||command.load()==18) continue;
        auto view=login.view();
        if(signOutCleanupFailed&&view.state==State::cancelled)
            std::snprintf(view.message,sizeof(view.message),"%s The cloud session may still be running; end it from another client.",
                view.canSignOut?"Could not remove saved login. Try signing out again.":"Signed out.");
        if(forwardLaunchMode.load()) {
            if(launchArgs.status==opennow::forwarder::LaunchArgsStatus::invalid) {
                view.state=State::failed;
                std::snprintf(view.message,sizeof(view.message),"Invalid forwarder arguments. Press CIRCLE for the normal launcher");
            } else if(view.state==State::idle)std::snprintf(view.message,sizeof(view.message),"Sign in to launch this game. CIRCLE for the normal launcher");
        }
        publish(view);
        const auto loginState=login.view().state;
        const bool onSignInIdle=loginState!=State::authenticated&&loginState!=State::waiting&&loginState!=State::requesting;
        if((action==22||(!providersAttempted&&!forwardLaunchMode.load()))&&onSignInIdle) {
            // Blocks this thread, so the sign-in screen is published first and Sign in cancels it.
            // A cancelled discovery runs again the next time the sign-in screen is idle.
            providers.loading=true;publishProviders();
            if(!command.load()) {
                cloud.fetchProviders(providers);
                providersAttempted=!http.cancelled.load();
                if(!providersAttempted)providers.error[0]=0;
            }
            providers.loading=false;publishProviders();
        }
        // Only once signed in: Settings is not reachable before, and Sign in must not wait for this request.
        const bool langIdle=loginState==State::authenticated&&!*cloud.session().id&&!publishedStream;
        if((action==25||(!languagesAttempted&&!forwardLaunchMode.load()))&&langIdle) {
            gameLanguages.loading=true;publishLanguages();
            if(!command.load()) {
                cloud.fetchGameLanguages(gameLanguages);
                languagesAttempted=!http.cancelled.load();
                if(!languagesAttempted)gameLanguages.error[0]=0;
            }
            gameLanguages.loading=false;publishLanguages();
        }
        sceKernelUsleep(publishedStream?2000:100000);
    }
}

Browser& browserFor(Section s) noexcept {return browsers[s==Section::library?0:1];}
void syncBrowser(Section s,const opennow::CloudView& view) noexcept {
    Browser& b=browserFor(s);
    if(view.revision!=b.revision) {
        b.revision=view.revision;
        unsigned next=0;
        if(b.target==2&&view.count)next=view.count-1;
        else if(b.target==0&&*b.id)
            for(unsigned i=0;i<view.count;++i)if(!std::strcmp(view.games[i].id,b.id)){next=i;break;}
        b.focus=next;b.target=0;b.pending=-1;
        // A background refresh keeps the details of a game that is still listed.
        if(detailOpen&&detailSection==s&&(b.focus>=view.count||std::strcmp(view.games[b.focus].id,b.id)))detailOpen=false;
    }
    if(view.count&&b.focus>=view.count)b.focus=view.count-1;
    if(view.count)std::snprintf(b.id,sizeof(b.id),"%s",view.games[b.focus].id);
}
void requestPage(Section s,unsigned page,int target,int direction=1) noexcept {
    Browser& b=browserFor(s);
    b.target=target;b.pending=static_cast<int>(page);
    submit(s==Section::library?12:7,{static_cast<int>(page),-1,direction});
}
void requestLibrarySync(unsigned page) noexcept {
    Browser& b=browserFor(Section::library);
    b.target=0;b.pending=static_cast<int>(page);
    submit(24,{static_cast<int>(page),-1,1});
}
void launchFocused(Section s,const opennow::Game& game,const opennow::StreamSettings& settings) noexcept {
    lastLaunch={static_cast<int>(browserFor(s).focus),s==Section::library?1:0,1,true,settings};
    std::snprintf(lastLaunch.gameId,sizeof(lastLaunch.gameId),"%s",game.id);
    hasLastLaunch=true;
    submit(5,lastLaunch);
    detailOpen=false;
}
void proposeDraft(const opennow::StreamSettings& next) noexcept {
    if(opennow::ui::needsFixedNetwork(next)&&!opennow::ui::needsFixedNetwork(draft)) {
        proposal=next;proposal.network=opennow::NetworkPolicy::fixed;confirmFixed=true;
        return;
    }
    draft=next;
}
void draftCommands(unsigned pressed) noexcept {
    if(pressed&PS5_PAD_BUTTON_SQUARE){draft=publishedDefaults;adjusted=0;}
    if((pressed&PS5_PAD_BUTTON_OPTIONS)&&opennow::ui::changedRows(draft,publishedDefaults)&&!opennow::ui::settingsProblem(draft,acceptSettings(draft),opennow::ui::planCheck(draft,publishedDefaults)))
        submit(16,{-1,-1,1,true,draft});
}
void editStream(unsigned pressed,const opennow::ui::StreamCaps& caps) noexcept {
    using opennow::ui::StreamRow;
    const auto row=static_cast<StreamRow>(settingsRow);
    const int direction=(pressed&PS5_PAD_BUTTON_RIGHT)?1:(pressed&PS5_PAD_BUTTON_LEFT)?-1:0;
    const int common=(pressed&PS5_PAD_BUTTON_R1)?1:(pressed&PS5_PAD_BUTTON_L1)?-1:0;
    const auto before=draft;
    if(direction&&row==StreamRow::preset) {
        StreamProfile presets[static_cast<unsigned>(StreamProfile::count)];
        const unsigned count=opennow::ui::qualifiedPresets(presets,static_cast<unsigned>(StreamProfile::count),offeredSettings);
        int at=-1;
        for(unsigned i=0;i<count;++i)if(opennow::ui::presetFor(presets[i],draft)==draft)at=static_cast<int>(i);
        const int next=at<0?(direction>0?0:static_cast<int>(count)-1):std::clamp(at+direction,0,static_cast<int>(count)-1);
        if(count)proposeDraft(opennow::ui::presetFor(presets[next],draft));
    }
    if(direction&&row==StreamRow::decoding)proposeDraft(opennow::ui::withHardware(draft,direction<0,caps));
    if(direction&&row==StreamRow::codec)proposeDraft(opennow::ui::withHevc(draft,direction>0,caps));
    if(direction&&row==StreamRow::hdr)draft=opennow::ui::withHdr(draft,direction>0,caps);
    if(direction&&row==StreamRow::engine)draft=opennow::ui::stepEngine(draft,direction);
    if(direction&&(row==StreamRow::fps||row==StreamRow::bitrate))draft=opennow::ui::stepValue(draft,row,direction);
    if((direction&&row==StreamRow::resolution)||(common&&(row==StreamRow::resolution||row==StreamRow::fps||row==StreamRow::bitrate)))
        draft=opennow::ui::stepCommon(draft,row,direction?direction:common);
    if(pressed&PS5_PAD_BUTTON_CROSS) {
        if(row==StreamRow::reset)submit(17,{});
        else numberEdit=opennow::ui::beginEdit(row,draft);
    }
    draftCommands(pressed);
    if(draft==before)return;
    adjusted=row==StreamRow::decoding&&!draft.hardware()?opennow::ui::rowCount(opennow::ui::changedRows(before,draft)&~opennow::ui::rowBit(StreamRow::decoding)):0;
}
void editField(unsigned pressed) noexcept {
    auto& e=numberEdit;
    if((pressed&PS5_PAD_BUTTON_LEFT)&&e.cursor>0)--e.cursor;
    if((pressed&PS5_PAD_BUTTON_RIGHT)&&e.cursor+1<e.length)++e.cursor;
    if(pressed&PS5_PAD_BUTTON_UP)opennow::ui::changeDigit(e,1);
    if(pressed&PS5_PAD_BUTTON_DOWN)opennow::ui::changeDigit(e,-1);
    if(pressed&(PS5_PAD_BUTTON_L1|PS5_PAD_BUTTON_R1))
        opennow::ui::setEdit(e,opennow::ui::stepCommon(opennow::ui::applyEdit(e,draft),e.row,(pressed&PS5_PAD_BUTTON_R1)?1:-1));
    if(pressed&PS5_PAD_BUTTON_CROSS) {
        const auto candidate=opennow::ui::applyEdit(e,draft);
        if(opennow::validateSettings(candidate)==opennow::SettingsError::none){if(!(candidate==draft))adjusted=0;draft=candidate;e={};}
    }
    if(pressed&PS5_PAD_BUTTON_CIRCLE)e={};
}

// Settings > Controller > Test vibration: a full-strength pulse through the same
// scePadSetVibration path (and vibration mode) as game rumble; draw() ends it after 500 ms.
void testVibration(std::uint64_t now) noexcept {
    const PS5_PadVibration strong{255,255};
    const int rc=scePadSetVibration(pad,&strong);
    if(rc>=0)padMotors=strong;
    vibrationTestUntil=now+500000;
    if(rc<0)std::snprintf(vibrationTestStatus,sizeof(vibrationTestStatus),"The controller refused the pulse (error 0x%08x).",static_cast<unsigned>(rc));
    else vibrationTestStatus[0]=0;
}

bool draw(ps5::demo::Canvas& c) noexcept {
    if (pad<0) {
        int user=-1;
        if (sceUserServiceGetInitialUser(&user)==0) pad=scePadOpen(user,0,0,nullptr);
        if (pad>=0) {
            padVibrationMode=3;padVibrationModeResult=padVibrationFirstResult=scePadSetVibrationMode(pad,3);
            if(padVibrationModeResult!=0){padVibrationMode=2;padVibrationModeResult=scePadSetVibrationMode(pad,2);}
        }
    }
    PS5_PadData data{};
    unsigned pressed=0;
    if (pad>=0 && scePadReadState(pad,&data)==0 && data.connected) {
        pressed=data.buttons & ~lastButtons; lastButtons=data.buttons;
    } else {lastButtons=0;data=PS5_PadData{};}
    static opennow::View v;
    static opennow::CloudView cv,lv;
    bool streaming=false,inputReady=false,sessionOwned=false,streamFailed=false,startFailed=false,askBeforeClose=true;
    // Changes the shared preference and this frame's copy, so the frame drawn after the press shows it.
    const auto setAskBeforeClose=[&askBeforeClose](bool ask){pthread_mutex_lock(&viewMutex);closeConfirmWanted=ask;pthread_mutex_unlock(&viewMutex);askBeforeClose=ask;};
    opennow::RumbleNotice rumbleNotice;
    std::uint64_t rumbleSession=0;
    opennow::StreamSettings defaults,launch;opennow::ui::SettingsInfo settings;opennow::ui::AudioInfo audio;
    static opennow::NetworkView network;
    static opennow::ProviderView providers;
    static opennow::GameLanguageView languages;
    static char stats[sizeof(publishedStats)];
    static char levels[sizeof(publishedLevels)];
    unsigned cancelledRegion=0;
    static opennow::ui::HomeTile tile;
    static char tileStep[96];
    pthread_mutex_lock(&viewMutex);
    tile=publishedTile;
    std::snprintf(tileStep,sizeof(tileStep),"%s",tile.step);
    tile.step=tileStep;
    v=published;cv=publishedCloud;lv=publishedLibrary;streaming=publishedStream;inputReady=publishedInputReady;sessionOwned=publishedSession;
    streamFailed=publishedStreamFailure;startFailed=publishedStartFailure;defaults=publishedDefaults;launch=publishedLaunch;settings=publishedSettings;audio=publishedAudio;
    network=publishedNetwork;providers=publishedProviders;languages=publishedLanguages;askBeforeClose=closeConfirmWanted;
    opennow::ui::plan=publishedSubscription;
    const bool statsChanged=std::memcmp(stats,publishedStats,sizeof(stats))!=0||std::memcmp(levels,publishedLevels,sizeof(levels))!=0;
    std::memcpy(stats,publishedStats,sizeof(stats));std::memcpy(levels,publishedLevels,sizeof(levels));
    cancelledRegion=supersededRegion;
    rumbleNotice=publishedRumble;rumbleSession=publishedStreamGeneration;
    const auto sessionProvider=publishedSessionProvider;
    static ReportState report;static char reportNotice[sizeof(ReportNotice::text)];
    static opennow::LibrarySyncView librarySync;
    librarySync=publishedLibrarySync;
    report=publishedReport;std::snprintf(reportNotice,sizeof(reportNotice),"%s",publishedNoticeCount?publishedNotices[0].text:"");
    pthread_mutex_unlock(&viewMutex);
    if(providers.count==0)providers=opennow::defaultProviderView();
    if(selectedProviderIndex>=providers.count)selectedProviderIndex=0;
    providers.selected=selectedProviderIndex;
    opennow::lockProvider(providers,sessionProvider);
    if(v.state!=State::authenticated||streaming||sessionOwned)regionPending=false;
    if(regionPending&&(network.selectionRequest==regionSequence||cancelledRegion==regionSequence))regionPending=false;
    if(regionPending) {
        std::snprintf(network.preferred,sizeof(network.preferred),"%s",pendingRegion);
        network.saving=true;network.saveError=0;network.error[0]=0;
    }
    if(settings.revision!=draftRevision){draft=defaults;draftRevision=settings.revision;adjusted=0;numberEdit={};confirmFixed=false;}
    const auto caps=streamCaps();
    opennow::StreamSettings choices[1+static_cast<unsigned>(StreamProfile::count)];
    const unsigned choiceCount=launchChoices(defaults,choices,1+static_cast<unsigned>(StreamProfile::count));
    if(detailChoice>=choiceCount)detailChoice=0;
    detailAction=!streaming&&tileAvailable()?"Add to Home Screen":nullptr;
    const bool input=pressed!=0;
    if(artCache)artCache->setPaused(streaming||sessionOwned||cv.state==CloudState::starting||cv.state==CloudState::queued||cv.state==CloudState::ready);
    syncBrowser(Section::library,lv);
    syncBrowser(Section::browse,cv);
    if(v.state!=State::authenticated||streaming||sessionOwned){searchInput.open=false;detailOpen=false;confirmSignOut=false;}
    if(streaming)confirmClose=false;
    const bool typing=keyboard.open, pointing=launcher.active;
    const bool padLost=padConnected&&!data.connected;
    padConnected=data.connected;
    if(padLost||!streaming){keyboard.hide();launcher.active=false;}
    if(streaming&&!touchpadStreaming)touchpadSelect=defaults.touchpad_select;
    if(!streaming)touchpadNoticeUntil=0;
    touchpadStreaming=streaming;
    suppressed&=data.buttons;
    const bool options=data.buttons&PS5_PAD_BUTTON_OPTIONS;
    if(streaming&&options&&(pressed&PS5_PAD_BUTTON_TRIANGLE)) {
        if(keyboard.open)keyboard.hide();
        else keyboard.show();
        pressed&=~PS5_PAD_BUTTON_TRIANGLE;
    } else if(streaming&&options&&(pressed&PS5_PAD_BUTTON_R3)) {
        launcher.active=!launcher.active;keyboard.hide();
        suppressed|=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_R3;pressed&=~PS5_PAD_BUTTON_R3;
    } else if(streaming&&!keyboard.open&&options&&(pressed&PS5_PAD_BUTTON_L3)) {
        touchpadSelect=!touchpadSelect;touchpadNoticeUntil=sceKernelGetProcessTime()+touchpadNoticeUs;
        suppressed|=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_L3;pressed&=~PS5_PAD_BUTTON_L3;
    } else if(keyboard.open) {
        if(pressed&PS5_PAD_BUTTON_LEFT)keyboard.move(-1,0);
        if(pressed&PS5_PAD_BUTTON_RIGHT)keyboard.move(1,0);
        if(pressed&PS5_PAD_BUTTON_UP)keyboard.move(0,-1);
        if(pressed&PS5_PAD_BUTTON_DOWN)keyboard.move(0,1);
        if(inputReady&&(pressed&PS5_PAD_BUTTON_CROSS))keyboard.press(keyboard.selected,inputQueue);
        if(inputReady&&(pressed&PS5_PAD_BUTTON_SQUARE))keyboard.press(opennow::StreamKeyboard::backspaceKey,inputQueue);
        if(inputReady&&(pressed&PS5_PAD_BUTTON_TRIANGLE))keyboard.press(opennow::StreamKeyboard::spaceKey,inputQueue);
        if(pressed&PS5_PAD_BUTTON_L1)keyboard.shift=!keyboard.shift;
        if(pressed&PS5_PAD_BUTTON_CIRCLE)keyboard.hide();
        pressed&=PS5_PAD_BUTTON_TOUCH_PAD;
    } else if(streaming&&options&&(pressed&PS5_PAD_BUTTON_SQUARE)) {
        backHeld=true;suppressed|=PS5_PAD_BUTTON_OPTIONS|PS5_PAD_BUTTON_SQUARE;pressed&=~PS5_PAD_BUTTON_SQUARE;
    } else if(launcher.active) {
        if(pressed&PS5_PAD_BUTTON_TRIANGLE)keyboard.show();
        if(pressed&PS5_PAD_BUTTON_SQUARE)launcher.cycleSpeed();
        pressed&=PS5_PAD_BUTTON_TOUCH_PAD;
    }
    if((typing&&!keyboard.open)||(pointing&&!launcher.active))suppressed|=data.buttons;
    if(padLost||typing!=keyboard.open||pointing!=launcher.active){inputQueue.cancel();sentMouse=0;launcher.reset();physicalKeys.reset();physicalButtons.reset();}
    backHeld=backHeld&&streaming&&!keyboard.open&&(data.buttons&PS5_PAD_BUTTON_SQUARE);
    // Select mode: a touchpad click started without Options (Options + touchpad ends the session) is Select
    // for as long as it is held. The launcher mouse keeps the click as a mouse click.
    const bool touchSelect=streaming&&touchpadSelect&&!keyboard.open&&!launcher.active;
    if(touchSelect&&(pressed&PS5_PAD_BUTTON_TOUCH_PAD)&&!options&&!(suppressed&PS5_PAD_BUTTON_TOUCH_PAD))touchBack=true;
    touchBack=touchBack&&touchSelect&&(data.buttons&PS5_PAD_BUTTON_TOUCH_PAD);
    PS5_PadData gamePad=data;
    gamePad.buttons=(data.buttons&~(PS5_PAD_BUTTON_TOUCH_PAD|suppressed))|(backHeld||touchBack?PS5_PAD_BUTTON_TOUCH_PAD:0);
    if(keyboard.open) {
        gamePad=PS5_PadData{};gamePad.connected=data.connected;
        gamePad.leftStick={128,128};gamePad.rightStick={128,128};
    }
    else if(launcher.active) {
        gamePad=PS5_PadData{};gamePad.connected=data.connected;
        gamePad.leftStick={128,128};gamePad.rightStick={128,128};
        gamePad.buttons=backHeld?PS5_PAD_BUTTON_TOUCH_PAD:0;
    }
    const auto now=sceKernelGetProcessTime();
    static opennow::RumbleOutput rumbleOutput;
    auto motors=rumbleOutput.update(rumbleNotice,rumbleSession,
        streaming&&inputReady&&data.connected&&!keyboard.open&&!launcher.active&&command.load()==0,
        launch.vibration_intensity,now);
    if(now<vibrationTestUntil)motors={255,255};
    {
        // Once per stream, after the classic log was started afresh: the mode the pad runs in.
        static bool streamLogged=false;
        if(streaming&&!streamLogged&&pad>=0) {
            char line[160];std::snprintf(line,sizeof(line),"PAD vibration mode=%d rc=0x%08x (mode 3 rc=0x%08x) set at pad open",
                padVibrationMode,static_cast<unsigned>(padVibrationModeResult),static_cast<unsigned>(padVibrationFirstResult));
            opennow_classic_note(line);
        }
        streamLogged=streaming&&(streamLogged||pad>=0);
    }
    // First writes of each stream: what reached the pad (logged in classic-stream.log).
    // Tracked every frame, so a stream that ends with the motors stopped still resets the budget.
    static bool wasStreaming=false;static unsigned vibrationLogs=0;
    if(streaming&&!wasStreaming)vibrationLogs=0;
    wasStreaming=streaming;
    if(pad>=0&&(motors.large_motor!=padMotors.large_motor||motors.small_motor!=padMotors.small_motor)) {
        const int rc=scePadSetVibration(pad,&motors);
        if(rc>=0)padMotors=motors;
        pthread_mutex_lock(&viewMutex);rumbleStats.pad(motors);pthread_mutex_unlock(&viewMutex);
        if(vibrationLogs++<8) {
            char line[160];std::snprintf(line,sizeof(line),"PAD vibration large=%u small=%u rc=0x%08x mode=%d rc=0x%08x intensity=%d",
                motors.large_motor,motors.small_motor,static_cast<unsigned>(rc),padVibrationMode,static_cast<unsigned>(padVibrationModeResult),launch.vibration_intensity);
            opennow_classic_note(line);
        }
    }
    const bool pointerInput=streaming&&inputReady&&!keyboard.open;
    PS5_PadData touchData=data;
    if(touchpadSelect&&!launcher.active)touchData.buttons&=~PS5_PAD_BUTTON_TOUCH_PAD;
    const auto motion=touchMouse.update(touchData,pointerInput);
    const auto pointer=launcher.update(data,now,pointerInput);
    inputQueue.move(motion.dx+pointer.dx,motion.dy+pointer.dy);
    if((pointer.wheelX||pointer.wheelY)&&inputQueue.wheel(pointer.wheelX,pointer.wheelY))launcher.wheelSent(now);
    // A USB or Bluetooth keyboard and mouse go to the game next to the DualSense, while streaming only.
    // Queues the transitions to the combined touchpad, launcher and physical
    // button state; false when the input queue refused one (retried later).
    const auto sendButtons=[&](std::uint8_t physical){
        const unsigned wanted=((touchMouse.held==opennow::TouchMouse::left||pointer.left||(physical&opennow::physical::mouseLeft))?1U<<1:0U)|
                              ((physical&opennow::physical::mouseMiddle)?1U<<2:0U)|
                              ((touchMouse.held==opennow::TouchMouse::right||pointer.right||(physical&opennow::physical::mouseRight))?1U<<3:0U)|
                              ((physical&opennow::physical::mouseBack)?1U<<4:0U)|
                              ((physical&opennow::physical::mouseForward)?1U<<5:0U);
        for(std::uint8_t b=1;b<=5;++b) {
            const unsigned bit=1U<<b;
            if(((wanted^sentMouse)&bit)&&inputQueue.button(b,(wanted&bit)!=0))sentMouse^=bit;
        }
        return sentMouse==wanted;
    };
#ifndef OPENNOW_HOST_PREVIEW
    {
        static unsigned long long nextOpen=0;
        if(!physicalDevices.complete()&&now>=nextOpen) {
            int user=-1;
            if(sceUserServiceGetInitialUser(&user)==0)physicalDevices.open(user);
            nextOpen=now+3000000;
        }
        opennow::physical::KeyboardState keys;
        opennow::physical::MouseFrame mouse;
        const bool haveKeys=physicalDevices.readKeyboard(keys);
        const bool haveMouse=physicalDevices.readMouse(mouse);
        if(streaming&&inputReady) {
            if(haveKeys)physicalKeys.update(keys,inputQueue);
            if(haveMouse) {
                inputQueue.move(mouse.dx,mouse.dy);
                if(mouse.wheel)(void)inputQueue.wheel(0,std::clamp(mouse.wheel,-273,273)*120);
                // Each state in order: a press and release read together stay a click.
                physicalButtons.push(mouse,sendButtons);
            } else physicalButtons.drain(sendButtons);
            static unsigned reportedMerges=0;
            if(physicalButtons.merged!=reportedMerges) {
                reportedMerges=physicalButtons.merged;
                char note[96];std::snprintf(note,sizeof(note),"INPUT mouse button states merged=%u (the input queue refused them)",reportedMerges);
                opennow_media_note(note);
            }
        } else {
            physicalKeys.reset();physicalButtons.reset();
        }
    }
#endif
    (void)sendButtons(physicalButtons.count?physicalButtons.pending[0]:physicalButtons.current);
    pthread_mutex_lock(&viewMutex);publishedPad=gamePad;pthread_mutex_unlock(&viewMutex);
    const auto screenNow=[&]{return opennow::ui::screenFor({v,cv,lv,section,streaming,sessionOwned,streamFailed,searchInput.open,detailOpen,startFailed});};
    Screen screen=screenNow();
    if(forwardLaunchMode.load()&&!streaming&&(pressed&PS5_PAD_BUTTON_CIRCLE)) {
        if(activeHttp)activeHttp->cancelled.store(true);
        submit(screen==Screen::signIn&&v.canSignOut?11:18,{});pressed=0;
    }
    if(screen!=Screen::detail)detailOpen=false;
    if(screen!=Screen::settings){confirmSignOut=confirmClear=confirmFixed=false;numberEdit={};}
#ifndef OPENNOW_HOST_PREVIEW
    // The speaker test has its own AudioOut port: never let it play over a session, nor
    // keep going once its Stop control is off screen.
    if(speakerTest.active()&&(streaming||sessionOwned||screen!=Screen::settings||settingsPane!=SettingsPane::display))
        speakerTest.stop();
#endif
    const bool failureScreen=screen==Screen::launchFailed||screen==Screen::streamEnded||screen==Screen::cleanupFailed;
    // A report belongs to the failure it was sent from: each failure screen reached gets a new
    // number, and a send that finishes after the player moved on leaves the new failure alone.
    static unsigned failureGeneration=0;static bool onFailure=false;
    if(failureScreen&&!onFailure)++failureGeneration;
    onFailure=failureScreen;
    if(report.failure!=failureGeneration)report=ReportState{};
    report.failure=failureGeneration;report.busy=reportRunning.load();
    // NVIDIA refusing a store version the account does not own is not an OpenNOW bug: no report for it.
    const bool reportable=failureScreen&&!(screen==Screen::launchFailed&&cv.notEntitled);
    if(reportable&&!confirmClose&&(pressed&PS5_PAD_BUTTON_TRIANGLE)&&!report.busy&&(report.stage==ReportStage::idle||report.stage==ReportStage::failed)) {
        ReportJob job;
        job.kind=screen==Screen::streamEnded?opennow::report::Kind::streamEnded:screen==Screen::cleanupFailed?opennow::report::Kind::cleanupFailed:opennow::report::Kind::launchFailed;
        std::snprintf(job.message,sizeof(job.message),"%s",cv.reportMessage());
        std::snprintf(job.plan,sizeof(job.plan),"%s",opennow::ui::plan.tier);
        std::snprintf(job.provider,sizeof(job.provider),"%s",v.providerName);
        job.settings=launch;job.failure=failureGeneration;
        if(startReport(job)){pthread_mutex_lock(&viewMutex);report=publishedReport;pthread_mutex_unlock(&viewMutex);report.busy=true;}
        pressed&=~PS5_PAD_BUTTON_TRIANGLE;
    }
    // Once per run, after sign-in: ask what became of the reports this console sent.
    static bool reportsChecked=false;
    if(!reportsChecked&&v.state==State::authenticated&&!streaming&&!sessionOwned&&!reportRunning.load()) {
        ReportJob job;job.task=ReportTask::check;
        reportsChecked=startReport(job);
    }
    // Each status pill stays until a button is pressed (after a short moment) or 20 s go by, then
    // the next one shows. A pill the player saw is recorded in reports.bin by the report thread.
    static std::uint64_t noticeShownAt=0;
    static ReportJob seenNotices;seenNotices.task=ReportTask::acknowledge;
    if(*reportNotice) {
        const auto t=sceKernelGetProcessTime();
        const bool home=screen==Screen::grid||screen==Screen::catalogEmpty||screen==Screen::catalogError||screen==Screen::settings;
        // Counts only while the pill is drawn: leaving the page (detail, a launch, a stream) restarts it.
        if(!home||!reportNoticeOnScreen)noticeShownAt=0;
        else if(!noticeShownAt)noticeShownAt=t;
        if(noticeShownAt&&((pressed&&t-noticeShownAt>2000000)||t-noticeShownAt>20000000)) {
            pthread_mutex_lock(&viewMutex);
            if(publishedNoticeCount) {
                if(seenNotices.seenCount<reportNoticeCapacity)seenNotices.seen[seenNotices.seenCount++]=publishedNotices[0];
                for(unsigned i=1;i<publishedNoticeCount;++i)publishedNotices[i-1]=publishedNotices[i];
                --publishedNoticeCount;
            }
            std::snprintf(reportNotice,sizeof(reportNotice),"%s",publishedNoticeCount?publishedNotices[0].text:"");
            pthread_mutex_unlock(&viewMutex);
            noticeShownAt=0;
        }
    }
    if(seenNotices.seenCount&&!reportRunning.load()&&startReport(seenNotices))seenNotices.seenCount=0;
    const bool topLevel=screen==Screen::grid||screen==Screen::catalogEmpty||screen==Screen::catalogError||
                        screen==Screen::catalogLoading||screen==Screen::settings;
    if(searchInput.open) {
        if(pressed&PS5_PAD_BUTTON_LEFT)searchInput.move(-1,0);
        if(pressed&PS5_PAD_BUTTON_RIGHT)searchInput.move(1,0);
        if(pressed&PS5_PAD_BUTTON_UP)searchInput.move(0,-1);
        if(pressed&PS5_PAD_BUTTON_DOWN)searchInput.move(0,1);
        if(pressed&PS5_PAD_BUTTON_CROSS)searchInput.append();
        if(pressed&PS5_PAD_BUTTON_SQUARE)searchInput.erase();
        if(pressed&PS5_PAD_BUTTON_TRIANGLE)searchInput.text[0]=0;
        if(pressed&PS5_PAD_BUTTON_CIRCLE)searchInput.open=false;
        else if(pressed&PS5_PAD_BUTTON_OPTIONS) {
            pthread_mutex_lock(&viewMutex);std::memcpy(pendingSearch,searchInput.text,sizeof(pendingSearch));pthread_mutex_unlock(&viewMutex);
            std::memcpy(shownSearch,searchInput.text,sizeof(shownSearch));
            browserFor(Section::browse).target=1;
            submit(8,{});searchInput.open=false;section=Section::browse;
        }
        pressed=0;
    } else if(confirmClose) {
        if(pressed&(PS5_PAD_BUTTON_CROSS|PS5_PAD_BUTTON_SQUARE)) {
            if(pressed&PS5_PAD_BUTTON_SQUARE)setAskBeforeClose(false);
            confirmClose=false;
            if(activeHttp){activeHttp->cancelled.store(true);submit(10,{});}
        } else if(pressed&PS5_PAD_BUTTON_CIRCLE)confirmClose=false;
        pressed=0;
    } else if(confirmSignOut) {
        if(pressed&PS5_PAD_BUTTON_CROSS){confirmSignOut=false;settingsContent=false;if(activeHttp)activeHttp->cancelled.store(true);submit(11,{});}
        else if(pressed&PS5_PAD_BUTTON_CIRCLE)confirmSignOut=false;
        pressed=0;
    } else if(numberEdit.open()) {
        editField(pressed);pressed=0;
    } else if(confirmFixed) {
        if(pressed&PS5_PAD_BUTTON_CROSS){draft=proposal;adjusted=0;confirmFixed=false;}
        else if(pressed&PS5_PAD_BUTTON_CIRCLE)confirmFixed=false;
        pressed=0;
    } else if(confirmClear) {
        if(pressed&PS5_PAD_BUTTON_CROSS){if(artCache)artCache->requestDiskClear();confirmClear=false;}
        else if(pressed&PS5_PAD_BUTTON_CIRCLE)confirmClear=false;
        pressed=0;
    } else if(screen==Screen::detail&&tile.stage!=opennow::ui::HomeTile::Stage::hidden) {
        if(tile.stage==opennow::ui::HomeTile::Stage::working&&(pressed&PS5_PAD_BUTTON_CIRCLE)&&!tile.cancelling) {
            tileCancel.store(true);
            pthread_mutex_lock(&viewMutex);publishedTile.cancelling=true;++publishedTile.revision;pthread_mutex_unlock(&viewMutex);
        } else if(tile.stage==opennow::ui::HomeTile::Stage::done&&(pressed&(PS5_PAD_BUTTON_CROSS|PS5_PAD_BUTTON_CIRCLE)))publishTile({});
        pressed=0;
    } else if(detailOpen&&(pressed&PS5_PAD_BUTTON_CIRCLE)) {
        detailOpen=false;pressed&=~PS5_PAD_BUTTON_CIRCLE;
    } else if(screen==Screen::settings&&settingsContent&&(pressed&PS5_PAD_BUTTON_CIRCLE)) {
        settingsContent=false;pressed&=~PS5_PAD_BUTTON_CIRCLE;
    } else if(screen==Screen::launchFailed&&!sessionOwned&&(pressed&PS5_PAD_BUTTON_CIRCLE)) {
        submit(19,{});pressed&=~PS5_PAD_BUTTON_CIRCLE;
    } else if(screen==Screen::signIn&&v.canSignOut&&(pressed&PS5_PAD_BUTTON_CIRCLE)) {
        if(activeHttp)activeHttp->cancelled.store(true);
        submit(11,{});pressed=0;
    } else if(topLevel&&screen!=Screen::settings&&(pressed&PS5_PAD_BUTTON_TRIANGLE)) {
        searchInput.open=true;section=Section::browse;pressed=0;
    }
    if(!streaming&&(pressed&PS5_PAD_BUTTON_CIRCLE)&&activeHttp) {
        pthread_mutex_lock(&viewMutex);const bool ask=closeConfirmWanted;pthread_mutex_unlock(&viewMutex);
        if(ask)confirmClose=true;
        else{activeHttp->cancelled.store(true);submit(10,{});}
        pressed=0;
    } else if ((streaming||sessionOwned||cv.state==CloudState::starting||cv.state==CloudState::queued||cv.state==CloudState::ready)&&
        (data.buttons&PS5_PAD_BUTTON_OPTIONS)&&(pressed&PS5_PAD_BUTTON_TOUCH_PAD) && activeHttp) {
        activeHttp->cancelled.store(true);submit(2,{});
        pressed=0; // a Cross in the same press must not replace End session with Resume
    } else if (!streaming && screen==Screen::signIn && v.state!=State::waiting && v.state!=State::requesting && providers.count>1 && (pressed&(PS5_PAD_BUTTON_LEFT|PS5_PAD_BUTTON_RIGHT))) {
        const int delta=(pressed&PS5_PAD_BUTTON_RIGHT)?1:-1;
        selectedProviderIndex=(selectedProviderIndex+providers.count+delta)%providers.count;
        providers.selected=selectedProviderIndex;
        pressed&=~(PS5_PAD_BUTTON_LEFT|PS5_PAD_BUTTON_RIGHT);
    } else if (!streaming && screen==Screen::signIn && v.state!=State::waiting && v.state!=State::requesting && providers.count<=1 && !providers.loading && (pressed&PS5_PAD_BUTTON_SQUARE)) {
        submit(22,{});
        pressed&=~PS5_PAD_BUTTON_SQUARE;
    } else if (!streaming && (pressed&PS5_PAD_BUTTON_CROSS) && v.state!=State::waiting && v.state!=State::requesting && v.state!=State::authenticated) {
        Request req;
        const auto& chosen=opennow::selectedProvider(providers);
        std::snprintf(req.providerId,sizeof(req.providerId),"%s",chosen.idpId);
        std::snprintf(req.providerName,sizeof(req.providerName),"%s",chosen.name);
        submit(1,req);
    }
    if(screen==Screen::streamEnded&&sessionOwned&&(pressed&PS5_PAD_BUTTON_CROSS))submit(23,{});
    if(v.state==State::authenticated&&!streaming&&!sessionOwned&&pressed) {
        if(screen==Screen::streamEnded) {
            if((pressed&PS5_PAD_BUTTON_CROSS)&&hasLastLaunch)submit(5,lastLaunch);
            else if(pressed&PS5_PAD_BUTTON_SQUARE)submit(15,{});
        } else if(screen==Screen::launchFailed&&cv.notEntitled) {
            // NVIDIA refused this store version: Cross goes back (the default), Square retries anyway.
            // A forwarded launch has no catalog to go back to: leave forward mode as Circle does (18).
            if(pressed&PS5_PAD_BUTTON_CROSS)submit(forwardLaunchMode.load()?18:19,{});
            else if((pressed&PS5_PAD_BUTTON_SQUARE)&&hasLastLaunch)submit(5,lastLaunch);
        } else if(screen==Screen::launchFailed) {
            if((pressed&PS5_PAD_BUTTON_CROSS)&&hasLastLaunch)submit(5,lastLaunch);
            else if(pressed&PS5_PAD_BUTTON_CROSS)submit(15,{});
        } else if(screen==Screen::detail) {
            const auto& view=opennow::ui::catalogFor(detailSection,cv,lv);
            Browser& b=browserFor(detailSection);
            if((pressed&PS5_PAD_BUTTON_UP)&&detailChoice>0)--detailChoice;
            if((pressed&PS5_PAD_BUTTON_DOWN)&&detailChoice+1<choiceCount)++detailChoice;
            if(pressed&PS5_PAD_BUTTON_L1)detailChoice=(detailChoice+1)%choiceCount;
            unsigned siblings[16];
            const unsigned siblingCount=opennow::ui::storeSiblings(view,b.focus,siblings,16);
            for(unsigned i=0;i<siblingCount;++i)if(siblings[i]==b.focus) {
                const unsigned before=b.focus;
                if((pressed&PS5_PAD_BUTTON_LEFT)&&i>0)b.focus=siblings[i-1];
                else if((pressed&PS5_PAD_BUTTON_RIGHT)&&i+1<siblingCount)b.focus=siblings[i+1];
                if(b.focus!=before)rememberStore(view.games[b.focus]);
                break;
            }
            if(pressed&PS5_PAD_BUTTON_CROSS)launchFocused(detailSection,view.games[b.focus],choices[detailChoice]);
            else if((pressed&PS5_PAD_BUTTON_TRIANGLE)&&detailAction&&!tileRunning.load())beginTile(detailSection,b.focus);
        } else if(topLevel) {
            if((pressed&(PS5_PAD_BUTTON_L1|PS5_PAD_BUTTON_R1))&&!settingsContent) {
                const int next=static_cast<int>(section)+((pressed&PS5_PAD_BUTTON_R1)?1:-1);
                section=static_cast<Section>(std::clamp(next,0,2));
                if(section!=Section::settings) {
                    const auto& view=opennow::ui::catalogFor(section,cv,lv);
                    if(view.state==CloudState::idle&&!view.count)requestPage(section,0,1);
                }
            } else if(screen==Screen::settings) {
                const unsigned rows=opennow::ui::settingsRows(settingsPane);
                if(!settingsContent) {
                    const int pane=static_cast<int>(settingsPane);
                    if(pressed&PS5_PAD_BUTTON_UP)settingsPane=static_cast<SettingsPane>(std::max(pane-1,0));
                    if(pressed&PS5_PAD_BUTTON_DOWN)settingsPane=static_cast<SettingsPane>(std::min(pane+1,static_cast<int>(opennow::ui::settingsPanes)-1));
                    if((pressed&(PS5_PAD_BUTTON_RIGHT|PS5_PAD_BUTTON_CROSS))&&rows){settingsContent=true;settingsRow=0;}
                } else {
                    if((pressed&PS5_PAD_BUTTON_UP)&&settingsRow>0)--settingsRow;
                    if((pressed&PS5_PAD_BUTTON_DOWN)&&settingsRow+1<rows)++settingsRow;
                    if(settingsPane==SettingsPane::stream)editStream(pressed,caps);
                    else if(settingsPane==SettingsPane::display) {
                        const int direction=(pressed&PS5_PAD_BUTTON_RIGHT)?1:(pressed&PS5_PAD_BUTTON_LEFT)?-1:0;
                        if(settingsRow==0&&direction)
                            draft.audio_mode=static_cast<opennow::audio::Mode>(std::clamp(static_cast<int>(draft.audio_mode)+direction,0,static_cast<int>(opennow::audio::Mode::surround71)));
#ifndef OPENNOW_HOST_PREVIEW
                        if(settingsRow==1&&(pressed&PS5_PAD_BUTTON_CROSS)) {
                            if(speakerTest.active())speakerTest.stop();
                            else if(!streaming&&!sessionOwned)speakerTest.start(opennow::audio::requestedChannels(draft.audio_mode==opennow::audio::Mode::stereo?opennow::audio::Mode::surround71:draft.audio_mode,audioCapacity));
                        }
#endif
                        draftCommands(pressed);
                    }
                    else if(settingsPane==SettingsPane::controller) {
                        using opennow::ui::ControllerRow;
                        const auto row=static_cast<ControllerRow>(settingsRow);
                        const int direction=(pressed&PS5_PAD_BUTTON_RIGHT)?1:(pressed&PS5_PAD_BUTTON_LEFT)?-1:0;
                        const int jump=(pressed&PS5_PAD_BUTTON_R1)?1:(pressed&PS5_PAD_BUTTON_L1)?-1:0;
                        if(row==ControllerRow::inGameLanguage) {
                            if(direction)opennow::setGameLanguage(draft.game_language,opennow::stepGameLanguage(languages,draft.game_language,direction));
                            else if(jump)opennow::setGameLanguage(draft.game_language,opennow::stepGameLanguage(languages,draft.game_language,jump*10));
                            if((pressed&PS5_PAD_BUTTON_CROSS)&&!languages.loading)submit(25,{});
                        } else {
                            if(direction)draft=opennow::ui::stepController(draft,row,direction);
                            if((pressed&PS5_PAD_BUTTON_CROSS)&&row==ControllerRow::persistGameSettings)draft.persist_game_settings=!draft.persist_game_settings;
                            if((pressed&PS5_PAD_BUTTON_CROSS)&&row==ControllerRow::swapCrossCircle)draft.swap_cross_circle=!draft.swap_cross_circle;
                            if((pressed&PS5_PAD_BUTTON_CROSS)&&row==ControllerRow::touchpadSelect)draft.touchpad_select=!draft.touchpad_select;
                            if((pressed&PS5_PAD_BUTTON_CROSS)&&row==ControllerRow::testVibration&&pad>=0)testVibration(now);
                        }
                        draftCommands(pressed);
                    } else if(settingsPane==SettingsPane::network) {
                        if(settingsRow==0&&(pressed&(PS5_PAD_BUTTON_LEFT|PS5_PAD_BUTTON_RIGHT|PS5_PAD_BUTTON_CROSS))) {
                            unsigned selected=0;
                            for(unsigned i=0;i<network.count;++i)if(!std::strcmp(network.preferred,network.names[i]))selected=i+1;
                            const unsigned count=network.count+1;
                            selected=(selected+((pressed&PS5_PAD_BUTTON_LEFT)?count-1:1))%count;
                            Request request;
                            if(selected)std::snprintf(request.region,sizeof(request.region),"%s",network.names[selected-1]);
                            std::snprintf(pendingRegion,sizeof(pendingRegion),"%s",request.region);
                            regionPending=true;request.regionRequest=++regionSequence;
                            submit(20,request);
                        }
                        if(settingsRow==1&&(pressed&PS5_PAD_BUTTON_CROSS)&&!regionPending)submit(21,{});
                        if(settingsRow==1&&(pressed&PS5_PAD_BUTTON_LEFT))settingsContent=false;
                    } else if(settingsPane==SettingsPane::about) {
                        if(settingsRow==0&&(pressed&(PS5_PAD_BUTTON_LEFT|PS5_PAD_BUTTON_RIGHT)))setAskBeforeClose(pressed&PS5_PAD_BUTTON_RIGHT);
                        if(settingsRow==0&&(pressed&PS5_PAD_BUTTON_CROSS))setAskBeforeClose(!askBeforeClose);
                    } else if(settingsPane==SettingsPane::cache) {
                        if(settingsRow==0&&(pressed&(PS5_PAD_BUTTON_LEFT|PS5_PAD_BUTTON_RIGHT)))setArtwork(pressed&PS5_PAD_BUTTON_RIGHT);
                        if(settingsRow==0&&(pressed&PS5_PAD_BUTTON_CROSS))setArtwork(!artworkWanted);
                        const auto disk=artCache?artCache->diskStats():opennow::art::DiskStats{};
                        if(settingsRow==1&&(pressed&PS5_PAD_BUTTON_CROSS)&&artCache&&!disk.busy&&(!disk.available||disk.count))confirmClear=true;
                        if((pressed&PS5_PAD_BUTTON_LEFT)&&settingsRow==1)settingsContent=false;
                    } else {
                        if(pressed&PS5_PAD_BUTTON_LEFT)settingsContent=false;
                        if((pressed&PS5_PAD_BUTTON_CROSS)&&settingsPane==SettingsPane::account&&settingsRow==0)confirmSignOut=true;
                    }
                }
            } else {
                const auto& view=opennow::ui::catalogFor(section,cv,lv);
                Browser& b=browserFor(section);
                const unsigned columns=opennow::ui::gridColumns(section);
                if(view.state==CloudState::catalog&&view.count) {
                    // The grid shows one poster per game (store variants share it): move between posters.
                    unsigned entries[opennow::ui::maxGames];
                    const unsigned games=opennow::ui::gameSlots(view,entries,opennow::ui::maxGames);
                    const unsigned slot=std::min(opennow::ui::gameSlot(view,b.focus),games-1);
                    const unsigned rows=(games+columns-1)/columns;
                    if(pressed&PS5_PAD_BUTTON_LEFT){if(slot>0)b.focus=entries[slot-1];else if(view.page>0)requestPage(section,view.page-1,2,-1);}
                    if(pressed&PS5_PAD_BUTTON_RIGHT){if(slot+1<games)b.focus=entries[slot+1];else if(view.hasNext)requestPage(section,view.page+1,1);}
                    if(pressed&PS5_PAD_BUTTON_UP){if(slot>=columns)b.focus=entries[slot-columns];else if(view.page>0)requestPage(section,view.page-1,2,-1);}
                    if(pressed&PS5_PAD_BUTTON_DOWN){
                        if(slot/columns+1<rows)b.focus=entries[std::min(slot+columns,games-1)];
                        else if(view.hasNext)requestPage(section,view.page+1,1);
                    }
                    if(pressed&PS5_PAD_BUTTON_CROSS){b.focus=preferredEntry(view,b.focus);detailOpen=true;detailSection=section;detailChoice=0;}
                } else if(pressed&PS5_PAD_BUTTON_CROSS) {
                    if(view.state==CloudState::failed)requestPage(section,b.pending>=0?static_cast<unsigned>(b.pending):view.page,view.count?1:0);
                    else if(screen==Screen::catalogEmpty&&view.hasNext)requestPage(section,view.page+1,1);
                    else if(screen==Screen::catalogEmpty&&section==Section::library) {
                        section=Section::browse;
                        if(cv.state==CloudState::idle&&!cv.count)requestPage(Section::browse,0,1);
                    }
                }
                if((pressed&PS5_PAD_BUTTON_SQUARE)&&view.state!=CloudState::loading) {
                    if(section==Section::library){if(!librarySync.active)requestLibrarySync(view.page);}
                    else requestPage(section,view.page,0);
                }
            }
        }
    }
    // Save the ID of an entry focused in this frame: the next one may already bring another list.
    syncBrowser(Section::library,lv);syncBrowser(Section::browse,cv);
    screen=keyboard.open?Screen::keyboard:screenNow();
    if(confirmSignOut&&screen!=Screen::settings)confirmSignOut=false;
    // The touchpad notice is drawn by the overlay for a moment after Options + L3.
    const bool touchpadNotice=streaming&&now<touchpadNoticeUntil;
    const bool overlay=streaming&&(keyboard.open||launcher.active||touchpadNotice);
    static bool previousOverlay=false,previousOverlayReady=false,previousStreaming=false;
    const bool overlayChanged=overlay&&(input||!previousOverlay||previousOverlayReady!=inputReady||statsChanged);
    [[maybe_unused]] const bool overlayClosed=previousOverlay&&!overlay;
    previousOverlay=overlay;previousOverlayReady=inputReady;
    if(streaming)reportNoticeOnScreen=false;  // the game covers the launcher
    const opennow::ui::Overlay overlayModel{keyboard,launcher.active,launcher.speed,inputReady,network.server,stats,
        touchpadNotice?(touchpadSelect?"TOUCHPAD CLICK \xC2\xB7 SELECT":"TOUCHPAD CLICK \xC2\xB7 MOUSE"):nullptr,levels};
#ifndef OPENNOW_HOST_PREVIEW
    if(streaming!=previousStreaming){opennow::gpu::invalidateVideo();previousStreaming=streaming;}
    if(streaming&&media.frames.load()) {
        const bool hardware=media.hardwareVideo();
        if(hardware)opennow::gpu::setOverlay(overlay,overlayChanged);
        const bool pending=hardware&&opennow::gpu::overlayPending();
        if(!media.draw(c,overlayChanged||overlayClosed||pending)&&!pending)return false;
        if(overlay&&(!hardware||overlayChanged)) {
            if(hardware)c.clear(static_cast<ps5::demo::Color>(0));
            opennow::ui::renderOverlay(c,overlayModel);
        }
        return true;
    }
#else
    previousStreaming=streaming;
    if(streaming&&previewVideo) {
        previewVideoFrame(c);
        if(overlay)opennow::ui::renderOverlay(c,overlayModel);
        return true;
    }
#endif
    static opennow::CloudView previousCloud,previousLibrary;
    static opennow::LibrarySyncView previousLibrarySync;
    static opennow::View previous;
    static opennow::StreamSettings previousDefaults,previousLaunch;
    static unsigned previousArt=~0U,previousTile=~0U;
    static opennow::ui::SettingsInfo previousSettings;
    static opennow::ui::AudioInfo previousAudio;
    static opennow::NetworkView previousNetwork;
    static opennow::ProviderView previousProviders;
    static opennow::GameLanguageView previousLanguages;
    static opennow::Subscription previousPlan;
    static ReportState previousReport;
    static char previousReportNotice[sizeof(ReportNotice::text)];
    static opennow::art::DiskStats previousDisk;
    static bool first=true,previousReady=false,previousKeyboard=false,previousAsk=true;
    static opennow::ui::Motion uiMotion;
    const unsigned artGeneration=artCache?artCache->generation():0;
    const auto disk=artCache?artCache->diskStats():opennow::art::DiskStats{};
    const bool diskShown=screen==Screen::settings&&settingsPane==SettingsPane::cache;
    const bool diskSame=!diskShown||(disk.enabled==previousDisk.enabled&&disk.available==previousDisk.available&&disk.busy==previousDisk.busy&&
                                     disk.bytes==previousDisk.bytes&&disk.count==previousDisk.count&&disk.error==previousDisk.error);
#ifndef OPENNOW_HOST_PREVIEW
    static opennow::ui::AdView adView;
    static unsigned previousAdKey=~0U;
    {
        const auto status=queueAd.status();
        adView.active=status.shown||status.loading;adView.loading=status.loading;
        adView.positionMs=status.positionMs;adView.durationMs=status.durationMs;
        adView.draw=drawQueueAd;
        const unsigned key=adView.active?(status.serial*4u+(status.loading?2u:1u))^(status.positionMs/1000u<<20):0u;
        if(key!=previousAdKey){previousAdKey=key;first=true;}
    }
    const opennow::ui::AdView* shownAd=&adView;
    // Speaker test status line (Settings > Display & audio), redrawn whenever the slot changes.
    static char speakerText[160];static int previousSpeaker=-2;static bool previousSpeakerFailed=false,previousSpeakerActive=false;
    speakerTest.poll();
    {
        const int slot=speakerTest.current();const bool failed=speakerTest.failed();
        if(slot>=0&&slot<8) {
            const auto& s=opennow::audio::speakerSlots[slot];
            std::snprintf(speakerText,sizeof(speakerText),"Playing %s (%d of %u). On TV speakers: %s. Cross stops.",s.name,slot+1,speakerTest.count(),s.onTv);
        } else if(failed) {
            using opennow::audio::SpeakerFailure;
            const auto why=speakerTest.failure();
            std::snprintf(speakerText,sizeof(speakerText),"%s",
                why==SpeakerFailure::open?(speakerTest.count()==2?"The stereo audio port didn\xE2\x80\x99t open, so the test couldn\xE2\x80\x99t play.":"The eight-channel audio port didn\xE2\x80\x99t open, so the test couldn\xE2\x80\x99t play."):
                why==SpeakerFailure::write?"The audio port stopped taking sound, so the test stopped. Cross tries again.":
                why==SpeakerFailure::cleanup?"The previous test\xE2\x80\x99s audio port didn\xE2\x80\x99t close. Cross tries again.":
                "The speaker test couldn\xE2\x80\x99t start. Cross tries again.");
        }
        else speakerText[0]=0;
        if(slot!=previousSpeaker||failed!=previousSpeakerFailed||speakerTest.active()!=previousSpeakerActive){previousSpeaker=slot;previousSpeakerFailed=failed;previousSpeakerActive=speakerTest.active();first=true;}
    }
#else
    // Preview scene queued-ad: a test picture stands in for the ad.
    // Assigned here, not in a constant initializer: tests that build main.cpp without the renderer
    // drop draw() and with it this picture.
    static opennow::ui::AdView previewAd;
    previewAd.active=true;previewAd.positionMs=7000;previewAd.durationMs=15000;
    previewAd.draw=[](ps5::demo::Canvas& canvas,int x,int y,float radius,void*) noexcept {
        static std::uint32_t pixels[opennow::ui::adWidth*opennow::ui::adHeight];
        for(unsigned row=0;row<opennow::ui::adHeight;++row)for(unsigned col=0;col<opennow::ui::adWidth;++col)
            pixels[row*opennow::ui::adWidth+col]=0xff000000u|((row*255/opennow::ui::adHeight)<<8)|(col*255/opennow::ui::adWidth)|(0x60u<<16);
        canvas.imageRounded(x,y,opennow::ui::adWidth,opennow::ui::adHeight,pixels,radius);return true;
    };
    const opennow::ui::AdView* shownAd=previewQueueAd?&previewAd:nullptr;
#endif
    if(!first&&!input&&!uiMotion.animating()&&artGeneration==previousArt&&std::memcmp(&previous,&v,sizeof(v))==0&&
       std::memcmp(&previousCloud,&cv,sizeof(cv))==0&&std::memcmp(&previousLibrary,&lv,sizeof(lv))==0&&
       previousDefaults==defaults&&previousLaunch==launch&&std::memcmp(&previousSettings,&settings,sizeof(settings))==0&&previousAudio==audio&&
       previousReady==inputReady&&previousKeyboard==keyboard.open&&previousAsk==askBeforeClose&&diskSame&&previousTile==tile.revision&&
       std::memcmp(&previousNetwork,&network,sizeof(network))==0&&std::memcmp(&previousProviders,&providers,sizeof(providers))==0&&std::memcmp(&previousLanguages,&languages,sizeof(languages))==0&&previousPlan==opennow::ui::plan&&previousReport==report&&
       std::strcmp(previousReportNotice,reportNotice)==0&&
       std::memcmp(&previousLibrarySync,&librarySync,sizeof(librarySync))==0)
        return false;
    previousReport=report;std::snprintf(previousReportNotice,sizeof(previousReportNotice),"%s",reportNotice);
    previousLibrarySync=librarySync;
    first=false;previous=v;previousCloud=cv;previousLibrary=lv;previousDefaults=defaults;previousLaunch=launch;previousDisk=disk;
    previousSettings=settings;previousAudio=audio;previousArt=artGeneration;previousTile=tile.revision;previousReady=inputReady;previousKeyboard=keyboard.open;
    previousNetwork=network;previousProviders=providers;previousLanguages=languages;previousAsk=askBeforeClose;previousPlan=opennow::ui::plan;
#ifndef OPENNOW_HOST_PREVIEW
    const char* output=opennow::gpu::outputLabel();
#else
    const char* output="Host preview \xC2\xB7 no video output";
#endif
    const Section shownSection=screen==Screen::detail?detailSection:section;
    static char reportText[192];
    const bool reportReady=!report.busy&&(report.stage==ReportStage::idle||report.stage==ReportStage::failed);
    switch(report.stage) {
    case ReportStage::idle: std::snprintf(reportText,sizeof(reportText),"Tell the OpenNOW developers what went wrong. No account needed.");break;
    case ReportStage::sending: std::snprintf(reportText,sizeof(reportText),"Sending the report\xE2\x80\xA6");break;
    case ReportStage::sent:
        if(*report.error)std::snprintf(reportText,sizeof(reportText),"Report %s sent. Thanks! It was %s.",report.code,report.error);
        else std::snprintf(reportText,sizeof(reportText),"Report %s sent. Thanks! The home screen will say when it\xE2\x80\x99s fixed.",report.code);
        break;
    case ReportStage::failed: std::snprintf(reportText,sizeof(reportText),"Report not sent: %s",report.error);break;
    }
    // Same rule as Triangle: the not-entitled screen offers no report, so the line goes.
    if(screen==Screen::launchFailed&&cv.notEntitled)*reportText=0;
    uiMotion.advance(now);
    // The same pages tv_ui draws the pill on.
    reportNoticeOnScreen=*reportNotice&&(screen==Screen::grid||screen==Screen::catalogEmpty||screen==Screen::catalogError||screen==Screen::settings);
    opennow::ui::render(c,{screen,shownSection,v,cv,lv,defaults,launch,choices,choiceCount,detailChoice,
        browserFor(shownSection).focus,searchInput,shownSearch,output,streaming,settingsPane,settingsContent,settingsRow,confirmSignOut,
        settings,artCache,++artFrame,keyboard,inputReady,draft,caps,acceptSettings(draft),adjusted,numberEdit,
        numberEdit.open()&&acceptSettings(opennow::ui::applyEdit(numberEdit,draft)),disk,artworkWanted,confirmClear,proposal,confirmFixed,audio,detailAction,tile,&uiMotion,&network,vibrationTestStatus,touchpadSelect,confirmClose,askBeforeClose,shownAd,
#ifndef OPENNOW_HOST_PREVIEW
        speakerText,speakerTest.active(),
#else
        "",false,
#endif
        reportText,reportReady,reportNotice,hasLastLaunch,&providers,sessionOwned,&librarySync,&languages});
    return true;
}
#ifdef OPENNOW_HOST_PREVIEW
bool previewFetch(void*,const char* url,unsigned char* buffer,std::size_t capacity,std::size_t& size,const std::atomic_bool&) noexcept {
    size=0;
    const char* apps=std::strstr(url,"/apps/");
    if(!apps)return false;
    char name[256];
    const int prefix=std::snprintf(name,sizeof(name),"build/preview-art/");
    std::snprintf(name+prefix,sizeof(name)-prefix,"%s",apps+6);
    for(char* p=name+prefix;*p;++p)if(*p=='/'||*p==';'||*p=='=')*p='_';
    FILE* file=std::fopen(name,"rb");
    if(!file)return false;
    size=std::fread(buffer,1,capacity,file);
    const bool ok=size>0&&size<capacity;
    std::fclose(file);
    return ok;
}
#endif
}
int main(int argc,char** argv) {
    launchArgs=opennow::forwarder::parseLaunchArgs(argc,argv);
    forwardLaunchMode.store(launchArgs.status!=opennow::forwarder::LaunchArgsStatus::none);
#ifdef OPENNOW_HOST_PREVIEW
    const char* scene=std::getenv("OPENNOW_PREVIEW_SCENE");
    const std::string_view name(scene?scene:"library");
    const auto game=[](opennow::CloudView& view,unsigned i,const char* title,const char* store,const char* art,const char* hero,bool owned){
        auto& g=view.games[i];
        std::snprintf(g.id,sizeof(g.id),"%u",100+i);
        std::snprintf(g.title,sizeof(g.title),"%s",title);
        std::snprintf(g.store,sizeof(g.store),"%s",store);
        std::snprintf(g.art,sizeof(g.art),"%s",art);
        std::snprintf(g.hero,sizeof(g.hero),"%s",hero);
        g.owned=owned;
    };
    const char* covers[][4]={
        {"Fallout 3 Game of the Year Edition","EPIC","https://img.nvidiagrid.net/apps/101611411/ZZ/GAME_BOX_ART_01_1f4d5087-b764-4dc8-9b23-5a3e42d8fd4e.jpg","https://img.nvidiagrid.net/apps/101611411/ZZ/HERO_IMAGE_01_7b84d3a8-1e36-4f45-9f82-11de22a0105f.jpg"},
        {"Lords of the Fallen","EPIC","https://img.nvidiagrid.net/apps/101238711/ZZ/GAME_BOX_ART_01_967e038e-78ce-45bf-9d89-adb8c7c7abb1.jpg","https://img.nvidiagrid.net/apps/101238711/ZZ/HERO_IMAGE_01_652bc3b4-bf4a-4531-bdc2-d95acee16d15.jpg"},
        {"MORDHAU","EPIC","https://img.nvidiagrid.net/apps/100886511/ZZ/GAME_BOX_ART_01_69d32e41-2ca2-4bde-bc17-dc819da911dd.jpg","https://img.nvidiagrid.net/apps/100886511/ZZ/HERO_IMAGE_01_505d79e5-ac1d-456a-8909-4d176179aa63.jpg"},
        {"Tower of Fantasy","STEAM","https://img.nvidiagrid.net/apps/102328711/ZZ/GAME_BOX_ART_01_f28bd852-eb9a-4ea6-906d-285b080fb9d6.jpg","https://img.nvidiagrid.net/apps/102328711/ZZ/HERO_IMAGE_01_1d900eb6-5732-4132-96c8-b0cfa5c8fdb7.jpg"}};
    const char* extra[][2]={{"Dungeons II","XBOX"},{"Dungeons II","STEAM"},{"Cyberpunk 2077","STEAM"},{"Hades II","STEAM"},{"Satisfactory","STEAM"},
        {"No Man\xE2\x80\x99s Sky","STEAM"},{"Hogwarts Legacy","EPIC"},{"Clair Obscur: Expedition 33","XBOX"},{"The Witcher 3: Wild Hunt","GOG"},{"Diablo IV","BATTLE.NET"}};
    published.state=State::authenticated;published.sessionSaved=true;
    publishedDefaults=publishedLaunch=opennow::gpu::bestSettings();
    publishedSettings.revision=draftRevision=1;
    draft=publishedDefaults;
    for(unsigned i=0;i<4;++i)game(publishedLibrary,i,covers[i][0],covers[i][1],covers[i][2],covers[i][3],true);
    game(publishedLibrary,4,"Dungeons II","XBOX","https://img.nvidiagrid.net/apps/100000011/ZZ/GAME_BOX_ART_01_preview-missing.jpg","",true);
    game(publishedLibrary,5,"Dungeons II","STEAM","","",true);
    publishedLibrary.state=CloudState::catalog;publishedLibrary.count=6;publishedLibrary.revision=1;
    for(unsigned i=0;i<4;++i)game(publishedCloud,i,covers[i][0],covers[i][1],covers[i][2],covers[i][3],i==0);
    for(unsigned i=0;i<10;++i)game(publishedCloud,4+i,extra[i][0],extra[i][1],"","",i==1);
    // Cyberpunk 2077 also on GOG and Epic; Dungeons II owned on Steam only, so Steam's logo comes first.
    game(publishedCloud,14,"Cyberpunk 2077","GOG","","",false);game(publishedCloud,15,"Cyberpunk 2077","EPIC","","",false);
    publishedCloud.state=CloudState::catalog;publishedCloud.count=16;publishedCloud.revision=1;publishedCloud.hasNext=true;
    publishedCloud.current=publishedLibrary.games[0];
    std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"Choose a game and store");
    if(name.rfind("signin",0)==0) {
        published=opennow::View{};
        publishedProviders=opennow::defaultProviderView();
        publishedProviders.loaded=true;
        publishedProviders.count=4;
        std::snprintf(publishedProviders.items[1].idpId,opennow::providerIdSize,"z6t8yLbASocZyaERyRoWvr4cm3P2lN7qZgqNqmPpJOs");
        std::snprintf(publishedProviders.items[1].code,opennow::providerCodeSize,"GCS");
        std::snprintf(publishedProviders.items[1].name,opennow::providerNameSize,"GFN.AM");
        publishedProviders.items[1].priority=16;
        std::snprintf(publishedProviders.items[2].idpId,opennow::providerIdSize,"QwbAt7Fqmb5vmdOCuXtIlAF3YOACR4rot7xirVFlnkE");
        std::snprintf(publishedProviders.items[2].code,opennow::providerCodeSize,"STR");
        std::snprintf(publishedProviders.items[2].name,opennow::providerNameSize,"StarHub");
        publishedProviders.items[2].priority=9;
        std::snprintf(publishedProviders.items[3].idpId,opennow::providerIdSize,"Q0g4IWPZrHIiXS2nh3I5fg59Aq09xhtd5xjd19nhJJM");
        std::snprintf(publishedProviders.items[3].code,opennow::providerCodeSize,"BPC");
        std::snprintf(publishedProviders.items[3].name,opennow::providerNameSize,"Brothers Pictures");
        publishedProviders.items[3].priority=19;
        if(name=="signin-partner") {
            selectedProviderIndex=1;
            publishedProviders.selected=1;
        } else if(name=="signin-code") {
            published.state=State::waiting;published.expiresIn=892;
            std::snprintf(published.code,sizeof(published.code),"K7QX-4MZP");
            std::snprintf(published.url,sizeof(published.url),"https://static-login.nvidia.com/service/gfn/pin");
            std::snprintf(published.qrUrl,sizeof(published.qrUrl),"https://static-login.nvidia.com/service/gfn/pin?code=FIXTURE");
        } else if(name=="signin-requesting") {
            published.state=State::requesting;std::snprintf(published.message,sizeof(published.message),"Checking saved NVIDIA login...");
        } else if(name=="signin-failed") {
            published.state=State::failed;std::snprintf(published.message,sizeof(published.message),"Unable to reach NVIDIA (preview fixture: curl error 6)");
        } else if(name=="signin-cleanup-warning"||name=="signin-signout-failed") {
            published.state=State::cancelled;published.canSignOut=name=="signin-signout-failed";
            std::snprintf(published.message,sizeof(published.message),"%s The cloud session may still be running; end it from another client.",
                published.canSignOut?"Could not remove saved login. Try signing out again.":"Signed out.");
        }
    } else if(name=="library-loading") {
        publishedLibrary=opennow::CloudView{};publishedLibrary.state=CloudState::loading;
    } else if(name=="library-scanning") {
        publishedLibrary.count=0;publishedLibrary.hasNext=true;publishedLibrary.page=12;
    } else if(name=="library-empty") {
        publishedLibrary.count=0;std::snprintf(publishedLibrary.message,sizeof(publishedLibrary.message),"No games in your library");
    } else if(name=="library-error") {
        publishedLibrary=opennow::CloudView{};publishedLibrary.state=CloudState::failed;
        std::snprintf(publishedLibrary.message,sizeof(publishedLibrary.message),"Library request failed (HTTP 503, preview fixture)");
    } else if(name=="library-page-error") {
        publishedLibrary.state=CloudState::failed;publishedLibrary.hasNext=true;
        std::snprintf(publishedLibrary.message,sizeof(publishedLibrary.message),"Library request failed (HTTP 502, preview fixture)");
        browsers[0].focus=5;browsers[0].pending=1;
    } else if(name=="browse"||name=="browse-row2"||name=="browse-long") {
        section=Section::browse;
        browsers[1].focus=name=="browse"?1:8;
        if(name=="browse-long") {
            game(publishedCloud,12,"Ultra Long Title: The Definitive Remastered Collector\xE2\x80\x99s Edition With Every Expansion","STEAM","","",false);
            game(publishedCloud,13,"Pok\xC3\xA9mon-free caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC \xFF bad UTF-8","EPIC GAMES STORE","","",false);
            browsers[1].focus=13;
        }
    } else if(name=="browse-loading-more") {
        section=Section::browse;publishedCloud.state=CloudState::loading;browsers[1].focus=13;browsers[1].target=1;browsers[1].pending=1;
    } else if(name=="search") {
        section=Section::browse;searchInput.open=true;std::snprintf(searchInput.text,sizeof(searchInput.text),"DUNGEONS");searchInput.selected=18;
    } else if(name=="detail"||name=="detail-hardware"||name=="detail-action"||name.rfind("tile-",0)==0) {
        detailOpen=true;detailSection=Section::library;detailChoice=name=="detail-hardware"?2:0;
        previewTileAvailable=name!="detail"&&name!="detail-hardware";
        using Stage=opennow::ui::HomeTile::Stage;
        auto& tile=publishedTile;
        tile.game=publishedLibrary.games[0];
        if(name=="tile-progress"){tile.stage=Stage::working;tile.step="Downloading the background";tile.percent=33;}
        if(name=="tile-success"){tile.stage=Stage::done;tile.ok=true;tile.message="Tile created. Rescan homebrew in ShadowMountPlus.";std::snprintf(tile.titleId,sizeof(tile.titleId),"PPSA99214");}
        if(name=="tile-failure"){tile.stage=Stage::done;tile.error=-2;tile.message="Could not download or write the game's artwork. Check connection and free space.";}
    } else if(name.rfind("settings",0)==0) {
        section=Section::settings;
        publishedSettings.saved=true;
        if(name=="settings-stream"){settingsContent=true;settingsRow=0;}
        if(name.rfind("settings-display",0)==0)settingsPane=SettingsPane::display;
        if(name=="settings-display-audio"){settingsContent=true;draft.audio_mode=opennow::audio::Mode::surround51;publishedAudio={8,6,6,false};}
        if(name=="settings-display-negotiated")publishedAudio={2,2,2,false};
        if(name=="settings-account"||name=="settings-account-partner"||name=="settings-signout"){settingsPane=SettingsPane::account;settingsContent=true;}
        if(name=="settings-account-partner")std::snprintf(published.providerName,sizeof(published.providerName),"GFN.AM");
        if(name=="settings-signout")confirmSignOut=true;
        if(name=="settings-account-plan"||name=="settings-stream-plan") {
            auto& plan=publishedSubscription;
            plan.loaded=true;std::snprintf(plan.tier,sizeof(plan.tier),"PERFORMANCE");
            plan.remainingMinutes=4470;plan.totalMinutes=6000;std::snprintf(plan.periodEnd,sizeof(plan.periodEnd),"2027-01-08");
            plan.storage=true;plan.storageTotalGb=200;plan.storageUsedGb=37.5;std::snprintf(plan.storageRegion,sizeof(plan.storageRegion),"Europe West");
            plan.profiles[0]={2560,1440,60};plan.profiles[1]={1920,1080,60};plan.profileCount=2;
        }
        if(name=="settings-account-plan"){settingsPane=SettingsPane::account;settingsContent=true;}
        if(name.rfind("settings-about",0)==0)settingsPane=SettingsPane::about;
        if(name=="settings-about-quiet"){closeConfirmWanted=false;settingsContent=true;settingsRow=0;}
        if(name=="settings-network"||name=="settings-network-error") {
            settingsPane=SettingsPane::network;settingsContent=true;
            publishedNetwork.count=2;
            std::snprintf(publishedNetwork.names[0],opennow::regionNameSize,"EU-WEST");
            std::snprintf(publishedNetwork.names[1],opennow::regionNameSize,"EU-CENTRAL");
            std::snprintf(publishedNetwork.endpoint,sizeof(publishedNetwork.endpoint),"https://eu-west.geforcenow.com/");
            std::snprintf(publishedNetwork.server,sizeof(publishedNetwork.server),"203.0.113.15:48010");
            if(name=="settings-network-error") {
                std::snprintf(publishedNetwork.preferred,sizeof(publishedNetwork.preferred),"EU-WEST");
                std::snprintf(publishedNetwork.error,sizeof(publishedNetwork.error),"Selected region could not be reached. Retry or choose Automatic in Settings > Network");
                publishedNetwork.endpoint[0]=0;
            }
        }
        if(name=="settings-controller"){settingsPane=SettingsPane::controller;settingsContent=true;draft.controller_left_deadzone=8;}
        if(name=="settings-save-error"){settingsContent=true;publishedSettings.saved=false;publishedSettings.saveError=28;}
        using opennow::ui::StreamRow;
        const auto custom=opennow::StreamSettings{2560,1440,90,75000,opennow::VideoMode::hevcMain10HdrHardware,opennow::QualityMode::original,opennow::NetworkPolicy::fixed};
        if(name.rfind("settings-stream-",0)==0){settingsContent=true;draft=custom;}
        if(name=="settings-stream-custom")settingsRow=static_cast<unsigned>(StreamRow::decoding);
        if(name=="settings-stream-software"){const auto before=draft;draft=opennow::ui::withHardware(draft,false,streamCaps());adjusted=opennow::ui::rowCount(opennow::ui::changedRows(before,draft)&~opennow::ui::rowBit(StreamRow::decoding));settingsRow=static_cast<unsigned>(StreamRow::decoding);}
        if(name=="settings-stream-editor"){settingsRow=static_cast<unsigned>(StreamRow::resolution);numberEdit=opennow::ui::beginEdit(StreamRow::resolution,draft);std::memcpy(numberEdit.digits+4,"1081",4);}
        if(name=="settings-stream-plan"){draft=opennow::settingsFor(StreamProfile::native_hdr120);settingsRow=static_cast<unsigned>(StreamRow::resolution);}
        if(name=="settings-stream-unqualified"){draft=opennow::settingsFor(StreamProfile::native_hdr120);settingsRow=static_cast<unsigned>(StreamRow::fps);}
        if(name=="settings-stream-fixed"){draft=opennow::settingsFor(StreamProfile::experimental);proposal=opennow::ui::withHardware(draft,true,streamCaps());proposal.network=opennow::NetworkPolicy::fixed;confirmFixed=true;settingsRow=static_cast<unsigned>(StreamRow::decoding);}
        if(name.rfind("settings-cache",0)==0){settingsPane=SettingsPane::cache;settingsContent=true;settingsRow=1;}
        if(name=="settings-cache-clear")confirmClear=true;
    } else if(name=="close-confirm") {
        confirmClose=true;
    } else if(name=="starting") {
        publishedCloud.state=CloudState::starting;
        std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"Starting cloud session...");
    } else if(name=="resuming") {
        publishedCloud.state=CloudState::starting;publishedCloud.resuming=true;
        std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"Looking for the cloud session left running...");
    } else if(name=="queued-ad") {
        publishedCloud.state=CloudState::queued;publishedSession=true;publishedCloud.queuePosition=3;publishedCloud.adsRequired=true;previewQueueAd=true;
        std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"Free tier: ads play while you wait - queue position 3");
    } else if(name=="queued") {
        publishedCloud.state=CloudState::queued;publishedSession=true;publishedCloud.queuePosition=3;
        std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"Waiting for server allocation - queue position 3");
    } else if(name=="connecting") {
        publishedCloud.state=CloudState::ready;publishedSession=true;publishedStream=true;
        std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"Negotiating secure media connection");
    } else if(name.rfind("keyboard",0)==0) {
        publishedCloud.state=CloudState::ready;publishedSession=true;publishedStream=true;publishedInputReady=name!="keyboard-waiting";
        keyboard.show();
        keyboard.selected=33;
        if(name=="keyboard-modifiers"){keyboard.caps=true;keyboard.ctrl=true;keyboard.selected=30;}
    } else if(name.rfind("overlay-",0)==0) {
        publishedCloud.state=CloudState::ready;publishedSession=true;publishedStream=true;publishedInputReady=name!="overlay-waiting";previewVideo=true;
        launcher.active=name!="overlay-keyboard-only";
        if(name=="overlay-keyboard"||name=="overlay-keyboard-only"||name=="overlay-waiting"){keyboard.show();keyboard.selected=33;keyboard.shift=name=="overlay-keyboard";}
    } else if(name=="cleanup-failed") {
        publishedCloud.state=CloudState::failed;publishedSession=true;publishedStreamFailure=true;publishedCloud.stopFailed=true;
        std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"WebRTC: failed | Cleanup: Unable to stop cloud session");
    } else if(name=="stream-ended-resumable") {
        publishedCloud.state=CloudState::failed;publishedSession=true;publishedStreamFailure=true;
        std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"WebRTC: closed | Session retained");
    } else if(name=="stream-ended") {
        publishedStreamFailure=true;
        std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"Signaling disconnected; cloud session stopped");
    } else if(name=="launch-failed"||name=="launch-failed-reported") {
        publishedCloud.state=CloudState::failed;publishedCloud.launchError=true;
        std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"INTERNAL_ERROR_STATUS (statusCode 4, preview fixture)");
        if(name=="launch-failed-reported")publishReport(ReportStage::sent,previewReportCode,nullptr,1);
    }
    if(name=="launch-not-entitled"||name=="launch-not-entitled-steam") {
        hasLastLaunch=name=="launch-not-entitled"; // the Steam scene shows the forwarded case: no retry
        publishedCloud.state=CloudState::failed;publishedCloud.launchError=publishedCloud.notEntitled=true;
        publishedCloud.current=publishedCloud.games[name=="launch-not-entitled"?4:5];
        std::snprintf(publishedCloud.message,sizeof(publishedCloud.message),"HTTP 403 code 18 / ENTITLEMENT_FAILURE_STATUS 8A910006 / unified -1970208762 / session 0");
    }
    if(name=="library-report-notice")
        {publishedNoticeCount=1;std::snprintf(publishedNotices[0].text,sizeof(publishedNotices[0].text),"Report OPN-7K2Q9M: fixed in OpenNOW 0.4.6. The classic decoder now falls back to SDR on this firmware.");}
    browsers[0].revision=publishedLibrary.revision;browsers[1].revision=publishedCloud.revision;
    static opennow::art::Cache cache(previewFetch,nullptr,"build/preview-cache");
    artCache=&cache;
    if(name=="settings-cache-off"){artworkWanted=false;cache.setDiskEnabled(false);}
    const auto& primed=section==Section::browse?publishedCloud:publishedLibrary;
    for(unsigned i=0;i<primed.count;++i) {
        cache.want(primed.games[i].art,opennow::art::Kind::tile,1);
        cache.want(primed.games[i].hero,opennow::art::Kind::hero,1);
    }
    if(name!="library-art-loading")while(cache.step()){}
    if(name.rfind("settings-cache",0)==0) {
        for(unsigned i=0;i<4;++i){cache.want(covers[i][2],opennow::art::Kind::tile,2);cache.want(covers[i][3],opennow::art::Kind::hero,2);}
        while(cache.step()){}
    }
    const char* frames=std::getenv("OPENNOW_PREVIEW_FRAMES");
    if(const char* hz=std::getenv("OPENNOW_PREVIEW_HZ"))previewHz=std::max(1UL,std::strtoul(hz,nullptr,10));
    parsePreviewScript(std::getenv("OPENNOW_PREVIEW_INPUT"));
    previewPad=true;
    ps5::demo::runFrames(draw,frames?static_cast<unsigned>(std::strtoul(frames,nullptr,10)):2*previewHz,previewStep,
                         std::getenv("OPENNOW_PREVIEW_OUT"),"build/preview.ppm",frames!=nullptr);
    return 0;
#else
    storageError=opennow::appStorage::initialize();
    opennow::gpu::initialize();
    audioCapacity=opennow::Media::availableAudioChannels();
    publishedAudio.capacity=audioCapacity;
    {char note[96];std::snprintf(note,sizeof(note),"AUDIO startup port probe: %u channels",audioCapacity);opennow_media_note(note);}
    sceNetInit(); sceUserServiceInitialize(nullptr); scePadInit();
    opennow::physical::Devices::preload();
    {
        int language=-1;
        if(sceSystemServiceParamGetInt(1,&language)==0)keyboardLayout=opennow::physical::layoutForLanguage(language);
        physicalKeys.altGr=opennow::physical::altGrLayout(keyboardLayout);
        keyboard.azerty=std::strcmp(keyboardLayout,"fr-FR")==0;
        char note[96];std::snprintf(note,sizeof(note),"INPUT system language=%d keyboardLayout=%s",language,keyboardLayout);
        opennow_media_note(note);
    }
    activeHttp=new opennow::Http;
    static opennow::art::Cache cache(opennow::art::httpsFetch,nullptr,storageError?nullptr:OPENNOW_ARTWORK_CACHE_PATH);
    {
        opennow::settingsFile::Saved saved;
        if(opennow::settingsFile::load(OPENNOW_SETTINGS_PATH,saved)==opennow::settingsFile::Status::loaded){artworkWanted=saved.artworkCache;closeConfirmWanted=saved.confirmClose;}
        opennow::storeChoices::load(OPENNOW_STORE_CHOICES_PATH,storeChoices);
        cache.setDiskEnabled(artworkWanted);
    }
    void* thread=nullptr;
    void* artThread=nullptr;
    void* attributes=nullptr;
    int threadResult=scePthreadAttrInit(&attributes);
    if(threadResult==0) {
        // TLS and session negotiation have nested bounded buffers.
        threadResult=scePthreadAttrSetstacksize(&attributes,2*1024*1024);
        if(threadResult==0) threadResult=scePthreadCreate(&thread,&attributes,worker,nullptr,"opennow-auth");
        scePthreadAttrDestroy(&attributes);
    }
    if (threadResult!=0) {
        published.state=State::failed;
        std::snprintf(published.message,sizeof(published.message),"Could not start networking worker");
    }
    int artResult=-1;
    if(cache.ready()&&activeHttp->ready()&&scePthreadAttrInit(&attributes)==0) {
        artResult=scePthreadAttrSetstacksize(&attributes,1024*1024);
        if(artResult==0)artResult=scePthreadCreate(&artThread,&attributes,&opennow::art::Cache::run,&cache,"opennow-art");
        scePthreadAttrDestroy(&attributes);
    }
    if(artResult==0)artCache=&cache;
    ps5::demo::run(draw,"OpenNOW PS5 prototype");
    cache.requestStop();
    tileCancel.store(true);
    if(tileThread)(void)scePthreadJoin(tileThread,nullptr);
    reportStop.store(true);  // a status check or send in flight stops instead of holding the exit
    if(reportThread)(void)scePthreadJoin(reportThread,nullptr);
    if(artResult==0)(void)scePthreadJoin(artThread,nullptr);
    if(threadResult==0)(void)scePthreadJoin(thread,nullptr);
    artCache=nullptr;
    opennow::gpu::shutdown();
    if(pad>=0){const PS5_PadVibration stopped{};(void)scePadSetVibration(pad,&stopped);(void)scePadClose(pad);}
    delete activeHttp;activeHttp=nullptr;
    (void)sceSystemServiceLoadExec("exit",nullptr);
    // Do not return through the native C runtime if the system rejects exit.
    for(;;)sceKernelUsleep(1000000);
#endif
}
