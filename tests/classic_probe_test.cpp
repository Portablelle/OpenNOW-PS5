// SPDX-License-Identifier: GPL-3.0-or-later
#include "classic_probe.hpp"
#include "classic_media.hpp"
#include <tuple>
#include "vendor/cJSON.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
using namespace opennow;
namespace {
Response reply(const char* body,long status=200){return {status,const_cast<char*>(body),std::strlen(body),nullptr};}
struct Mock {
    std::vector<std::string> calls,notes,trusted;
    std::string createBody;std::vector<std::string> createBodies;
    std::vector<const char*> creates;unsigned createIndex=0; // per-POST answers (else "created")
    const char* created=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":1,"seatSetupInfo":{"seatSetupStep":1},"sessionControlInfo":{"ip":["203.0.113.50"],"port":443}}})";
    long createStatus=200;
    std::vector<const char*> polls;unsigned pollIndex=0;
    long deleteStatus=200,firstDeleteStatus=0;
    unsigned sleeps=0;
    std::string putUrl,putBody;long putStatus=200;const char* putReply=R"({"requestStatus":{"statusCode":1}})";
};
Response request(void* p,const char* method,const char* url,const char* body,const char*,const char*) {
    auto& m=*static_cast<Mock*>(p);
    m.calls.emplace_back(std::string(method)+" "+url);
    if(!std::strcmp(method,"POST")){m.createBody=body;m.createBodies.emplace_back(body);
        const char* answer=m.createIndex<m.creates.size()?m.creates[m.createIndex]:m.created;++m.createIndex;return reply(answer,m.createStatus);}
    if(!std::strcmp(method,"GET")){const char* next=m.polls.empty()?"{}":m.polls[m.pollIndex<m.polls.size()?m.pollIndex:m.polls.size()-1];++m.pollIndex;return reply(next);}
    if(!std::strcmp(method,"PUT")){m.putUrl=url;m.putBody=body?body:"";return reply(m.putReply,m.putStatus);}
    if(!std::strcmp(method,"DELETE")){if(m.firstDeleteStatus){const long s=m.firstDeleteStatus;m.firstDeleteStatus=0;return reply("{}",s);}return reply("{}",m.deleteStatus);}
    return reply("{}",500);
}
bool trust(void* p,const char* url){static_cast<Mock*>(p)->trusted.emplace_back(url);return true;}
void note(void* p,const char* line){static_cast<Mock*>(p)->notes.emplace_back(line);}
void sleep(void* p,unsigned){++static_cast<Mock*>(p)->sleeps;}
using Stages=std::vector<classic::SeatProgress>;
void stage(void* p,const classic::SeatProgress& s){static_cast<Stages*>(p)->push_back(s);}
classic::Environment environment(Mock& m){
    classic::Environment env;env.request=request;env.context=&m;env.trust=trust;env.note=note;env.noteContext=&m;env.sleep=sleep;env.sleepContext=&m;env.maxPolls=5;return env;
}
Game fixtureGame(){Game g;std::snprintf(g.id,sizeof(g.id),"%s","100013311");std::snprintf(g.title,sizeof(g.title),"%s","Fixture Game");g.owned=true;return g;}
const cJSON* item(const cJSON* j,const char* k){return cJSON_GetObjectItemCaseSensitive(j,k);}
bool logged(const Mock& m,const char* text){for(const auto& line:m.notes)if(line.find(text)!=std::string::npos)return true;return false;}
const char* readySeat=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":2,"gpuType":"RTX4080",
 "monitorSettings":[{"widthInPixels":3840,"heightInPixels":2160,"framesPerSecond":120,"sdrHdrMode":1,"dpi":96}],
 "negotiatedStreamProfile":{"resolution":"3840x2160","fps":120,"codec":"H265","colorQuality":"10bit_420","enableHdr":true},
 "finalizedStreamingFeatures":{"bitDepth":1,"chromaFormat":0,"reflex":true},
 "sessionRequestData":{"clientPlatformName":"Windows","streamerVersion":"14","secureRTSPSupported":true,"sdkVersion":"2.0","metaData":[]},
 "connectionInfo":[{"usage":14,"appLevelProtocol":6,"resourcePath":"rtsps://user:pw@seat.example:48322/nvst?token=secret"},{"usage":16,"ip":"203.0.113.9","port":322},{"usage":17,"ip":"203.0.113.9","port":49017}]}})";
}
int main() {
    // Marker-file targets.
    classic::ProbeTarget t;
    assert(classic::parseTarget("",t)&&t.width==3840&&t.height==2160&&t.fps==120&&t.hdr&&t.tenBit);
    assert(classic::parseTarget("2560x1440@120 sdr\n",t)&&t.width==2560&&t.height==1440&&t.fps==120&&!t.hdr&&t.tenBit);
    assert(classic::parseTarget("1920x1080@60 8bit",t)&&!t.hdr&&!t.tenBit);
    assert(classic::parseTarget(" 3840x2160@60 hdr",t)&&t.hdr&&t.fps==60&&!t.hevcHint);
    assert(classic::parseTarget("3840x2160@120 hdr hevc\n",t)&&t.hdr&&t.hevcHint);
    {
        auto* root=cJSON_Parse(classic::createBody(t,42,"x",false,"d","s").c_str());
        assert(item(item(item(root,"sessionRequestData"),"requestedStreamingFeatures"),"codec")->valueint==2);cJSON_Delete(root);
    }
    assert(classic::parseTarget("3840x2160@120 sdr stream h264 rtcpsctp",t)&&t.stream&&t.h264&&t.rtcpOnSctp&&!t.hdr&&t.tenBit);
    assert(classic::parseTarget("3840x2160@120",t)&&!t.stream&&!t.h264&&!t.rtcpOnSctp);
    for(const char* bad:{"4k","3840x2160","3840x2160@500","100x100@60","3840x2160@120 dolby"})assert(!classic::parseTarget(bad,t));
    assert(!classic::parseTarget(nullptr,t));
    {
        // Production targets follow the stream settings and the engine choice.
        const char* why=nullptr;
        auto sdr=opennow::settingsFor(opennow::StreamProfile::native_4k120);
        assert(sdr.mode==opennow::VideoMode::hevcMain10SdrHardware&&opennow::settingsFor(opennow::StreamProfile::native_4k90).tenBit());
        assert(classic::targetFor(sdr,t,why)&&!why&&t.width==3840&&t.height==2160&&t.fps==120&&t.bitrateKbps==100000&&!t.hdr&&t.tenBit&&!t.h264&&t.stream&&t.play);
        auto p1080=opennow::settingsFor(opennow::StreamProfile::native_1080);
        assert(classic::targetFor(p1080,t,why)&&t.width==1920&&t.height==1080&&t.fps==60&&t.bitrateKbps==75000&&t.h264&&!t.tenBit);
        // The chosen profile reaches the ANNOUNCE (resolution, fps, codec, bit depth, bitrate ceiling).
        for(const auto& [settings,format,depth]:{std::tuple{p1080,0,8u},std::tuple{opennow::StreamSettings{2560,1440,120,25000,opennow::VideoMode::hevcMain10SdrHardware,
                opennow::QualityMode::original,opennow::NetworkPolicy::fixed},1,10u}}) {
            assert(classic::targetFor(settings,t,why));
            classic::media::AnnounceParams params;
            params.width=static_cast<unsigned>(t.width);params.height=static_cast<unsigned>(t.height);params.fps=static_cast<unsigned>(t.fps);
            params.bitrateKbps=static_cast<unsigned>(t.bitrateKbps);params.bitStreamFormat=t.h264?0:1;params.bitDepth=t.h264?8:10;
            const auto announce=classic::media::buildAnnounce(params);
            auto has=[&](const std::string& line){return announce.find(line+"\r\n")!=std::string::npos;};
            assert(params.bitStreamFormat==format&&params.bitDepth==depth);
            assert(has("a=x-nv-video[0].clientViewportWd:"+std::to_string(t.width))&&has("a=x-nv-video[0].clientViewportHt:"+std::to_string(t.height)));
            assert(has("a=x-nv-video[0].maxFPS:"+std::to_string(t.fps))&&has("a=x-nv-vqos[0].bitStreamFormat:"+std::to_string(format)));
            assert(has("a=x-nv-vqos[0].bw.maximumBitrateKbps:"+std::to_string(t.bitrateKbps))&&has("a=x-nv-video[0].initialBitrateKbps:"+std::to_string(t.bitrateKbps)));
            assert(has("a=x-nv-video[0].bitDepth:"+std::to_string(depth)));
        }
        auto hdr=opennow::settingsFor(opennow::StreamProfile::native_hdr120);
        // HDR profiles stay on classic under Auto and Classic, and ask for HDR.
        assert(classic::targetFor(hdr,t,why)&&!why&&t.hdr&&t.tenBit&&!t.h264&&t.play);
        hdr.engine=opennow::StreamEngine::classic;
        assert(classic::targetFor(hdr,t,why)&&t.hdr&&t.tenBit);
        // Alliance partners: Auto never tries classic; an explicit Classic choice (and a classic resume) still does.
        for(auto partner:{sdr,p1080,opennow::settingsFor(opennow::StreamProfile::native_hdr120)}) {
            assert(partner.engine==opennow::StreamEngine::automatic);
            assert(!classic::targetFor(partner,t,why,true)&&why&&!t.play&&!t.stream);
            assert(classic::targetFor(partner,t,why,false)&&!why&&t.play);
            partner.engine=opennow::StreamEngine::classic;
            assert(classic::targetFor(partner,t,why,true)&&!why&&t.play);
            partner.engine=opennow::StreamEngine::webrtc;
            assert(!classic::targetFor(partner,t,why,true)&&why);
        }
        auto soft=opennow::StreamSettings{};
        assert(!classic::targetFor(soft,t,why)&&why);
        sdr.engine=opennow::StreamEngine::webrtc;
        assert(!classic::targetFor(sdr,t,why)&&why);
    }

    // Surround (audio_mode 5.1/7.1 with an output that takes it): channel count and format like the WebRTC request.
    for(unsigned channels:{6u,8u}) {
        classic::ProbeTarget surround;surround.audioChannels=channels;
        auto* root=cJSON_Parse(classic::createBody(surround,42,"x",false,"d","s").c_str());const auto* r=item(root,"sessionRequestData");
        assert(item(r,"requestedAudioFormat")->valueint==(channels==8?3:2));
        assert(item(item(r,"requestedStreamingFeatures"),"audioChannelCount")->valueint==static_cast<int>(channels));
        const cJSON* entry;bool found=false;
        cJSON_ArrayForEach(entry,item(r,"metaData"))if(!std::strcmp(item(entry,"key")->valuestring,"surroundAudioInfo"))found=std::stoul(item(entry,"value")->valuestring)==channels;
        assert(found);cJSON_Delete(root);
    }
    // Body: upstream native build_create_body, never the browser/WebRTC markers.
    {
        const auto body=classic::createBody(classic::ProbeTarget{},42,"Fixture Game",true,"device-id","sub-session");
        auto* root=cJSON_Parse(body.c_str());assert(root);const auto* r=item(root,"sessionRequestData");
        assert(!std::strcmp(item(r,"streamerVersion")->valuestring,"14"));
        assert(!std::strcmp(item(r,"clientPlatformName")->valuestring,"Windows")&&!std::strcmp(item(r,"sdkVersion")->valuestring,"2.0"));
        assert(!std::strcmp(item(r,"clientIdentification")->valuestring,"GFN-PC")&&!std::strcmp(item(r,"clientVersion")->valuestring,"30.0"));
        assert(cJSON_IsTrue(item(r,"secureRTSPSupported"))&&cJSON_IsTrue(item(r,"useOps"))&&cJSON_IsTrue(item(r,"accountLinked")));
        assert(cJSON_IsTrue(item(r,"enablePersistingInGameSettings")));
        assert(item(r,"enhancedStreamMode")->valueint==0&&item(r,"remoteControllersBitmap")->valueint==0&&item(r,"requestedAudioFormat")->valueint==0);
        assert(item(r,"sdrHdrMode")->valueint==1&&item(r,"appId")->valueint==42&&cJSON_IsNull(item(r,"transport")));
        const auto* m=cJSON_GetArrayItem(item(r,"clientRequestMonitorSettings"),0);
        assert(item(m,"widthInPixels")->valueint==3840&&item(m,"heightInPixels")->valueint==2160&&item(m,"framesPerSecond")->valueint==120);
        assert(item(m,"sdrHdrMode")->valueint==1&&item(item(m,"displayData"),"desiredContentMaxLuminance")->valueint==1000);
        const auto* f=item(r,"requestedStreamingFeatures");
        assert(cJSON_IsTrue(item(f,"reflex"))&&item(f,"bitDepth")->valueint==1&&item(f,"chromaFormat")->valueint==0);
        // Codec and bitrate are announced at RTSP time, never sent to CloudMatch by the native client.
        assert(!item(f,"codec")&&!item(f,"maxBitrateKbps")&&!item(f,"audioChannelCount"));
        const cJSON* entry;bool sub=false;
        cJSON_ArrayForEach(entry,item(r,"metaData")){assert(std::strcmp(item(entry,"key")->valuestring,"GSStreamerType"));if(!std::strcmp(item(entry,"key")->valuestring,"SubSessionId"))sub=!std::strcmp(item(entry,"value")->valuestring,"sub-session");}
        assert(sub&&cJSON_GetArraySize(item(r,"metaData"))==3);
        cJSON_ArrayForEach(entry,item(r,"metaData"))if(!std::strcmp(item(entry,"key")->valuestring,"surroundAudioInfo"))assert(!std::strcmp(item(entry,"value")->valuestring,"2"));
        cJSON_Delete(root);
        classic::ProbeTarget sdr;assert(classic::parseTarget("1920x1080@60 8bit",sdr));
        root=cJSON_Parse(classic::createBody(sdr,42,"x",false,"d","s").c_str());r=item(root,"sessionRequestData");
        assert(item(r,"sdrHdrMode")->valueint==0&&cJSON_IsNull(item(cJSON_GetArrayItem(item(r,"clientRequestMonitorSettings"),0),"displayData")));
        assert(item(item(r,"requestedStreamingFeatures"),"bitDepth")->valueint==0&&cJSON_IsFalse(item(item(r,"requestedStreamingFeatures"),"reflex")));
        cJSON_Delete(root);
        // "Keep game settings" off (or a title without persistence): the same false as WebRTC.
        sdr.persistGameSettings=false;
        root=cJSON_Parse(classic::createBody(sdr,42,"x",false,"d","s").c_str());r=item(root,"sessionRequestData");
        assert(cJSON_IsFalse(item(r,"enablePersistingInGameSettings")));
        cJSON_Delete(root);
    }

    // The codec is read from each poll: an earlier poll's H.264 never hides a later 8-bit HEVC grant.
    {
        Mock m;m.polls={R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":1,"finalizedStreamingFeatures":{"codec":1,"bitDepth":0}}})",
            R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":2,"monitorSettings":[{"widthInPixels":1920,"heightInPixels":1080,"framesPerSecond":60,"sdrHdrMode":0}],"finalizedStreamingFeatures":{"codec":2,"bitDepth":0},"connectionInfo":[{"usage":14,"appLevelProtocol":6,"resourcePath":"rtsps://seat.example:48322/nvst"}]}})"};
        const auto result=classic::run(environment(m),"https://alloc.example/","fr-FR","jwt","device",fixtureGame(),classic::ProbeTarget{});
        assert(result.ready&&!std::strcmp(result.codec,"H265")&&result.bitDepth==8);
    }
    // The depth too: a 10-bit poll then an 8-bit HEVC grant reads 8 bits, so the stream refuses it.
    {
        Mock m;m.polls={R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":1,"finalizedStreamingFeatures":{"codec":2,"bitDepth":1}}})",
            R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":2,"monitorSettings":[{"widthInPixels":1920,"heightInPixels":1080,"framesPerSecond":60,"sdrHdrMode":0}],"finalizedStreamingFeatures":{"codec":2,"bitDepth":0},"connectionInfo":[{"usage":14,"appLevelProtocol":6,"resourcePath":"rtsps://seat.example:48322/nvst"}]}})"};
        const auto result=classic::run(environment(m),"https://alloc.example/","fr-FR","jwt","device",fixtureGame(),classic::ProbeTarget{});
        assert(result.ready&&!std::strcmp(result.codec,"H265")&&result.bitDepth==8);
    }
    // Queued, then ready: logs the grant, polls and deletes on the learned control origin.
    {
        Mock m;m.polls={R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":1,"queuePosition":3}})",readySeat};
        const auto result=classic::run(environment(m),"https://alloc.example/","fr-FR","jwt","device",fixtureGame(),classic::ProbeTarget{});
        assert(result.allocated&&result.ready&&result.released&&!result.conflict);
        assert(result.width==3840&&result.height==2160&&result.fps==120&&!std::strcmp(result.codec,"H265")&&result.bitDepth==10&&result.hdr==1);
        assert(m.calls.front()=="POST https://alloc.example/v2/session?keyboardLayout=fr-FR&languageCode=en_US");
        assert(m.calls.back()=="DELETE https://203.0.113.50/v2/session/seat-secret-id");
        assert(m.pollIndex==2&&m.sleeps==2&&m.trusted.size()==1);
        assert(logged(m,"monitorSettings[0] 3840x2160@120 sdrHdrMode=1")&&logged(m,"codec=H265")&&logged(m,"gpuType=RTX4080"));
        assert(logged(m,"echo clientPlatformName=Windows streamerVersion=14 secureRTSPSupported=1"));
        assert(logged(m,"CLASSIC-PROBE sent sdrHdrMode=1 monitor.sdrHdrMode=1 monitor.displayData=1 bitDepth=1 chromaFormat=0 codec=-1"));
        assert(logged(m,"usage=14 appLevelProtocol=6")&&logged(m,"resourcePath=rtsps://seat.example:48322/nvst")&&logged(m,"usage=16")&&logged(m,"port=322"));
        assert(logged(m,"CLASSIC-PROBE release http=200")&&logged(m,"CLASSIC-PROBE result granted 3840x2160@120"));
        for(const auto& line:m.notes)assert(line.find("seat-secret-id")==std::string::npos&&line.find("secret")==std::string::npos&&line.find("pw@")==std::string::npos);
    }
    // Launch stages, as the WebRTC poll reports them: queue position, setup step, then connecting once ready.
    {
        Mock m;m.polls={R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":1,"queuePosition":"12","seatSetupInfo":{"seatSetupStep":1}}})",
                        R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":1,"seatSetupInfo":{"seatSetupStep":1,"queuePosition":0}}})",
                        R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":1,"seatSetupInfo":{"seatSetupStep":3}}})",
                        R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":1,"seatSetupInfo":{"seatSetupStep":99}}})",readySeat};
        Stages stages;auto env=environment(m);env.stage=stage;env.progressContext=&stages;
        const auto result=classic::run(env,"https://alloc.example/","en-US","jwt","device",fixtureGame(),classic::ProbeTarget{});
        assert(result.ready&&result.released&&stages.size()==5);
        using classic::Stage;
        assert(stages[0].stage==classic::Stage::waiting&&stages[0].queuePosition==12&&stages[0].setupStep==1);
        assert(stages[1].stage==Stage::waiting&&stages[1].queuePosition==-1&&stages[1].setupStep==1);
        assert(stages[2].stage==Stage::setup&&stages[2].queuePosition==-1&&stages[2].setupStep==3);
        assert(stages[3].stage==Stage::setup&&stages[3].queuePosition==-1&&stages[3].setupStep==-1);
        assert(stages[4].stage==Stage::connecting&&stages[4].queuePosition==-1&&stages[4].setupStep==-1);
        // Never ready: no connecting stage.
        Mock never;never.polls={R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":1}})"};
        Stages waiting;env=environment(never);env.stage=stage;env.progressContext=&waiting;
        assert(!classic::run(env,"https://alloc.example/","en-US","jwt","device",fixtureGame(),classic::ProbeTarget{}).ready);
        assert(waiting.size()==5);for(const auto& s:waiting)assert(s.stage==Stage::setup&&s.queuePosition==-1&&s.setupStep==-1);
    }
    // Never ready within the poll budget: the seat is still released.
    {
        Mock m;m.polls={R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":1}})"};
        const auto result=classic::run(environment(m),"https://alloc.example/","","jwt","device",fixtureGame(),classic::ProbeTarget{});
        assert(result.allocated&&!result.ready&&result.released&&m.pollIndex==5);
        assert(m.calls.front().find("keyboardLayout=en-US_qwerty")!=std::string::npos);
    }
    // Control-origin DELETE fails: retry on the allocation origin.
    {
        Mock m;m.polls={readySeat};m.firstDeleteStatus=503;
        const auto result=classic::run(environment(m),"https://alloc.example/","en-US","jwt","device",fixtureGame(),classic::ProbeTarget{});
        assert(result.released&&m.calls.back()=="DELETE https://alloc.example/v2/session/seat-secret-id");
    }
    // Existing session: report the conflict, never delete anything.
    {
        Mock m;m.created=R"({"requestStatus":{"statusCode":11,"statusDescription":"SESSION_LIMIT_EXCEEDED"},"session":{"sessionId":"other-seat","status":2}})";
        const auto result=classic::run(environment(m),"https://alloc.example/","en-US","jwt","device",fixtureGame(),classic::ProbeTarget{});
        assert(result.conflict&&!result.allocated&&m.calls.size()==1);
    }
    // Refused identity: no session, no DELETE, the reason is logged.
    {
        Mock m;m.created=R"({"requestStatus":{"statusCode":3,"statusDescription":"INVALID_REQUEST","unifiedErrorCode":-1}})";m.createStatus=403;
        const auto result=classic::run(environment(m),"https://alloc.example/","en-US","jwt","device",fixtureGame(),classic::ProbeTarget{});
        assert(!result.allocated&&m.calls.size()==1&&logged(m,"create http=403 statusCode=3 statusDescription=INVALID_REQUEST unifiedErrorCode=-1"));
    }
    // Entitlement refusal (live: 403 code 18 naming a session, then poll 404): flagged, and the reason says so
    // instead of "did not become ready".
    {
        Mock m;m.created=R"({"requestStatus":{"statusCode":18,"statusDescription":"ENTITLEMENT_FAILURE_STATUS 8A910006","unifiedErrorCode":-1970208762},"session":{"sessionId":"seat-secret-id","status":0}})";m.createStatus=403;
        m.polls={R"({"requestStatus":{"statusCode":22}})"};
        const auto result=classic::run(environment(m),"https://alloc.example/","en-US","jwt","device",fixtureGame(),classic::ProbeTarget{});
        assert(result.notEntitled&&!result.ready&&std::strstr(result.reason,"refused this store version")&&std::strstr(result.reason,"code 18"));
    }
    {
        Mock m;m.created=R"({"requestStatus":{"statusCode":18,"statusDescription":"ENTITLEMENT_FAILURE_STATUS"}})";m.createStatus=403;
        const auto result=classic::run(environment(m),"https://alloc.example/","en-US","jwt","device",fixtureGame(),classic::ProbeTarget{});
        assert(result.notEntitled&&!result.allocated&&m.calls.size()==1&&std::strstr(result.reason,"refused this store version"));
    }
    // A refusal for another reason is not an entitlement one.
    {
        Mock m;m.created=R"({"requestStatus":{"statusCode":3,"statusDescription":"INVALID_REQUEST"}})";m.createStatus=403;
        const auto result=classic::run(environment(m),"https://alloc.example/","en-US","jwt","device",fixtureGame(),classic::ProbeTarget{});
        assert(!result.notEntitled&&std::strstr(result.reason,"refused the classic session"));
    }
    // HDR request shapes: upstream keeps the native body; capabilities adds its fields.
    {
        classic::ProbeTarget t;t.hdr=true;
        auto body=[&](classic::HdrRequest shape){t.hdrRequest=shape;return cJSON_Parse(classic::createBody(t,42,"x",false,"d","s").c_str());};
        auto* up=body(classic::HdrRequest::upstream);const auto* r=item(up,"sessionRequestData");const auto* f=item(r,"requestedStreamingFeatures");
        assert(cJSON_IsNull(item(r,"clientDisplayHdrCapabilities"))&&item(r,"enhancedStreamMode")->valueint==0&&!item(f,"hdrColorSpace")&&!item(f,"codec"));
        assert(item(r,"sdrHdrMode")->valueint==1&&cJSON_IsObject(item(cJSON_GetArrayItem(item(r,"clientRequestMonitorSettings"),0),"displayData")));
        auto* caps=body(classic::HdrRequest::capabilities);r=item(caps,"sessionRequestData");f=item(r,"requestedStreamingFeatures");
        const auto* d=item(r,"clientDisplayHdrCapabilities");
        assert(item(d,"version")->valueint==1&&item(d,"hdrEdrSupportedFlagsInUint32")->valueint==1&&item(d,"staticMetadataDescriptorId")->valueint==0);
        assert(item(f,"hdrColorSpace")->valueint==4&&item(f,"sdrColorSpace")->valueint==2&&!item(f,"codec")&&item(r,"enhancedStreamMode")->valueint==0&&cJSON_IsFalse(item(f,"trueHdr")));
        t.hdr=false;auto* sdr=body(classic::HdrRequest::capabilities);r=item(sdr,"sessionRequestData");f=item(r,"requestedStreamingFeatures");
        assert(cJSON_IsNull(item(r,"clientDisplayHdrCapabilities"))&&item(r,"enhancedStreamMode")->valueint==0&&!item(f,"hdrColorSpace")&&item(r,"sdrHdrMode")->valueint==0);
        for(auto* root:{up,caps,sdr})cJSON_Delete(root);
    }
    // Seat dynamic range: the server's answers win, the echoed client monitor is ignored.
    {
        auto seat=[](const char* json){auto* root=cJSON_Parse(json);const int v=classic::seatHdr(root);cJSON_Delete(root);return v;};
        assert(seat(R"({"sessionRequestData":{"clientRequestMonitorSettings":[{"sdrHdrMode":1}]}})")==-1);
        assert(seat(R"({"monitorSettings":[{"sdrHdrMode":0}],"sessionRequestData":{"sdrHdrMode":0,"clientRequestMonitorSettings":[{"sdrHdrMode":1}]}})")==0);
        assert(seat(R"({"monitorSettings":[{"sdrHdrMode":1}],"sessionRequestData":{"sdrHdrMode":0}})")==1);
        assert(seat(R"({"sdrHdrMode":1,"monitorSettings":[{"sdrHdrMode":0}]})")==1);
        assert(seat(R"({"negotiatedStreamProfile":{"enableHdr":false},"monitorSettings":[{"sdrHdrMode":1}]})")==0);
        assert(seat(R"({"sessionRequestData":{"sdrHdrMode":"1"}})")==1);
    }
    // HDR answered SDR at create (as live): the first seat is kept, one request, the echo is logged.
    {
        const char* sdrSeat=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":1,"sessionControlInfo":{"ip":["203.0.113.50"],"port":443},
            "monitorSettings":[{"widthInPixels":3840,"heightInPixels":2160,"framesPerSecond":120,"sdrHdrMode":0}],
            "sessionRequestData":{"sdrHdrMode":0,"clientRequestMonitorSettings":[{"sdrHdrMode":1}],"clientDisplayHdrCapabilities":{"version":1}},
            "finalizedStreamingFeatures":{"bitDepth":1,"hdrColorSpace":4}}})";
        Mock m;m.creates={sdrSeat};m.polls={readySeat};
        Game g=fixtureGame();g.catalogFeatures=3;g.catalogHdr=1;std::snprintf(g.catalogHdrKey,sizeof(g.catalogHdrKey),"%s","HDR_SUPPORTED");
        const auto result=classic::run(environment(m),"https://alloc.example/","en-US","jwt","device",g,classic::ProbeTarget{});
        assert(m.createBodies.size()==1&&result.released&&result.hdrRequested&&result.hdrShape==classic::HdrRequest::capabilities);
        unsigned deletes=0;for(const auto& call:m.calls)if(call.rfind("DELETE",0)==0)++deletes;
        assert(deletes==1&&m.calls.size()==3); // POST, the ready poll, the final release
        assert(m.createBodies[0].find("\"enhancedStreamMode\":0")!=std::string::npos&&m.createBodies[0].find("\"hdrEdrSupportedFlagsInUint32\":1")!=std::string::npos);
        assert(logged(m,"CLASSIC-HDR game appId=100013311 title=\"Fixture Game\"")&&logged(m,"catalogFeatures=3 catalogHdr=1 key=HDR_SUPPORTED"));
        assert(logged(m,"CLASSIC-HDR request shape=capabilities sdrHdrMode=1 monitor.sdrHdrMode=1 displayData=1000/0/400 displayCaps=1 trueHdr=0 sdrColorSpace=2 hdrColorSpace=4 codec=-1"));
        assert(logged(m,"CLASSIC-HDR echo create shape=capabilities session.sdrHdrMode=-1 monitorSettings.sdrHdrMode=0 request.sdrHdrMode=0 request.monitor.sdrHdrMode=1 displayCaps=1"));
        assert(logged(m,"-> seat SDR")&&!logged(m,"releasing it"));
        assert(logged(m,"CLASSIC-HDR fields create: monitorSettings[0].sdrHdrMode=0 sessionRequestData.sdrHdrMode=0"));
        assert(logged(m,"sessionRequestData.clientDisplayHdrCapabilities={1}")&&logged(m,"finalizedStreamingFeatures.hdrColorSpace=4"));
        assert(logged(m,"CLASSIC-HDR echo ready shape=capabilities")&&result.hdrEcho==1);
        for(const auto& line:m.notes)assert(line.find("seat-secret-id")==std::string::npos);
    }
    // Seat recorded for resume as soon as the create is accepted, before any poll, and again once ready.
    {
        struct Records {Mock& m;std::vector<std::string> ids;std::vector<std::size_t> callsBefore;};
        const auto record=[](void* p,const char* id){auto& r=*static_cast<Records*>(p);r.ids.emplace_back(id);r.callsBefore.push_back(r.m.calls.size());};
        Mock m;m.polls={readySeat};auto env=environment(m);Records ready{m,{},{}};env.seatRecord=record;env.seatContext=&ready;
        assert(classic::run(env,"https://alloc.example/","en-US","jwt","device",fixtureGame(),classic::ProbeTarget{}).released);
        assert((ready.ids==std::vector<std::string>{"seat-secret-id","seat-secret-id"})&&(ready.callsBefore==std::vector<std::size_t>{1,2}));
        // Quit while queued: recorded, then reported released, or still held when the DELETE fails.
        for(long status:{200L,503L}) {
            Mock quit;quit.deleteStatus=status;env=environment(quit);Records queued{quit,{},{}};env.seatRecord=record;env.seatContext=&queued;env.cancelled=[](void*){return true;};
            const auto result=classic::run(env,"https://alloc.example/","en-US","jwt","device",fixtureGame(),classic::ProbeTarget{});
            assert(result.userQuit&&!result.ready&&queued.ids.size()==1&&result.seatHeld()==(status==503));
        }
        // A refused create records nothing, even when it names a session.
        const std::pair<long,const char*> refusals[]={
            {500,R"({"requestStatus":{"statusCode":89,"statusDescription":"USER_STORAGE_NOT_AVAILABLE CA8C3011"},"session":{"sessionId":"seat-secret-id","status":1}})"},
            {403,R"({"requestStatus":{"statusCode":18,"statusDescription":"ENTITLEMENT_FAILURE_STATUS"},"session":{"sessionId":"seat-secret-id","status":0}})"},
            {403,R"({"requestStatus":{"statusCode":11},"session":{"sessionId":"other-seat","status":2}})"},
            {200,R"({"requestStatus":{"statusCode":1},"session":{"status":1}})"}};
        for(const auto& [status,body]:refusals) {
            Mock refused;refused.createStatus=status;refused.created=body;env=environment(refused);Records none{refused,{},{}};env.seatRecord=record;env.seatContext=&none;
            assert(!classic::run(env,"https://alloc.example/","en-US","jwt","device",fixtureGame(),classic::ProbeTarget{}).ready&&none.ids.empty());
        }
    }
    // NVIDIA cloud storage unavailable (live: 500 code 89, with or without a session): the reason says so, whole
    // in the shortest launcher text (70 characters), instead of "did not become ready".
    for(const char* body:{R"({"requestStatus":{"statusCode":89,"statusDescription":"USER_STORAGE_NOT_AVAILABLE CA8C3011","unifiedErrorCode":-896782319},"session":{"sessionId":"seat-secret-id","status":1,"errorCode":1}})",
                          R"({"requestStatus":{"statusCode":89,"statusDescription":"USER_STORAGE_NOT_AVAILABLE CA8C3011","unifiedErrorCode":-896782319}})"}) {
        Mock m;m.createStatus=500;m.created=body;
        const auto result=classic::run(environment(m),"https://alloc.example/","en-US","jwt","device",fixtureGame(),classic::ProbeTarget{});
        assert(!result.seatHeld()&&!std::strcmp(result.reason,"NVIDIA cloud storage is temporarily unavailable (code 89)")&&std::strlen(result.reason)<=70);
        // classic-stream.log keeps CloudMatch's own error for a report.
        assert(logged(m,"create http=500 statusCode=89 statusDescription=USER_STORAGE_NOT_AVAILABLE CA8C3011 unifiedErrorCode=-896782319"));
        assert(logged(m,"session status=1")==(std::strstr(body,"\"session\"")!=nullptr)&&logged(m,"errorCode=1")==logged(m,"session status=1"));
    }
    // Limited mode (live: 500 code 81): the same, with or without a session.
    for(const char* body:{R"({"requestStatus":{"statusCode":81,"statusDescription":"STREAMING_NOT_ALLOWED_IN_LIMITED_MODE 8A91000D","unifiedErrorCode":-1970208755},"session":{"sessionId":"seat-secret-id","status":1,"errorCode":1}})",
                          R"({"requestStatus":{"statusCode":81,"statusDescription":"STREAMING_NOT_ALLOWED_IN_LIMITED_MODE 8A91000D","unifiedErrorCode":-1970208755}})"}) {
        Mock m;m.createStatus=500;m.created=body;
        const auto result=classic::run(environment(m),"https://alloc.example/","en-US","jwt","device",fixtureGame(),classic::ProbeTarget{});
        assert(!result.ready&&!result.notEntitled&&!result.seatHeld());
        assert(!std::strcmp(result.reason,"GeForce NOW is in limited mode: NVIDIA refused streaming (code 81)")&&std::strlen(result.reason)<=70);
        assert(logged(m,"create http=500 statusCode=81 statusDescription=STREAMING_NOT_ALLOWED_IN_LIMITED_MODE 8A91000D unifiedErrorCode=-1970208755"));
    }
    // Resume an existing classic seat: no create, paused then ready on the control origin, the same release.
    {
        Mock m;m.polls={R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":4}})",readySeat};
        auto env=environment(m);std::vector<std::string> recorded;
        env.seatRecord=[](void* p,const char* id){static_cast<std::vector<std::string>*>(p)->emplace_back(id);};env.seatContext=&recorded;
        classic::ProbeTarget target;target.hdr=false;
        const auto result=classic::resume(env,"https://203.0.113.50/","jwt","device","seat-secret-id",target);
        assert(result.allocated&&result.ready&&result.released&&!result.seatHeld()&&!result.conflict&&m.createIndex==0);
        assert(m.calls.size()==3&&m.calls[0]=="GET https://203.0.113.50/v2/session/seat-secret-id"&&m.calls[1]==m.calls[0]);
        assert(m.calls[2]=="DELETE https://203.0.113.50/v2/session/seat-secret-id"&&recorded.size()==1);
        assert(result.width==3840&&result.height==2160&&result.fps==120&&!std::strcmp(result.codec,"H265"));
        assert(logged(m,"CLASSIC-PROBE resume target=3840x2160@120")&&logged(m,"existing seat, no create")&&logged(m,"CLASSIC-PROBE result granted"));
        for(const auto& line:m.notes)assert(line.find("seat-secret-id")==std::string::npos);
    }
    // Resumed seat whose DELETE fails: one attempt (no separate allocation origin), the seat is reported held.
    {
        Mock m;m.polls={readySeat};m.deleteStatus=503;
        const auto result=classic::resume(environment(m),"https://203.0.113.50/","jwt","device","seat-secret-id",classic::ProbeTarget{});
        unsigned deletes=0;for(const auto& call:m.calls)if(call.rfind("DELETE",0)==0)++deletes;
        assert(result.ready&&!result.released&&result.seatHeld()&&deletes==1);
    }
    // The seat ended meanwhile (404) or the user quit while it resumed: not ready, released.
    {
        Mock m;m.polls={R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":7}})"};
        auto result=classic::resume(environment(m),"https://203.0.113.50/","jwt","device","seat-secret-id",classic::ProbeTarget{});
        assert(!result.ready&&result.released&&m.pollIndex==1&&std::strstr(result.reason,"did not become ready"));
        Mock quit;quit.polls={readySeat};auto env=environment(quit);env.cancelled=[](void*){return true;};
        result=classic::resume(env,"https://203.0.113.50/","jwt","device","seat-secret-id",classic::ProbeTarget{});
        assert(result.userQuit&&!result.ready&&result.released&&quit.pollIndex==0);
    }
    // No usable seat: nothing is called, nothing is held.
    for(const char* bad:{"","bad/id","seat?x"}) {
        Mock m;const auto result=classic::resume(environment(m),"https://203.0.113.50/","jwt","device",bad,classic::ProbeTarget{});
        assert(!result.allocated&&!result.seatHeld()&&m.calls.empty()&&*result.reason);
    }
    {Mock m;assert(!classic::resume(environment(m),"","jwt","device","seat-secret-id",classic::ProbeTarget{}).allocated&&m.calls.empty());}
    // Production resume: GET the seat as left, RESUME (PUT action 2) with the full native create body,
    // then wait (bounded) until the ready seat offers an RTSPS endpoint again.
    {
        const char* signalingOnly=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":2,
 "connectionInfo":[{"usage":14,"appLevelProtocol":5,"ip":"seat.example","port":443,"resourcePath":"/nvst/"}]}})";
        Mock m;m.polls={signalingOnly,signalingOnly,signalingOnly,readySeat};
        classic::ProbeTarget target;
        const auto result=classic::resume(environment(m),"https://203.0.113.50/","fr-FR","jwt","device","seat-secret-id",fixtureGame(),target);
        assert(result.allocated&&result.ready&&result.released&&*result.rtsps&&m.createIndex==0);
        assert(m.calls[0]=="GET https://203.0.113.50/v2/session/seat-secret-id"&&m.calls[1].rfind("PUT https://203.0.113.50/v2/session/seat-secret-id?keyboardLayout=fr-FR&languageCode=en_US",0)==0);
        {
            Mock ru;ru.polls={signalingOnly,readySeat};
            classic::ProbeTarget ruTarget;setGameLanguage(ruTarget.gameLanguage,"ru_RU");
            const auto ruRes=classic::resume(environment(ru),"https://203.0.113.50/","en-US_qwerty","jwt","device","seat-secret-id",fixtureGame(),ruTarget);
            assert(ruRes.ready&&ru.calls[1].find("languageCode=ru_RU")!=std::string::npos);
            Mock createRu;createRu.polls={readySeat};
            const auto createRes=classic::run(environment(createRu),"https://203.0.113.50/","en-US_qwerty","jwt","device",fixtureGame(),ruTarget);
            assert(createRes.ready&&createRu.calls[0].find("languageCode=ru_RU")!=std::string::npos);
        }
        auto* root=cJSON_Parse(m.putBody.c_str());assert(root);const auto* data=item(root,"sessionRequestData");
        assert(item(root,"action")->valueint==2&&!std::strcmp(item(root,"data")->valuestring,"RESUME"));
        assert(!std::strcmp(item(data,"clientPlatformName")->valuestring,"Windows")&&!std::strcmp(item(data,"streamerVersion")->valuestring,"14")&&cJSON_IsTrue(item(data,"secureRTSPSupported")));
        assert(cJSON_IsArray(item(data,"clientRequestMonitorSettings"))&&cJSON_IsObject(item(data,"requestedStreamingFeatures"))&&item(data,"appId")->valueint==100013311);
        assert(m.putBody.find("WebRTC")==std::string::npos);cJSON_Delete(root);
        assert(logged(m,"CLASSIC-PROBE resume before http=200 status=2")&&logged(m,"CLASSIC-PROBE resume put http=200 statusCode=1")&&logged(m,"rtsps=1"));
        for(const auto& line:m.notes)assert(line.find("seat-secret-id")==std::string::npos);
        // Never an endpoint: bounded, then the usual "no RTSPS endpoint" ending with the seat released.
        Mock never;never.polls={signalingOnly};
        const auto stuck=classic::resume(environment(never),"https://203.0.113.50/","fr-FR","jwt","device","seat-secret-id",fixtureGame(),target);
        assert(stuck.ready&&!*stuck.rtsps&&stuck.released&&never.pollIndex<=23);
        // Still queued (1) or being set up (6): no RESUME, it waits on the queue until the seat is ready, then streams and releases.
        for(const char* pending:{R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":1,"queuePosition":4}})",
                                 R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"seat-secret-id","status":6,"queuePosition":4}})"}) {
            Mock queued;queued.polls={pending,pending,pending,readySeat};queued.putStatus=500; // a RESUME would be refused
            Stages stages;auto env=environment(queued);env.stage=stage;env.progressContext=&stages;
            const auto resumed=classic::resume(env,"https://203.0.113.50/","fr-FR","jwt","device","seat-secret-id",fixtureGame(),target);
            assert(resumed.ready&&*resumed.rtsps&&resumed.released&&queued.putUrl.empty()&&queued.createIndex==0);
            assert(stages.size()==3&&stages[0].stage==classic::Stage::waiting&&stages[0].queuePosition==4&&stages[2].stage==classic::Stage::connecting);
        }
        // A failed RESUME keeps the seat: no poll, no DELETE, reported held so session.bin stays.
        for(long status:{500L,200L}) {
            Mock refused;refused.polls={signalingOnly};refused.putStatus=status;
            if(status==200)refused.putReply=R"({"requestStatus":{"statusCode":3,"statusDescription":"SESSION_LIMIT"}})";
            const auto held=classic::resume(environment(refused),"https://203.0.113.50/","fr-FR","jwt","device","seat-secret-id",fixtureGame(),target);
            assert(held.seatHeld()&&!held.ready&&!held.released&&std::strstr(held.reason,"kept"));
            for(const auto& call:refused.calls)assert(call.rfind("DELETE",0)!=0);
            assert(refused.calls.size()==2);
        }
        // SESSION_NOT_PAUSED is not a failure (the seat already runs): it streams on.
        {
            Mock running;running.polls={readySeat};running.putReply=R"({"requestStatus":{"statusCode":34,"statusDescription":"SESSION_NOT_PAUSED"}})";
            const auto ok=classic::resume(environment(running),"https://203.0.113.50/","fr-FR","jwt","device","seat-secret-id",fixtureGame(),target);
            assert(ok.ready&&ok.released);
        }
        Game none;Mock bad;assert(!classic::resume(environment(bad),"https://203.0.113.50/","fr-FR","jwt","device","seat-secret-id",none,target).allocated&&bad.calls.empty());
    }
    std::puts("classic probe: native body, HDR request shapes and echo, grant logging, seat release, resume, conflicts and refusals passed");
}
