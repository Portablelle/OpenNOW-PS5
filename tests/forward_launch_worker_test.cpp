// SPDX-License-Identifier: GPL-3.0-or-later
#define main preview_entry
#include "../src/main.cpp"
#undef main
#include "vendor/cJSON.h"
#include <cassert>
#include <chrono>
#include <filesystem>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace {
std::string testRoot;
unsigned scenario=0,lookups=0,catalogs=0,launches=0,networkTests=0,sessionLists=0,deletes=0,subscriptions=0;
unsigned removalAttempts=0,signOutStage=0,recoveryInfos=0;
unsigned regionStage=0,languageFetches=0;
unsigned launchStage=0,discoveries=0,expiryStage=0;
std::string authorizeBody;
bool manualRegionChecked=false;
bool launchRecoveryScenario() {return scenario==11||scenario==12;}
bool syncScenario() {return scenario>=17&&scenario<=19;} // during a sync refresh the game moves (17), leaves (18) or the refresh fails (19)
unsigned storeSyncs=0;
bool catalogLaunchScenario() {return launchRecoveryScenario()||scenario==15;}
bool expiryScenario() {return scenario==14||scenario==15;} // 14: forwarded launch, 15: normal launcher
bool onlyPartnerAOffered() {
    auto view=publishedProviders;opennow::lockProvider(view,publishedSessionProvider);
    return view.count==1&&!std::strcmp(opennow::selectedProvider(view).idpId,"partner_A")&&!std::strcmp(opennow::selectedProvider(view).name,"Partner A");
}
std::atomic_uint refreshes{0};
std::uint64_t clockUs=1000000;
std::chrono::steady_clock::time_point deadline;
std::atomic_bool verified{false};
bool seed=true,startedSignIn=false,escaped=false,stopped=false;
const char* allocationOrigin() {return scenario==0?"https://east.geforcenow.com/":"https://test.geforcenow.com/";}
const char* mapPath(const char* path,std::string& out) {
    if(!std::strcmp(path,OPENNOW_LEGACY_ACCOUNT_PATH)){out=testRoot+"/legacy-missing";return out.c_str();}
    if(!std::strcmp(path,"/download0")){out=testRoot;return out.c_str();}
    const std::size_t prefix=std::strlen(OPENNOW_STORAGE_ROOT);
    assert(!std::strncmp(path,OPENNOW_STORAGE_ROOT,prefix));out=testRoot+(path+prefix);return out.c_str();
}
opennow::Response reply(const char* body,long status=200) {return {status,const_cast<char*>(body),std::strlen(body),nullptr};}
const char* challenge=R"({"device_code":"fixture-device","user_code":"TEST","verification_uri":"https://login.nvidia.com/activate","interval":5})";
const char* serverInfo=R"({"requestStatus":{"statusCode":1,"serverId":"GFN-PC"},"metaData":[{"key":"local-region","value":"west"},{"key":"gfn-regions","value":"west,east"},{"key":"west","value":"https://west.geforcenow.com/"},{"key":"east","value":"https://east.geforcenow.com/"}]})";
const char* existingSeat=R"({"sessionId":"fixture-existing","status":2,"sessionRequestData":{"appId":43,"internalTitle":"Another game","streamerVersion":1,"secureRTSPSupported":false,"sdrHdrMode":0,"clientRequestMonitorSettings":[{"widthInPixels":1280,"heightInPixels":720,"framesPerSecond":30}],"requestedStreamingFeatures":{"codec":1,"bitDepth":0,"chromaFormat":0,"maxBitrateKbps":20000,"audioChannelCount":2},"metaData":[{"key":"GSStreamerType","value":"WebRTC"}]}})";
std::int64_t native(std::int64_t value) {return value<0?static_cast<std::int32_t>(0x80020000U|errno):value;}
}
extern "C" {
void opennow_refresh_start_failed(void) {}
int sceKernelOpen(const char* path,int flags,unsigned mode) {
    if(scenario==16&&(flags&O_CREAT)&&!std::strncmp(path,OPENNOW_SESSION_PATH,std::strlen(OPENNOW_SESSION_PATH))){errno=ENOSPC;return static_cast<int>(native(-1));}
    std::string mapped;return static_cast<int>(native(::open(mapPath(path,mapped),flags,mode)));}
std::int64_t sceKernelRead(int fd,void* data,std::size_t size) {return native(::read(fd,data,size));}
std::int64_t sceKernelWrite(int fd,const void* data,std::size_t size) {return native(::write(fd,data,size));}
int sceKernelClose(int fd) {return static_cast<int>(native(::close(fd)));}
int sceKernelFsync(int fd) {return static_cast<int>(native(::fsync(fd)));}
int sceKernelFchmod(int fd,unsigned mode) {return static_cast<int>(native(::fchmod(fd,mode)));}
int sceKernelRename(const char* from,const char* to) {std::string a,b;return static_cast<int>(native(::rename(mapPath(from,a),mapPath(to,b))));}
int sceKernelUnlink(const char* path) {
    if(scenario==8&&!std::strcmp(path,OPENNOW_ACCOUNT_PATH)&&++removalAttempts<=2){errno=EACCES;return static_cast<int>(native(-1));}
    std::string mapped;return static_cast<int>(native(::unlink(mapPath(path,mapped))));
}
int sceKernelMkdir(const char* path,unsigned mode) {std::string mapped;return static_cast<int>(native(::mkdir(mapPath(path,mapped),mode)));}
unsigned long long sceKernelGetProcessTime() {return clockUs;}
int sceKernelUsleep(unsigned) {
    // Scenarios 14 and 15 need time left for a second sign-in once the first login has expired.
    if(clockUs<(expiryStage?90000000:50000000))clockUs+=1000000;
    assert(std::chrono::steady_clock::now()<deadline);
    std::this_thread::yield();
    if(scenario==2&&!startedSignIn) {
        assert(!refreshes&&!lookups&&!catalogs&&!launches&&published.state==State::idle);
        startedSignIn=true;command.store(1);
    }
    if(scenario==3&&!escaped) {
        assert(published.state==State::requesting&&!lookups&&!catalogs&&!launches);
        escaped=true;submit(18,{});
    }
    if(scenario==4&&publishedCloud.launchError&&!escaped) {
        assert(!catalogs&&!launches);escaped=true;submit(18,{});
    }
    if(scenario==5&&publishedCloud.launchError&&!escaped) {
        assert(publishedCloud.sessionConflict&&!publishedSession&&!catalogs&&launches==1&&!deletes);
        assert(!std::strcmp(publishedCloud.message,"A cloud session is already active. Resume or stop it before launching another game"));
        escaped=true;submit(18,{});
    }
    if(scenario<=2&&launches) {
        opennow::sessionFile::Saved saved;
        assert(!publishedStreamFailure&&opennow::sessionFile::load(OPENNOW_SESSION_PATH,"fixture-user",saved)==opennow::sessionFile::Status::loaded);
        assert(saved.settings==publishedLaunch&&!std::strcmp(saved.sessionId,"fixture-new"));
        command.store(10);
    }
    if(scenario==16&&publishedStreamFailure) {
        // The resume profile could not be saved: the stream never starts, and the held session is a failed launch.
        assert(publishedStartFailure&&publishedSession&&std::strstr(publishedCloud.message,"Could not save the session resume profile"));
        command.store(10);
    }
    if(scenario==7&&launches&&!escaped){assert(publishedSession);escaped=true;command.store(11);}
    if(scenario==7&&published.state==State::cancelled) {
        assert(!publishedSession&&!published.canSignOut&&std::strstr(published.message,"may still be running"));
        assert(!std::filesystem::exists(testRoot+"/account.bin"));command.store(10);
    }
    if(scenario==8&&launches&&signOutStage==0){signOutStage=1;command.store(11);}
    else if(scenario==8&&published.state==State::cancelled) {
        assert(!publishedSession&&deletes==1);
        if(signOutStage<=2) {
            assert(published.canSignOut&&std::strstr(published.message,"Could not remove saved login")&&std::strstr(published.message,"may still be running"));
            assert(std::filesystem::exists(testRoot+"/account.bin"));++signOutStage;command.store(11);
        } else if(signOutStage==3) {
            assert(!published.canSignOut&&std::strstr(published.message,"may still be running"));
            signOutStage=4;command.store(1);
        } else if(signOutStage==5) {
            assert(!published.canSignOut&&!std::strstr(published.message,"may still be running"));
            signOutStage=6;command.store(10);
        }
    }
    if(scenario==8&&signOutStage==4&&published.state==State::waiting){signOutStage=5;command.store(11);}
    if(scenario==9&&publishedCloud.launchError&&!escaped){escaped=true;submit(15,{});}
    if(scenario==9&&sessionLists==3) {
        assert(recoveryInfos==1&&!publishedCloud.launchError&&!publishedSession&&launches==1);command.store(10);
    }
    if(scenario==10&&catalogs==2&&regionStage==0) {
        regionStage=1;Request request;request.regionRequest=42;
        std::snprintf(request.region,sizeof(request.region),"east");submit(20,request);
    } else if(scenario==10&&publishedNetwork.selectionRequest==42) {
        opennow::settingsFile::Saved saved;
        assert(opennow::settingsFile::load(OPENNOW_SETTINGS_PATH,saved)==opennow::settingsFile::Status::loaded);
        assert(!std::strcmp(saved.region,"east")&&!std::strcmp(publishedNetwork.preferred,"east"));
        assert(!publishedNetwork.saveError&&manualRegionChecked&&!std::strcmp(publishedNetwork.endpoint,"https://east.geforcenow.com/"));
        assert(saved.settings.bitrate_kbps==20000&&saved.artworkCache);
        regionStage=2;command.store(10);
    }
    if(catalogLaunchScenario()&&catalogs==2&&launchStage==0){launchStage=1;submit(5,{0,0});}
    else if(launchRecoveryScenario()&&launchStage==1&&publishedCloud.launchError) {
        launchStage=2;escaped=true;Request retry{scenario==12?0:1,0};
        if(scenario==12){retry.hasSettings=true;retry.settings.width=1601;}
        submit(5,retry);
    }
    else if(scenario==11&&launchStage==2&&sessionLists==3) {
        assert(publishedCloud.sessionConflict&&!publishedSession&&publishedCloud.launchError);
        assert(!std::strcmp(publishedCloud.current.id,"43")&&launches==1&&!deletes);
        launchStage=3;command.store(10);
    }
    else if(scenario==12&&launchStage==2&&publishedLaunch.width==1601) {
        assert(publishedCloud.launchError&&!publishedSession&&launches==1&&!sessionLists&&!deletes);
        launchStage=3;command.store(10);
    }
    if(expiryScenario()&&expiryStage==0&&published.state==State::failed) {
        // The login expired while partner A's seat is held: a sign-in asking for partner B stays on A.
        assert(launches==1&&publishedSession&&!std::strcmp(publishedSessionProvider.idpId,"partner_A")&&!std::strcmp(publishedSessionProvider.name,"Partner A"));
        // The normal launcher has discovered both partners by now, and still offers A only.
        if(scenario==15)assert(!forwardLaunchMode.load()&&discoveries==1&&publishedProviders.loaded&&publishedProviders.count==3&&onlyPartnerAOffered());
        expiryStage=1;Request other;
        std::snprintf(other.providerId,sizeof(other.providerId),"partner_B");std::snprintf(other.providerName,sizeof(other.providerName),"Partner B");
        submit(1,other);
    } else if(expiryScenario()&&expiryStage==1&&published.state==State::authenticated) {
        assert(authorizeBody.ends_with("&idp_id=partner_A")&&!std::strcmp(published.providerName,"Partner A"));
        assert(publishedSession&&!deletes);
        if(scenario==15)assert(publishedProviders.count==3&&onlyPartnerAOffered());
        expiryStage=2;command.store(10);
    }
    if(syncScenario()&&catalogs==2&&launchStage==0){launchStage=1;submit(24,{0});}
    if(scenario==17&&launches)command.store(10);
    // Refreshing the language list is its own command: it neither syncs the stores nor reloads the library.
    if(scenario==6&&catalogs==2&&languageFetches==1){submit(25,{});return 0;}
    if((scenario==18||scenario==19)&&publishedCloud.launchError) {
        assert(!launches&&std::strstr(publishedCloud.message,scenario==18?"the game list changed":"the library refresh failed"));command.store(10);
    }
    if(scenario>=3&&scenario!=10&&!catalogLaunchScenario()&&!syncScenario()&&catalogs==2)command.store(10);
    return 0;
}
}
namespace ps5::demo {void requestStop() noexcept {stopped=true;}}
namespace opennow::gpu {
bool settingsAvailable(const StreamSettings& settings) noexcept {return validateSettings(settings)==SettingsError::none&&!settings.hardware();}
StreamSettings bestSettings() noexcept {return settingsFor(StreamProfile::compatibility);}
}
namespace opennow {
Http::Http() noexcept {buffer_=reinterpret_cast<char*>(this);}
Http::~Http()=default;
bool Http::resolves(void*,const char*) noexcept {return true;}
bool Http::allowCloudEndpoint(void*,const char* url) noexcept {
    assert(!std::strcmp(url,"https://test.geforcenow.com/")||!std::strcmp(url,"https://west.geforcenow.com/")||!std::strcmp(url,"https://east.geforcenow.com/"));
    return true;
}
Response Http::request(void*,const char* method,const char* url,const char* body,const char* bearer,const char* device) noexcept {
    if(std::strstr(url,"/device/authorize")){authorizeBody=body;return reply(challenge);}
    if(std::strstr(url,"/token")) {
        if(!seed) {
            ++refreshes;
            if((scenario==1||scenario==3)&&refreshes<=2)return reply("{}",503);
            if(expiryScenario()&&refreshes==1)return reply(R"({"access_token":"fixture-access","id_token":"fixture-cloud","refresh_token":"fixture-refresh","expires_in":60})");
            if(expiryScenario()&&refreshes<=3)return reply(R"({"error":"invalid_grant"})",400);
        }
        return reply(R"({"access_token":"fixture-access","id_token":"fixture-cloud","refresh_token":"fixture-refresh","expires_in":3600})");
    }
    if(std::strstr(url,"/userinfo")){if(!seed)verified=true;return reply(R"({"sub":"fixture-user"})");}
    if(std::strstr(url,"/client_token"))return reply(R"({"client_token":"fixture-client"})");
    if(scenario==13&&!startedSignIn) {
        // Partner discovery runs behind a sign-in screen that is already usable; Sign in cancels it.
        assert(!std::strcmp(url,providerDiscoveryUrl)&&published.state==State::idle&&publishedProviders.loading);
        ++discoveries;startedSignIn=escaped=true;
        submit(1,{});assert(activeHttp->cancelled);
        return {0,nullptr,0,"Request cancelled"};
    }
    assert(verified);
    if(std::strstr(url,"serviceUrls")) {
        assert(!std::strcmp(method,"GET")&&!body&&!bearer&&!device);
        if(expiryScenario()) {
            if(publishedProviders.loading)++discoveries;
            return reply(R"({"gfnServiceInfo":{"gfnServiceEndpoints":[{"idpId":"partner_A","streamingServiceUrl":"https://test.geforcenow.com/"},{"idpId":"partner_B","streamingServiceUrl":"https://partner-b.geforcenow.com/"}]}})");
        }
        return reply(R"({"gfnServiceInfo":{"gfnServiceEndpoints":[{"idpId":"PDiAhv2kJTFeQ7WOPqiQ2tRZ7lGhR2X11dXvM4TZSxg","streamingServiceUrl":"https://test.geforcenow.com/"}]}})");
    }
    if(!std::strcmp(url,publicGraphqlUrl)) {
        // Anonymous, and only from the signed-in launcher: it must not delay Sign in or a forwarded launch.
        assert(!std::strcmp(method,"POST")&&!bearer&&!device&&published.state==State::authenticated&&!forwardLaunchMode.load());
        ++languageFetches;return reply(R"({"data":{"overallGfnSupportedLanguages":[{"language":"en_US"},{"language":"ru_RU"}]}})");
    }
    if(std::strstr(url,"als.geforcenow.com")){++storeSyncs;return reply("{}",503);}
    assert(bearer&&!std::strcmp(bearer,"fixture-cloud")&&device&&std::strlen(device)==36);
    assert(std::strcmp(method,"PUT")&&"Forwarder escape must not resume another cloud game");
    if(std::strstr(url,"https://mes.geforcenow.com/v4/subscriptions?")) {
        // The plan is read once the catalog has loaded, never while a forwarded launch runs.
        assert(!std::strcmp(method,"GET")&&!body&&catalogs>=1&&!forwardLaunchMode.load());
        assert(std::string(url).ends_with("&userId=fixture-user"));
        ++subscriptions;return reply(R"({"membershipTier":"ULTIMATE","features":{"resolutions":[]}})");
    }
    if(std::strstr(url,"serverInfo")){
        if(scenario==9&&escaped)++recoveryInfos;
        if(scenario==10&&!std::strcmp(url,"https://east.geforcenow.com/v2/serverInfo"))manualRegionChecked=true;
        return reply(serverInfo);
    }
    if(std::strstr(url,"graphql")) {
        if(std::strstr(body,"variantIds")) {
            ++lookups;assert(!catalogs&&forwardLaunchMode.load());
            if(scenario==4)return reply(R"({"data":{"apps":{"items":[]}}})");
            return reply(R"({"data":{"apps":{"items":[{"title":"Fixture","gfn":{"playabilityState":"PLAYABLE"},"variants":[{"id":"42","appStore":"XBOX","gfn":{"status":"AVAILABLE","library":{"status":"MANUAL"}}}]}]}}})");
        }
        if(std::strstr(body,"userAccount"))return reply(R"({"data":{"userAccount":{"storesData":[{"store":"STEAM"}]}}})");
        ++catalogs;assert((escaped||syncScenario()||scenario==6||scenario==10||catalogLaunchScenario())&&!forwardLaunchMode.load());
        if(syncScenario()&&catalogs==3) {
            // Launch 42 while the refresh runs; the new list has it one place further down, or not at all.
            struct ::Request launch{0,1};std::snprintf(launch.gameId,sizeof(launch.gameId),"42");submit(5,launch);
            if(scenario==19)return reply("{}",503);
            return reply(scenario==17?
                R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[{"title":"New game","variants":[{"id":"41","appStore":"STEAM","gfn":{"library":{"status":"PLATFORM_SYNC"}}}]},{"title":"Game A","variants":[{"id":"42","appStore":"XBOX","gfn":{"library":{"status":"MANUAL"}}}]}]}}})":
                R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[{"title":"New game","variants":[{"id":"41","appStore":"STEAM","gfn":{"library":{"status":"PLATFORM_SYNC"}}}]}]}}})");
        }
        if(catalogLaunchScenario()||syncScenario())return reply(R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[{"title":"Game A","variants":[{"id":"42","appStore":"XBOX","gfn":{"library":{"status":"MANUAL"}}}]},{"title":"Game B","variants":[{"id":"43","appStore":"XBOX","gfn":{"library":{"status":"MANUAL"}}}]}]}}})");
        return reply(R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[]}}})");
    }
    if(std::string(url)==std::string(allocationOrigin())+"v2/nettestsession") {
        assert(!std::strcmp(method,"POST")&&!launches&&((catalogLaunchScenario()&&catalogs==2&&!lookups)||(scenario==17&&catalogs==3)||(lookups==1&&!catalogs)));
        ++networkTests;
        return reply(R"({"requestStatus":{"statusCode":1},"netTestSession":{"sessionId":"fixture-net"}})");
    }
    if(!std::strcmp(method,"GET")&&std::string(url).ends_with("/v2/session")) {
        assert(scenario!=12&&"Invalid launch settings must be rejected before recovery requests");
        assert((escaped||scenario==6)&&(scenario==9||!forwardLaunchMode.load()));++sessionLists;
        if(scenario==11)return reply(R"({"requestStatus":{"statusCode":1},"sessions":[{"sessionId":"fixture-existing","status":2,"sessionRequestData":{"appId":42}}]})");
        if(scenario==5&&!std::strcmp(url,"https://test.geforcenow.com/v2/session")) {
            static std::string response=std::string(R"({"requestStatus":{"statusCode":1},"sessions":[)")+existingSeat+"]}";
            return reply(response.c_str());
        }
        return reply(R"({"requestStatus":{"statusCode":1},"sessions":[]})");
    }
    if(!std::strcmp(method,"GET")&&!std::strcmp(url,"https://test.geforcenow.com/v2/session/fixture-existing")) {
        static std::string response=std::string(R"({"requestStatus":{"statusCode":1},"session":)")+existingSeat+"}";
        return reply(response.c_str());
    }
    if(!std::strcmp(method,"POST")&&std::string(url)==std::string(allocationOrigin())+"v2/session?keyboardLayout=en-US_qwerty&languageCode=en_US") {
        ++launches;assert((catalogLaunchScenario()&&catalogs==2&&!lookups)||(scenario==17&&catalogs==3)||(lookups==1&&!catalogs));
        auto* root=cJSON_Parse(body);assert(root);
        const auto* request=cJSON_GetObjectItemCaseSensitive(root,"sessionRequestData");
        assert(cJSON_GetObjectItemCaseSensitive(request,"appId")->valueint==42);
        assert(!std::strcmp(cJSON_GetObjectItemCaseSensitive(request,"networkTestSessionId")->valuestring,"fixture-net"));
        const auto* features=cJSON_GetObjectItemCaseSensitive(request,"requestedStreamingFeatures");
        assert(cJSON_GetObjectItemCaseSensitive(features,"maxBitrateKbps")->valueint==20000);cJSON_Delete(root);
        if(scenario==5)return reply(R"({"requestStatus":{"statusCode":11},"otherUserSessions":[{"sessionId":"fixture-existing","status":2,"sessionRequestData":{"appId":43}}]})",403);
        if(scenario==9||launchRecoveryScenario())return reply("{}",500);
        return reply(R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-new","status":0}})");
    }
    if(expiryScenario()&&!std::strcmp(method,"GET")&&!std::strcmp(url,"https://test.geforcenow.com/v2/session/fixture-new"))
        return reply(R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-new","status":0}})");
    assert(!std::strcmp(method,"DELETE")&&std::string(url)==std::string(allocationOrigin())+"v2/session/fixture-new");
    ++deletes;return reply("{}",scenario==7||scenario==8?401:200);
}
}
static void runScenario(unsigned value) {
    scenario=value;
    char root[]="/tmp/opennow-forward-worker-XXXXXX";assert(mkdtemp(root));testRoot=root;
    auto settings=opennow::settingsFor(StreamProfile::quality);settings.bitrate_kbps=20000;
    opennow::settingsFile::Saved saved{true,settings,true};
    if(scenario==0)std::snprintf(saved.region,sizeof(saved.region),"east");
    assert(!opennow::settingsFile::save(OPENNOW_SETTINGS_PATH,saved));
    opennow::Http http;activeHttp=&http;
    if(scenario!=2&&scenario!=13) {
        opennow::Login login(opennow::Http::request,&http,OPENNOW_ACCOUNT_PATH);
        if(expiryScenario())login.begin("00000000-0000-4000-8000-000000000000",0,"partner_A","Partner A");
        else login.begin("00000000-0000-4000-8000-000000000000",0);login.tick(5);
        assert(login.view().sessionSaved);
    }
    seed=false;
    deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    const char* args[]={"--gfn-app-id","42","--store","XBOX"};
    launchArgs=opennow::forwarder::parseLaunchArgs(4,args);forwardLaunchMode.store(true);
    if(scenario==6||scenario==10||scenario==13||catalogLaunchScenario()||syncScenario()){launchArgs={};forwardLaunchMode.store(false);}
    worker(nullptr);assert(stopped);
    if(scenario<=2)assert(launches==1&&lookups==1&&networkTests==1&&!catalogs&&!sessionLists&&deletes==1&&publishedLaunch==settings);
    if(scenario==1)assert(refreshes==3);
    if(scenario==3)assert(!lookups&&!launches&&catalogs==2&&refreshes==3);
    if(scenario==4)assert(lookups==1&&!launches&&catalogs==2);
    if(scenario==3||scenario==4)assert(!sessionLists&&!networkTests&&!deletes);
    if(scenario==5)assert(lookups==1&&launches==1&&networkTests==1&&catalogs==2&&!publishedSession&&!sessionLists&&!deletes);
    if(scenario==6)assert(!lookups&&!launches&&!networkTests&&catalogs==2&&!sessionLists&&!deletes);
    if(scenario<=2)assert(!subscriptions&&!languageFetches);
    if(scenario==6)assert(languageFetches==2&&!storeSyncs&&publishedLanguages.loaded&&!publishedLanguages.loading&&publishedLanguages.count==2);
    if(scenario==6)assert(subscriptions==1&&publishedSubscription.loaded&&!std::strcmp(publishedSubscription.tier,"ULTIMATE"));
    if(scenario==7)assert(launches==1&&lookups==1&&networkTests==1&&deletes==1&&!publishedSession);
    if(scenario==8)assert(signOutStage==6&&deletes==1&&removalAttempts==4);
    if(scenario==16)assert(launches==1&&deletes==1&&!catalogs);
    if(scenario==9)assert(launches==1&&lookups==1&&networkTests==1&&sessionLists==3&&recoveryInfos==1&&!deletes);
    if(scenario==10)assert(regionStage==2&&manualRegionChecked&&catalogs==2&&!lookups&&!launches&&!networkTests&&!sessionLists&&!deletes);
    if(scenario==11)assert(launchStage==3&&launches==1&&catalogs==2&&!lookups&&!deletes&&!publishedSession);
    if(scenario==12)assert(launchStage==3&&launches==1&&catalogs==2&&!lookups&&!sessionLists&&!deletes&&!publishedSession);
    if(syncScenario())assert(languageFetches==1&&storeSyncs==1&&catalogs==3&&launches==(scenario==17?1:0));
    if(expiryScenario())assert(expiryStage==2&&launches==1&&deletes==1);
    if(scenario==14)assert(lookups==1&&!catalogs&&!discoveries);
    if(scenario==15)assert(!lookups&&catalogs==2&&discoveries==1);
    if(scenario==13)assert(discoveries==1&&catalogs==2&&!publishedProviders.loading&&!*publishedProviders.error&&!activeHttp->cancelled);
    assert(std::filesystem::exists(testRoot+"/account.bin")== (scenario!=7&&scenario!=8));
    assert(!std::filesystem::exists(testRoot+"/session.bin"));
    std::filesystem::remove_all(testRoot);
}
int main() {
    for(unsigned scenario=0;scenario<20;++scenario) {
        const pid_t child=fork();assert(child>=0);
        if(!child){runScenario(scenario);std::exit(0);}
        int status=0;assert(waitpid(child,&status,0)==child&&WIFEXITED(status)&&WEXITSTATUS(status)==0);
    }
    std::puts("forward worker auth, refresh, saved settings and normal-launcher escape tests passed");
}
