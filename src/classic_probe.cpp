// SPDX-License-Identifier: GPL-3.0-or-later
// Request body and identity mirror upstream OpenNOW f9f59c83 native/opennow-core/src/cloudmatch.rs
// (build_create_body, cloudmatch_headers). See docs/CLASSIC_STREAMER.md.
#include "classic_probe.hpp"
#include "classic_rtsp.hpp"
#include "cloud_endpoint.hpp"
#include "random.hpp"
#include "vendor/cJSON.h"
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
namespace opennow::classic {
namespace {
const cJSON* obj(const cJSON* j,const char* k) {return cJSON_GetObjectItemCaseSensitive(j,k);}
const char* str(const cJSON* j,const char* k) {auto* v=obj(j,k);return cJSON_IsString(v)?v->valuestring:"";}
// Numbers or numeric strings (CloudMatch mixes both); fallback when absent or malformed.
int integer(const cJSON* v,int fallback=-1) {
    if(cJSON_IsNumber(v)&&std::isfinite(v->valuedouble)&&std::fabs(v->valuedouble)<2e9)return static_cast<int>(v->valuedouble);
    if(cJSON_IsString(v)&&*v->valuestring){char* end=nullptr;const long value=std::strtol(v->valuestring,&end,10);if(end&&!*end&&value>-2000000000L&&value<2000000000L)return static_cast<int>(value);}
    if(cJSON_IsBool(v))return cJSON_IsTrue(v)?1:0;
    return fallback;
}
int field(const cJSON* j,const char* k,int fallback=-1) {return integer(obj(j,k),fallback);}
bool safeId(const char* s) {if(!*s||std::strlen(s)>=128)return false;for(;*s;++s)if(!((*s>='a'&&*s<='z')||(*s>='A'&&*s<='Z')||(*s>='0'&&*s<='9')||*s=='-'||*s=='_'))return false;return true;}
struct Json {
    cJSON* p;
    explicit Json(const Response& r):p(r.body&&!r.error?cJSON_ParseWithLengthOpts(r.body,r.length+1,nullptr,true):nullptr){}
    ~Json(){cJSON_Delete(p);}
    Json(const Json&)=delete;Json& operator=(const Json&)=delete;
};
void note(const Environment& env,const char* format,...) __attribute__((format(printf,2,3)));
void note(const Environment& env,const char* format,...) {
    if(!env.note)return;
    char line[512];va_list args;va_start(args,format);std::vsnprintf(line,sizeof(line),format,args);va_end(args);
    env.note(env.noteContext,line);
}
bool newUuid(char (&out)[37]) {
    unsigned char b[16];if(!randomBytes(b,sizeof(b)))return false;
    b[6]=(b[6]&15)|64;b[8]=(b[8]&63)|128;
    std::snprintf(out,sizeof(out),"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",b[0],b[1],b[2],b[3],b[4],b[5],b[6],b[7],b[8],b[9],b[10],b[11],b[12],b[13],b[14],b[15]);
    return true;
}
// Same rule as Cloud: sessionControlInfo on port 443 with a public host moves polling and DELETE there.
bool controlBase(const cJSON* session,char* out,std::size_t capacity) {
    const auto* control=obj(session,"sessionControlInfo");
    if(obj(control,"port")&&field(control,"port")!=443)return false;
    const auto* ip=obj(control,"ip");if(cJSON_IsArray(ip))ip=cJSON_GetArrayItem(ip,0);
    if(!cJSON_IsString(ip)||!*ip->valuestring)return false;
    const char* host=ip->valuestring;char raw[512];
    const int n=std::snprintf(raw,sizeof(raw),std::strstr(host,"://")?"%s":std::strchr(host,':')&&*host!='['?"https://[%s]/":"https://%s/",host);
    if(n<0||static_cast<std::size_t>(n)>=sizeof(raw)||!publicCloudControlUrl(raw)||!cloudControlOrigin(raw,out,capacity))return false;
    const auto size=std::strlen(out);if(!size||size+2>capacity)return false;
    if(out[size-1]!='/'){out[size]='/';out[size+1]=0;}
    return true;
}
// "rtsps://host:322/path?query" -> "rtsps://host:322/path": drop user info and query.
void sanitizedResource(const char* in,char* out,std::size_t capacity) {
    std::snprintf(out,capacity,"%s",in);
    if(char* q=std::strpbrk(out,"?#"))*q=0;
    if(char* scheme=std::strstr(out,"://"))if(char* at=std::strchr(scheme+3,'@')){
        std::memmove(scheme+3,at+1,std::strlen(at+1)+1);
    }
}
void describeTo(const cJSON* session,const Note sink,void* context) {
    if(!sink)return;
    char line[512];
    auto emit=[&]{sink(context,line);};
    std::snprintf(line,sizeof(line),"CLASSIC-PROBE session status=%d gpuType=%.40s seatSetupStep=%d queuePosition=%d errorCode=%d",
        field(session,"status"),str(session,"gpuType"),field(obj(session,"seatSetupInfo"),"seatSetupStep"),
        field(session,"queuePosition",field(obj(session,"seatSetupInfo"),"queuePosition")),field(session,"errorCode"));emit();
    const cJSON* item;int index=0;
    cJSON_ArrayForEach(item,obj(session,"monitorSettings")) {
        std::snprintf(line,sizeof(line),"CLASSIC-PROBE monitorSettings[%d] %dx%d@%d sdrHdrMode=%d dpi=%d",index++,
            field(item,"widthInPixels"),field(item,"heightInPixels"),field(item,"framesPerSecond"),field(item,"sdrHdrMode"),field(item,"dpi"));emit();
    }
    if(const auto* p=obj(session,"negotiatedStreamProfile");cJSON_IsObject(p)) {
        std::snprintf(line,sizeof(line),"CLASSIC-PROBE negotiatedStreamProfile resolution=%.24s width=%d height=%d fps=%d codec=%.16s bitDepth=%d chromaFormat=%d colorQuality=%.16s enableHdr=%d",
            str(p,"resolution"),field(p,"width"),field(p,"height"),field(p,"fps"),str(p,"codec"),field(p,"bitDepth"),field(p,"chromaFormat"),str(p,"colorQuality"),field(p,"enableHdr"));emit();
    } else {std::snprintf(line,sizeof(line),"CLASSIC-PROBE negotiatedStreamProfile absent");emit();}
    if(const auto* f=obj(session,"finalizedStreamingFeatures");cJSON_IsObject(f)) {
        std::snprintf(line,sizeof(line),"CLASSIC-PROBE finalizedStreamingFeatures codec=%d bitDepth=%d chromaFormat=%d enableHdr=%d trueHdr=%d reflex=%d cloudGsync=%d enabledL4S=%d profile=%d",
            field(f,"codec"),field(f,"bitDepth"),field(f,"chromaFormat"),field(f,"enableHdr"),field(f,"trueHdr"),field(f,"reflex"),field(f,"cloudGsync"),field(f,"enabledL4S"),field(f,"profile"));emit();
    }
    if(const auto* r=obj(session,"sessionRequestData");cJSON_IsObject(r)) {
        bool webrtc=false;const cJSON* m;
        cJSON_ArrayForEach(m,obj(r,"metaData"))if(!std::strcmp(str(m,"key"),"GSStreamerType")&&!std::strcmp(str(m,"value"),"WebRTC"))webrtc=true;
        const auto* mon=cJSON_GetArrayItem(obj(r,"clientRequestMonitorSettings"),0);
        std::snprintf(line,sizeof(line),"CLASSIC-PROBE echo clientPlatformName=%.24s streamerVersion=%d secureRTSPSupported=%d sdkVersion=%.8s sdrHdrMode=%d gsStreamerTypeWebRTC=%d requested=%dx%d@%d",
            str(r,"clientPlatformName"),field(r,"streamerVersion"),field(r,"secureRTSPSupported"),str(r,"sdkVersion"),field(r,"sdrHdrMode"),webrtc?1:0,
            field(mon,"widthInPixels"),field(mon,"heightInPixels"),field(mon,"framesPerSecond"));emit();
        // Not a refusal: live, the create echo says SDR and the seat streams HDR10 once the game enables HDR.
        if(field(mon,"sdrHdrMode")==1&&field(r,"sdrHdrMode")==0){std::snprintf(line,sizeof(line),"CLASSIC-PROBE note: server echoes sdrHdrMode=0 for an HDR request (echo only; the stream's SPS decides)");emit();}
    }
    if(*str(session,"signalingUrl")) {
        char resource[256];sanitizedResource(str(session,"signalingUrl"),resource,sizeof(resource));
        std::snprintf(line,sizeof(line),"CLASSIC-PROBE signalingUrl=%s",resource);emit();
    }
    index=0;
    cJSON_ArrayForEach(item,obj(session,"connectionInfo")) {
        const auto* ip=obj(item,"ip");if(cJSON_IsArray(ip))ip=cJSON_GetArrayItem(ip,0);
        char resource[256];sanitizedResource(str(item,"resourcePath"),resource,sizeof(resource));
        std::snprintf(line,sizeof(line),"CLASSIC-PROBE connectionInfo[%d] usage=%d appLevelProtocol=%d protocol=%d ip=%.64s port=%d resourcePath=%s",index++,
            field(item,"usage"),field(item,"appLevelProtocol"),field(item,"protocol"),cJSON_IsString(ip)?ip->valuestring:"",field(item,"port"),resource);emit();
    }
    // Field names only, never values: shows what the classic seat returns beyond the fields above.
    std::size_t used=static_cast<std::size_t>(std::snprintf(line,sizeof(line),"CLASSIC-PROBE keys"));
    cJSON_ArrayForEach(item,session)if(item->string&&used+std::strlen(item->string)+2<sizeof(line))
        used+=static_cast<std::size_t>(std::snprintf(line+used,sizeof(line)-used," %s",item->string));
    emit();
}
bool nameHas(const char* name,const char* word) {
    const auto n=std::strlen(word);
    for(const char* c=name;c&&std::strlen(c)>=n;++c){std::size_t i=0;while(i<n&&(c[i]|32)==word[i])++i;if(i==n)return true;}
    return false;
}
void namedFields(const cJSON* node,std::string& path,std::string& out,unsigned& count,const char* const* words);
void hdrFields(const cJSON* node,std::string& path,std::string& out,unsigned& count) {
    static const char* const words[]={"hdr",nullptr};namedFields(node,path,out,count,words);
}
// Every HDR answer of one session object (phase "create" or "ready"), values only.
void hdrEcho(const Environment& env,const cJSON* session,const char* phase,HdrRequest shape) {
    const auto* r=obj(session,"sessionRequestData");
    const auto* asked=cJSON_GetArrayItem(obj(r,"clientRequestMonitorSettings"),0);
    const auto* seat=cJSON_GetArrayItem(obj(session,"monitorSettings"),0);
    const auto* finalized=obj(session,"finalizedStreamingFeatures");const auto* requested=obj(r,"requestedStreamingFeatures");
    const auto* negotiated=obj(session,"negotiatedStreamProfile");
    note(env,"CLASSIC-HDR echo %s shape=%s session.sdrHdrMode=%d monitorSettings.sdrHdrMode=%d request.sdrHdrMode=%d request.monitor.sdrHdrMode=%d "
             "displayCaps=%d negotiated.enableHdr=%d finalized.bitDepth=%d finalized.trueHdr=%d finalized.hdrColorSpace=%d request.hdrColorSpace=%d enhancedStreamMode=%d -> seat %s",
         phase,hdrRequestName(shape),field(session,"sdrHdrMode"),field(seat,"sdrHdrMode"),field(r,"sdrHdrMode"),field(asked,"sdrHdrMode"),
         cJSON_IsObject(obj(r,"clientDisplayHdrCapabilities"))?1:0,field(negotiated,"enableHdr"),field(finalized,"bitDepth"),field(finalized,"trueHdr"),
         field(finalized,"hdrColorSpace"),field(requested,"hdrColorSpace"),field(session,"enhancedStreamMode",field(r,"enhancedStreamMode")),
         seatHdr(session)==1?"HDR":seatHdr(session)==0?"SDR":"unreported");
    std::string path,fields;unsigned count=0;hdrFields(session,path,fields,count);
    note(env,"CLASSIC-HDR fields %s:%s",phase,fields.empty()?" none":fields.c_str());
}
// Every field whose name mentions one of the words, anywhere in the session object (path=value, scalars only).
void namedFields(const cJSON* node,std::string& path,std::string& out,unsigned& count,const char* const* words) {
    unsigned index=0;
    for(const cJSON* item=node?node->child:nullptr;item;item=item->next,++index) {
        const auto size=path.size();
        if(item->string&&!cJSON_IsArray(node)){if(!path.empty())path+='.';path+=item->string;}
        else {path+='[';path+=std::to_string(index);path+=']';}
        bool named=false;
        if(item->string)for(const char* const* w=words;*w&&!named;++w)named=nameHas(item->string,*w);
        if(cJSON_IsObject(item)||cJSON_IsArray(item)) {
            if(named&&count<16&&out.size()<360){out+=' ';out+=path;out+=cJSON_IsArray(item)?"=[":"={";out+=std::to_string(cJSON_GetArraySize(item));out+=cJSON_IsArray(item)?"]":"}";++count;}
            namedFields(item,path,out,count,words);
        } else if(named&&count<16&&out.size()<360) {
            out+=' ';out+=path;out+='=';
            if(cJSON_IsNumber(item))out+=std::to_string(static_cast<long long>(item->valuedouble));
            else if(cJSON_IsBool(item))out+=cJSON_IsTrue(item)?"true":"false";
            else if(cJSON_IsString(item))out+=std::string(item->valuestring).substr(0,24);
            else out+="null";
            ++count;
        }
        path.resize(size);
    }
}
// Every audio answer of one session object (phase "create" or "ready"): what CloudMatch kept of
// the surround request (audioChannelCount, requestedAudioFormat, surroundAudioInfo...).
void audioEcho(const Environment& env,const cJSON* session,const char* phase,unsigned asked) {
    static const char* const words[]={"audio","surround",nullptr};
    std::string path,fields;unsigned count=0;namedFields(session,path,fields,count,words);
    note(env,"CLASSIC-AUDIO echo %s asked=%uch:%s",phase,asked,fields.empty()?" none":fields.c_str());
}
void capture(const cJSON* session,Result& result) {
    result.status=field(session,"status");
    // bundle_endpoint / media_connection_info inputs (nvst_rtsp.rs, cloudmatch.rs).
    // Rule for usage 17 and 2/17: the first usable entry of a response wins, and a later response
    // (poll, ready) that lists one replaces the earlier choice, for the bundle as for the media.
    const cJSON* item;bool media=false,bundle=false;
    cJSON_ArrayForEach(item,obj(session,"connectionInfo")) {
        const int usage=field(item,"usage"),port=field(item,"port");
        const auto* ip=obj(item,"ip");if(cJSON_IsArray(ip))ip=cJSON_GetArrayItem(ip,0);
        const char* host=cJSON_IsString(ip)?ip->valuestring:"";
        unsigned a,b,c,d;char tail;
        if(usage==17&&port>0&&port<65536&&std::sscanf(host,"%u.%u.%u.%u%c",&a,&b,&c,&d,&tail)==4&&!bundle) {
            std::snprintf(result.bundleIp,sizeof(result.bundleIp),"%s",host);result.bundlePort=port;bundle=true;
        }
        if((usage==2||usage==17)&&!media&&*host&&port>0&&port<65536) {
            std::snprintf(result.mediaIp,sizeof(result.mediaIp),"%s",host);result.mediaPort=port;media=true;
        }
    }
    if(std::string endpoint;rtsp::endpoint(session,endpoint))std::snprintf(result.rtsps,sizeof(result.rtsps),"%s",endpoint.c_str());
    if(const auto* m=cJSON_GetArrayItem(obj(session,"monitorSettings"),0)){result.width=field(m,"widthInPixels",0);result.height=field(m,"heightInPixels",0);result.fps=field(m,"framesPerSecond",0);result.hdr=field(m,"sdrHdrMode");}
    bool profileCodec=false,profileDepth=false; // this poll's profile names them: they win over the finalized ones
    if(const auto* p=obj(session,"negotiatedStreamProfile");cJSON_IsObject(p)) {
        if(const char* resolution=str(p,"resolution");*resolution){int w=0,h=0;if(std::sscanf(resolution,"%dx%d",&w,&h)==2){result.width=w;result.height=h;}}
        if(field(p,"width")>0)result.width=field(p,"width");
        if(field(p,"height")>0)result.height=field(p,"height");
        if(field(p,"fps")>0)result.fps=field(p,"fps");
        if(*str(p,"codec")){std::snprintf(result.codec,sizeof(result.codec),"%s",str(p,"codec"));profileCodec=true;}
        profileDepth=true;
        if(field(p,"bitDepth")>=0)result.bitDepth=field(p,"bitDepth");
        else if(!std::strcmp(str(p,"colorQuality"),"10bit_420"))result.bitDepth=10;
        else if(!std::strcmp(str(p,"colorQuality"),"8bit_420"))result.bitDepth=8;
        else profileDepth=false;
        if(field(p,"enableHdr")>=0)result.hdr=field(p,"enableHdr");
    }
    if(const int hdr=seatHdr(session);hdr>=0)result.hdr=hdr;
    if(const auto* f=obj(session,"finalizedStreamingFeatures")) {
        if(!profileDepth){const int wire=field(f,"bitDepth");if(wire==0||wire==1)result.bitDepth=wire?10:8;}
        // Each poll's own value, so a later grant is never read through an earlier poll's codec.
        if(!profileCodec){const int wire=field(f,"codec");if(wire==1||wire==2)std::snprintf(result.codec,sizeof(result.codec),"%s",wire==2?"H265":"H264");}
    }
}
void noteSink(void* context,const char* line) {const auto& env=*static_cast<const Environment*>(context);if(env.note)env.note(env.noteContext,line);}
std::uint64_t steadyMicros(void*) {return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
// Milestones 3-4 between DESCRIBE and TEARDOWN; classic_stream.cpp bounds it to env.streamMs.
template<class Exchange>
void streamAttempt(const Environment& env,Exchange& exchangeTo,const std::string& target,const rtsp::Headers& common,const std::string& session,
                   const std::string& describe,const ProbeTarget& probe,Result& result,std::string& buffer,std::function<void()>& idle) {
    stream::Context context;context.idle=&idle;
    context.exchange=[&](const char* method,const std::string& uri,const rtsp::Headers& headers,const std::string& body,rtsp::Response& response,unsigned timeoutMs) {
        return exchangeTo(method,uri,headers,body,response,timeoutMs);
    };
    context.keepalive=[&env,&buffer]{
        // WebSocket ping, then drain whatever the server pushed (logged, never parsed as a reply).
        if(env.rtsp.ping)env.rtsp.ping(env.rtsp.context);
        const auto before=buffer.size();env.rtsp.receive(env.rtsp.context,buffer,0);
        if(buffer.size()>before)note(env,"CLASSIC-RTSP server pushed %zu bytes while streaming: \"%s\"",buffer.size()-before,rtsp::preview(buffer.substr(before),200).c_str());
        buffer.clear();
    };
    context.target=target;context.common=common;context.session=session;
    context.udp=env.udp;context.sink=env.sink;if(env.level>=4)context.play=env.session;
    context.clock=env.clock?env.clock:steadyMicros;context.clockContext=env.clockContext;
    context.note=env.note;context.noteContext=env.noteContext;context.verbose=env.verbose;
    stream::Config config;
    // The seat's geometry when it reports one, else the profile that was asked for.
    config.width=static_cast<unsigned>(result.width>0?result.width:probe.width>0?probe.width:3840);
    config.height=static_cast<unsigned>(result.height>0?result.height:probe.height>0?probe.height:2160);
    config.fps=static_cast<unsigned>(result.fps>0?result.fps:probe.fps>0?probe.fps:120);
    // The ANNOUNCE picks the codec. A seat that grants 8 bits (the FREE plan's 1080p60 SDR for a 4K HDR
    // request) gets H.264: this PS5 decodes HEVC only as Main10, and an 8-bit HEVC stream never shows a picture.
    // A seat that names HEVC at 8 bits is refused instead, whatever was asked (as WebRTC refuses it):
    // this stream could not show a picture.
    if(result.bitDepth==8) {
        const std::string named=result.codec;
        if(named=="H265"||named=="h265"||named=="HEVC"||named=="hevc") {
            note(env,"CLASSIC-PROBE seat names 8-bit HEVC, which this PS5 cannot decode: not streaming");
            std::snprintf(result.reason,sizeof(result.reason),"the seat granted 8-bit HEVC, which this PS5 cannot decode");return;
        }
        if(!probe.h264)note(env,"CLASSIC-PROBE seat grants 8 bits: announcing H.264 instead of HEVC");
    }
    config.hevc=!probe.h264&&result.bitDepth!=8;config.bitDepth=config.hevc?10:8;
    // HDR follows the request, as upstream's accepted mode (it reads the echoed client monitor): the
    // CloudMatch echo alone has not been reliable, the SPS the seat then sends decides.
    config.hdr=probe.hdr&&config.hevc&&config.bitDepth==10;result.hdrAnnounced=config.hdr;
    config.bitrateKbps=probe.bitrateKbps>0?static_cast<unsigned>(probe.bitrateKbps):100000;
    config.audioChannels=probe.audioChannels==6||probe.audioChannels==8?probe.audioChannels:2;
    config.keepServerRtcpOnSctp=probe.rtcpOnSctp;config.streamMs=env.streamMs;config.stallMs=env.stallMs;
    config.bundleIp=result.bundleIp;config.bundlePort=static_cast<std::uint16_t>(result.bundlePort);
    config.mediaIp=result.mediaIp;config.mediaPort=static_cast<std::uint16_t>(result.mediaPort);
    note(env,"CLASSIC-PROBE stream start %ux%u@%u codec=%s bitDepth=%u bitrate=%ukbps limit=%ums bundle=%s:%d media=%s:%d",config.width,config.height,config.fps,
         config.hevc?"HEVC":"H264",config.bitDepth,config.bitrateKbps,config.streamMs,result.bundleIp,result.bundlePort,result.mediaIp,result.mediaPort);
    const auto outcome=stream::run(context,describe,config);
    result.rtspSetup=outcome.setup;result.rtspAnnounce=outcome.announce;result.rtspPlay=outcome.play;
    result.frames=outcome.frames;result.keyframes=outcome.keyframes;result.streamFps=outcome.fps;
    result.decoded=outcome.sink.decoded;result.presented=outcome.sink.presented;result.userQuit=outcome.userQuit;result.hdrPresented=outcome.sink.hdr;
    result.serverEnded=outcome.serverEnded;
    if(!outcome.userQuit)std::snprintf(result.reason,sizeof(result.reason),"%s",outcome.reason);
    note(env,"CLASSIC-PROBE stream result %s",outcome.message);
}
// Milestone 2: OPTIONS + DESCRIBE over the NVST RTSP WebSocket, then TEARDOWN. No SETUP, so no media.
void probeRtsp(const Environment& env,const char* sessionId,const ProbeTarget& probe,Result& result) {
    const auto& channel=env.rtsp;
    std::string websocket,target;
    std::snprintf(result.reason,sizeof(result.reason),"the RTSP handshake failed");
    if(!*result.rtsps||!rtsp::urls(result.rtsps,websocket,target)){note(env,"CLASSIC-RTSP skipped: no RTSPS endpoint in connectionInfo");std::snprintf(result.reason,sizeof(result.reason),"the seat offered no RTSPS endpoint");return;}
    note(env,"CLASSIC-RTSP connect %s",websocket.c_str());
    if(env.server)env.server(env.serverContext,target.substr(8).c_str());
    char error[160]{};
    if(!channel.open(channel.context,websocket.c_str(),sessionId,error,sizeof(error))){note(env,"CLASSIC-RTSP connect failed: %s",error);return;}
    const rtsp::Headers common{{"X-GS-Version","14.2"},{"Host",target.substr(8)},{"x-nv-sessionid",sessionId}};
    unsigned cseq=0;std::string buffer;
    // While PLAY is in flight the stream attempt installs a pump here (short polls, UDP serviced).
    std::function<void()> idle;
    auto exchangeTo=[&](const char* method,const std::string& uri,const rtsp::Headers& headers,const std::string& body,rtsp::Response& response,unsigned timeoutMs)->bool {
        ++cseq;
        if(!channel.send(channel.context,rtsp::request(method,uri,cseq,headers,body))){note(env,"CLASSIC-RTSP %s send failed",method);return false;}
        const bool verbose=std::strcmp(method,"OPTIONS")&&std::strcmp(method,"DESCRIBE");
        unsigned waited=0;bool previewed=false;
        for(;;) {
            // Stray CRLF padding (a SETUP reply carried one extra) is not a reply: drop it before looking.
            const auto start=buffer.find_first_not_of("\r\n");
            buffer.erase(0,start==std::string::npos?buffer.size():start);
            if(!previewed&&!buffer.empty()) {
                previewed=true;
                note(env,"CLASSIC-RTSP %s raw bytes=%zu first=\"%s\"",method,buffer.size(),rtsp::preview(buffer,verbose?600:300).c_str());
            }
            for(;;) {
                const int taken=rtsp::take(buffer,response);
                if(taken<0) {
                    note(env,"CLASSIC-RTSP %s malformed response bytes=%zu raw=\"%s\"",method,buffer.size(),rtsp::preview(buffer,300).c_str());
                    // Resynchronise on the next status line instead of giving up on the channel.
                    const auto next=buffer.find("RTSP/1.0 ",1);
                    if(next==std::string::npos){buffer.clear();break;}
                    buffer.erase(0,next);continue;
                }
                if(!taken)break;
                previewed=false;
                if(response.request) {
                    note(env,"CLASSIC-RTSP server request method=%.24s cseq=%u body=%zu headers=%zu (ignored) body=\"%s\"",response.method.c_str(),response.cseq,
                         response.body.size(),response.headers.size(),rtsp::preview(response.body,200).c_str());
                    continue;
                }
                if(response.status>0&&(response.cseq==cseq||!response.cseq)) {
                    note(env,"CLASSIC-RTSP %s status=%d cseq=%u body=%zu public=%.120s",method,response.status,response.cseq,response.body.size(),response.header("Public").c_str());
                    return true;
                }
                note(env,"CLASSIC-RTSP %s skipped response status=%d cseq=%u (expected %u)",method,response.status,response.cseq,cseq);
            }
            // What arrived in the last slice was parsed above before the deadline is checked.
            if(waited>=timeoutMs)break;
            const unsigned slice=idle?5:100;
            if(!channel.receive(channel.context,buffer,slice)){note(env,"CLASSIC-RTSP %s channel closed",method);return false;}
            if(idle)idle();
            waited+=slice;
        }
        note(env,"CLASSIC-RTSP %s timed out after %ums (buffer=%zu)",method,timeoutMs,buffer.size());return false;
    };
    auto exchange=[&](const char* method,const rtsp::Headers& headers,rtsp::Response& response,unsigned timeoutMs) {
        return exchangeTo(method,target,headers,{},response,timeoutMs);
    };
    rtsp::Response options;
    if(exchange("OPTIONS",common,options,env.rtspTimeoutMs)) {
        result.rtspOptions=options.status;
        auto describeHeaders=common;describeHeaders.emplace_back("Accept","application/sdp");describeHeaders.emplace_back("x-nv-abtesting","2");
        rtsp::Response describe;
        if(exchange("DESCRIBE",describeHeaders,describe,env.rtspTimeoutMs)) {
            result.rtspDescribe=describe.status;
            std::string session=describe.header("Session");
            if(const auto semi=session.find(';');semi!=std::string::npos)session.resize(semi);
            note(env,"CLASSIC-RTSP describe session=%s contentType=%.40s",session.empty()?"absent":"present",describe.header("Content-Type").c_str());
            rtsp::summarize(describe.body,noteSink,const_cast<Environment*>(&env),env.verbose);
            {
                // Surround diagnostics: every DESCRIBE section that mentions audio (bounded). Lines can pack
                // several sections with ";;" or "||" (one may hold the ICE password), so each section is
                // checked alone and a sensitive attribute's value is redacted as in rtsp::summarize.
                unsigned shown=0;std::size_t at=0;const auto& body=describe.body;
                while(at<body.size()&&shown<24) {
                    auto next=body.find_first_of("\r\n",at);if(next==std::string::npos)next=body.size();
                    const auto line=body.substr(at,next-at);std::size_t piece=0;
                    while(piece<=line.size()&&shown<24) {
                        auto split=line.find(";;",piece);const auto bar=line.find("||",piece);
                        if(bar!=std::string::npos&&(split==std::string::npos||bar<split))split=bar;
                        if(split==std::string::npos)split=line.size();
                        std::string text=line.substr(piece,split-piece);piece=split+2;
                        if(!nameHas(text.c_str(),"audio")&&!nameHas(text.c_str(),"surround")&&!nameHas(text.c_str(),"opus"))continue;
                        if(text.rfind("a=",0)==0) {
                            const auto colon=text.find(':');
                            std::string name=text.substr(2,colon==std::string::npos?std::string::npos:colon-2);
                            if(name.rfind("x-nv-",0)==0)name.erase(0,5);
                            if(colon!=std::string::npos&&rtsp::sensitive(name))text=text.substr(0,colon+1)+"<"+std::to_string(text.size()-colon-1)+" bytes>";
                        }
                        if(text.size()>200)text.resize(200);
                        note(env,"CLASSIC-AUDIO describe %s",text.c_str());++shown;
                    }
                    at=next+1;
                }
                if(!shown)note(env,"CLASSIC-AUDIO describe: no audio line");
            }
            if(env.level>=3&&!session.empty()&&describe.status==200)streamAttempt(env,exchangeTo,target,common,session,describe.body,probe,result,buffer,idle);
            if(!session.empty()) {
                auto teardown=common;teardown.emplace_back("Session",session);
                rtsp::Response closed;exchange("TEARDOWN",teardown,closed,1000);
            }
        }
    }
    channel.close(channel.context);
}
bool conflict(const cJSON* root) {
    const auto* status=obj(root,"requestStatus");
    return field(status,"statusCode")==11||std::strstr(str(status,"statusDescription"),"SESSION_LIMIT")!=nullptr;
}
// Shared by run() and resume() once the seat exists: poll until ready, RTSP/stream, release.
Result attach(const Environment& env,const char* control,const char* allocationBase,const char* sessionId,const char* jwt,const char* device,const ProbeTarget& target,Result& result,unsigned endpointPolls=0);
}
const char* hdrRequestName(HdrRequest shape) noexcept {
    return shape==HdrRequest::capabilities?"capabilities":"upstream";
}
int seatHdr(const cJSON* session) noexcept {
    if(const auto* v=obj(session,"sdrHdrMode"))return integer(v)==1?1:0;
    if(const auto* p=obj(session,"negotiatedStreamProfile");cJSON_IsObject(p)&&obj(p,"enableHdr")&&!cJSON_IsNull(obj(p,"enableHdr")))return integer(obj(p,"enableHdr"))==1?1:0;
    if(const auto* v=obj(cJSON_GetArrayItem(obj(session,"monitorSettings"),0),"sdrHdrMode"))return integer(v)==1?1:0;
    if(const auto* v=obj(obj(session,"sessionRequestData"),"sdrHdrMode"))return integer(v)==1?1:0;
    return -1;
}
bool targetFor(const StreamSettings& settings,ProbeTarget& target,const char*& reason,bool alliance) noexcept {
    reason=nullptr;target={};
    if(settings.engine==StreamEngine::webrtc){reason="WebRTC chosen in settings";return false;}
    if(alliance&&settings.engine==StreamEngine::automatic){reason="Alliance partner seats use WebRTC in Auto";return false;}
    if(!settings.hardware()){reason="classic streaming needs hardware decoding";return false;}
    // HDR profiles stay on classic (Auto and Classic): HDR is requested, and a seat that stays SDR
    // streams SDR 10-bit rather than falling back to WebRTC.
    target.width=settings.width;target.height=settings.height;target.fps=settings.fps;target.bitrateKbps=settings.bitrate_kbps;
    target.hdr=settings.hdr();target.tenBit=settings.tenBit();target.h264=!settings.tenBit();
    setGameLanguage(target.gameLanguage,settings.game_language);
    target.stream=target.play=true;
    return true;
}
bool parseTarget(const char* text,ProbeTarget& target) noexcept {
    ProbeTarget parsed;
    if(!text)return false;
    while(*text==' '||*text=='\t'||*text=='\n'||*text=='\r')++text;
    if(!*text){target=parsed;return true;}
    int w=0,h=0,fps=0,used=0;
    if(std::sscanf(text,"%dx%d@%d%n",&w,&h,&fps,&used)!=3)return false;
    if(w<640||w>7680||h<360||h>4320||fps<30||fps>240)return false;
    parsed.width=w;parsed.height=h;parsed.fps=fps;
    char mode[16]{};int consumed=0;const char* rest=text+used;
    while(std::sscanf(rest,"%15s%n",mode,&consumed)==1) {
        rest+=consumed;
        if(!std::strcmp(mode,"sdr"))parsed.hdr=false;
        else if(!std::strcmp(mode,"8bit")){parsed.hdr=false;parsed.tenBit=false;}
        else if(!std::strcmp(mode,"hevc"))parsed.hevcHint=true;
        else if(!std::strcmp(mode,"h264"))parsed.h264=true;
        else if(!std::strcmp(mode,"rtcpsctp"))parsed.rtcpOnSctp=true;
        else if(!std::strcmp(mode,"stream"))parsed.stream=true;
        else if(!std::strcmp(mode,"play"))parsed.stream=parsed.play=true;
        else if(std::strcmp(mode,"hdr"))return false;
    }
    target=parsed;return true;
}
std::string createBody(const ProbeTarget& target,int appId,const char* title,bool accountLinked,const char* device,const char* subSession) {
    auto* root=cJSON_CreateObject();auto* r=cJSON_AddObjectToObject(root,"sessionRequestData");
    cJSON_AddNumberToObject(r,"appId",appId);
    cJSON_AddStringToObject(r,"internalTitle",title?title:"");
    cJSON_AddItemToArray(cJSON_AddArrayToObject(r,"availableSupportedControllers"),cJSON_CreateNumber(2));
    cJSON_AddNumberToObject(r,"preferredController",2);
    cJSON_AddNullToObject(r,"networkTestSessionId");
    cJSON_AddNullToObject(r,"parentSessionId");
    cJSON_AddStringToObject(r,"clientIdentification","GFN-PC");
    cJSON_AddStringToObject(r,"deviceHashId",device?device:"");
    cJSON_AddStringToObject(r,"clientVersion","30.0");
    cJSON_AddStringToObject(r,"sdkVersion","2.0");
    cJSON_AddStringToObject(r,"streamerVersion","14");
    cJSON_AddStringToObject(r,"clientPlatformName","Windows");
    auto* monitor=cJSON_CreateObject();cJSON_AddItemToArray(cJSON_AddArrayToObject(r,"clientRequestMonitorSettings"),monitor);
    for(const char* key:{"monitorId","positionX","positionY"})cJSON_AddNumberToObject(monitor,key,0);
    cJSON_AddNumberToObject(monitor,"widthInPixels",target.width);cJSON_AddNumberToObject(monitor,"heightInPixels",target.height);
    cJSON_AddNumberToObject(monitor,"framesPerSecond",target.fps);cJSON_AddNumberToObject(monitor,"sdrHdrMode",target.hdr?1:0);
    if(target.hdr){
        // monitor_display_data defaults when no display metadata is known.
        auto* display=cJSON_AddObjectToObject(monitor,"displayData");
        cJSON_AddNumberToObject(display,"desiredContentMaxLuminance",1000);cJSON_AddNumberToObject(display,"desiredContentMinLuminance",0);
        cJSON_AddNumberToObject(display,"desiredContentMaxFrameAverageLuminance",400);
    } else cJSON_AddNullToObject(monitor,"displayData");
    cJSON_AddNullToObject(monitor,"hdr10PlusGamingData");cJSON_AddNumberToObject(monitor,"dpi",96);
    cJSON_AddBoolToObject(r,"useOps",true);
    cJSON_AddNumberToObject(r,"audioMode",2);
    auto* meta=cJSON_AddArrayToObject(r,"metaData");
    // Stereo keeps upstream's exact shape ("2"); surround carries the channel count like cloud.cpp.
    const bool surround=target.audioChannels==6||target.audioChannels==8;
    const std::string channels=std::to_string(surround?target.audioChannels:2);
    const char* keys[]={"wssignaling","SubSessionId","surroundAudioInfo"};const char* values[]={"1",subSession?subSession:"",channels.c_str()};
    for(int i=0;i<3;++i){auto* m=cJSON_CreateObject();cJSON_AddStringToObject(m,"key",keys[i]);cJSON_AddStringToObject(m,"value",values[i]);cJSON_AddItemToArray(meta,m);}
    cJSON_AddNumberToObject(r,"sdrHdrMode",target.hdr?1:0);
    const bool capabilities=target.hdr&&target.hdrRequest==HdrRequest::capabilities;
    if(capabilities) {
        // The Electron client's HDR display capability object (version 1, HDR EOTF supported).
        auto* caps=cJSON_AddObjectToObject(r,"clientDisplayHdrCapabilities");
        cJSON_AddNumberToObject(caps,"version",1);cJSON_AddNumberToObject(caps,"hdrEdrSupportedFlagsInUint32",1);cJSON_AddNumberToObject(caps,"staticMetadataDescriptorId",0);
    } else cJSON_AddNullToObject(r,"clientDisplayHdrCapabilities");
    cJSON_AddNumberToObject(r,"surroundAudioInfo",0);
    cJSON_AddNumberToObject(r,"remoteControllersBitmap",0);
    cJSON_AddNumberToObject(r,"clientTimezoneOffset",0);
    cJSON_AddNumberToObject(r,"enhancedStreamMode",0);
    cJSON_AddNumberToObject(r,"appLaunchMode",2);
    cJSON_AddBoolToObject(r,"secureRTSPSupported",true);
    cJSON_AddNullToObject(r,"partnerCustomData");
    cJSON_AddBoolToObject(r,"accountLinked",accountLinked);
    cJSON_AddBoolToObject(r,"enablePersistingInGameSettings",target.persistGameSettings);
    cJSON_AddNumberToObject(r,"requestedAudioFormat",surround?(target.audioChannels==8?3:2):0);
    cJSON_AddNumberToObject(r,"userAge",25);
    auto* f=cJSON_AddObjectToObject(r,"requestedStreamingFeatures");
    cJSON_AddBoolToObject(f,"reflex",target.fps>=120);
    // HEVC: bit depth 1 when HDR or 10-bit SDR is asked, 4:2:0 chroma.
    cJSON_AddNumberToObject(f,"bitDepth",target.hdr||target.tenBit?1:0);
    cJSON_AddBoolToObject(f,"cloudGsync",false);cJSON_AddBoolToObject(f,"enabledL4S",false);
    cJSON_AddNumberToObject(f,"supportedHidDevices",0);cJSON_AddNumberToObject(f,"profile",0);
    cJSON_AddBoolToObject(f,"fallbackToLogicalResolution",false);cJSON_AddNumberToObject(f,"chromaFormat",0);
    for(const char* key:{"prefilterMode","prefilterSharpness","prefilterNoiseReduction","hudStreamingMode"})cJSON_AddNumberToObject(f,key,0);
    auto* dlss=cJSON_AddObjectToObject(f,"dlssOverrides");
    for(const char* key:{"srMode","srModel","rrModel","fgMode","fgModel"})cJSON_AddNumberToObject(dlss,key,0);
    cJSON_AddNumberToObject(dlss,"srScale",100);
    // Off by default (upstream announces the codec at RTSP time). "hevc" adds the codec hint the
    // WebRTC body carries, to see whether CloudMatch needs it before keeping HDR.
    if(target.hevcHint)cJSON_AddNumberToObject(f,"codec",2);
    if(capabilities){cJSON_AddNumberToObject(f,"sdrColorSpace",2);cJSON_AddNumberToObject(f,"hdrColorSpace",4);}
    // Surround only (stereo keeps upstream's shape): the channel count the WebRTC body carries too.
    if(surround)cJSON_AddNumberToObject(f,"audioChannelCount",target.audioChannels);
    cJSON_AddNumberToObject(f,"mouseMovementFlags",0);cJSON_AddBoolToObject(f,"trueHdr",false);cJSON_AddNullToObject(f,"hidDevices");
    cJSON_AddNullToObject(r,"transport");
    char* text=cJSON_PrintUnformatted(root);cJSON_Delete(root);
    std::string body=text?text:"";cJSON_free(text);return body;
}
void describe(const cJSON* session,const Note sink,void* context) {describeTo(session,sink,context);}
SeatProgress seatProgress(const cJSON* session) {
    SeatProgress p;
    const int step=field(obj(session,"seatSetupInfo"),"seatSetupStep");p.setupStep=step>=0&&step<=6?step:-1;
    for(const cJSON* queue:{obj(session,"queuePosition"),obj(obj(session,"seatSetupInfo"),"queuePosition"),obj(obj(session,"sessionProgress"),"queuePosition"),obj(obj(session,"progressInfo"),"queuePosition")}) {
        const int position=integer(queue,-1000);
        if(position!=-1000){p.queuePosition=position>0?position:-1;break;}
    }
    p.stage=p.queuePosition>0||p.setupStep==1?Stage::waiting:Stage::setup;
    return p;
}
Result run(const Environment& env,const char* allocationBase,const char* keyboardLayout,const char* jwt,const char* device,const Game& game,const ProbeTarget& target) {
    Result result;
    auto done=[&]{note(env,"CLASSIC-PROBE result %s",result.message);return result;};
#define FINISH(...) do{std::snprintf(result.message,sizeof(result.message),__VA_ARGS__);return done();}while(0)
    const int appId=std::atoi(game.id);
    if(!env.request||!allocationBase||!*allocationBase||appId<=0)FINISH("not started: missing endpoint or game");
    char subSession[37];if(!newUuid(subSession))FINISH("not started: no entropy");
    note(env,"CLASSIC-PROBE start target=%dx%d@%d bitrate=%dkbps hdr=%d tenBit=%d hevcHint=%d language=%s appId=%d identity=NATIVE/NVIDIA-CLASSIC platform=Windows streamerVersion=14 secureRTSP=1",
         target.width,target.height,target.fps,target.bitrateKbps,target.hdr,target.tenBit,target.hevcHint,effectiveGameLanguage(target.gameLanguage),appId);
    note(env,"CLASSIC-HDR game appId=%d title=\"%.80s\" store=%.24s catalogFeatures=%u catalogHdr=%d%s%s hdrRequested=%d",appId,game.title,game.store,
         game.catalogFeatures,game.catalogHdr,*game.catalogHdrKey?" key=":"",game.catalogHdrKey,target.hdr?1:0);
    char url[768];std::snprintf(url,sizeof(url),"%sv2/session?keyboardLayout=%s&languageCode=%s",allocationBase,keyboardLayout&&*keyboardLayout?keyboardLayout:"en-US_qwerty",effectiveGameLanguage(target.gameLanguage));
    char sessionId[128]{},control[512];std::snprintf(control,sizeof(control),"%s",allocationBase);
    // HDR (docs/CLASSIC_STREAMER.md section 9): one request with the capabilities shape, and the
    // first seat is kept whatever its create answer says. Live, CloudMatch answers sdrHdrMode 0 at
    // create while the seat streams HDR10 once the ANNOUNCE asks for it: the echo is logged only.
    result.hdrRequested=target.hdr;
    ProbeTarget sent=target;if(target.hdr)sent.hdrRequest=HdrRequest::capabilities;
    const std::string body=createBody(sent,appId,game.title,game.owned,device,subSession);
    {
        // What actually went on the wire for HDR (the server echo may differ: see "echo" below).
        auto* wire=cJSON_Parse(body.c_str());const auto* r=obj(wire,"sessionRequestData");
        const auto* m=cJSON_GetArrayItem(obj(r,"clientRequestMonitorSettings"),0);const auto* f=obj(r,"requestedStreamingFeatures");
        {
            static const char* const words[]={"audio","surround",nullptr};
            std::string path,fields;unsigned count=0;namedFields(wire,path,fields,count,words);
            note(env,"CLASSIC-AUDIO sent asked=%uch:%s",target.audioChannels,fields.empty()?" none":fields.c_str());
        }
        note(env,"CLASSIC-PROBE sent sdrHdrMode=%d monitor.sdrHdrMode=%d monitor.displayData=%d bitDepth=%d chromaFormat=%d codec=%d",
             field(r,"sdrHdrMode"),field(m,"sdrHdrMode"),cJSON_IsObject(obj(m,"displayData"))?1:0,field(f,"bitDepth"),field(f,"chromaFormat"),field(f,"codec"));
        if(sent.hdr) {
            const auto* d=obj(m,"displayData");
            note(env,"CLASSIC-HDR request shape=%s sdrHdrMode=%d monitor.sdrHdrMode=%d displayData=%d/%d/%d displayCaps=%d trueHdr=%d sdrColorSpace=%d hdrColorSpace=%d codec=%d",
                 hdrRequestName(sent.hdrRequest),field(r,"sdrHdrMode"),field(m,"sdrHdrMode"),field(d,"desiredContentMaxLuminance"),field(d,"desiredContentMinLuminance"),
                 field(d,"desiredContentMaxFrameAverageLuminance"),cJSON_IsObject(obj(r,"clientDisplayHdrCapabilities"))?1:0,field(f,"trueHdr"),field(f,"sdrColorSpace"),
                 field(f,"hdrColorSpace"),field(f,"codec"));
        }
        cJSON_Delete(wire);
    }
    {
        const auto r=env.request(env.context,"POST",url,body.c_str(),jwt,device);
        Json root(r);const auto* status=obj(root.p,"requestStatus");const auto* session=obj(root.p,"session");
        note(env,"CLASSIC-PROBE create http=%ld statusCode=%d statusDescription=%.64s unifiedErrorCode=%.24s%s",
             r.status,field(status,"statusCode"),str(status,"statusDescription"),
             cJSON_IsNumber(obj(status,"unifiedErrorCode"))?std::to_string(field(status,"unifiedErrorCode")).c_str():str(status,"unifiedErrorCode"),
             r.error?" transport-error":"");
        if(field(status,"statusCode")==18||std::strstr(str(status,"statusDescription"),"ENTITLEMENT_FAILURE")) {
            result.notEntitled=true;
            std::snprintf(result.reason,sizeof(result.reason),"NVIDIA refused this store version (code %d, %.40s)",field(status,"statusCode"),str(status,"statusDescription"));
        }
        if(const char* plain=plainRefusal(field(status,"statusCode")))std::snprintf(result.reason,sizeof(result.reason),"%s",plain);
        if(root.p&&conflict(root.p)){result.conflict=true;std::snprintf(result.reason,sizeof(result.reason),"another cloud session is active");FINISH("another cloud session is active; stop it first (nothing allocated)");}
        if(cJSON_IsObject(session)&&safeId(str(session,"sessionId")))std::snprintf(sessionId,sizeof(sessionId),"%s",str(session,"sessionId"));
        if(cJSON_IsObject(session)){describeTo(session,env.note,env.noteContext);capture(session,result);}
        if(sent.hdr&&cJSON_IsObject(session)){hdrEcho(env,session,"create",sent.hdrRequest);result.hdrEcho=seatHdr(session);}
        if(cJSON_IsObject(session))audioEcho(env,session,"create",target.audioChannels);
        char learned[512];
        if(*sessionId&&controlBase(session,learned,sizeof(learned))&&(!env.trust||env.trust(env.context,learned)))std::snprintf(control,sizeof(control),"%s",learned);
        if(!*sessionId){
            if(r.error)std::snprintf(result.reason,sizeof(result.reason),"NVIDIA could not be reached");
            else if(!*result.reason)std::snprintf(result.reason,sizeof(result.reason),"NVIDIA refused the classic session (code %d)",field(status,"statusCode"));
            FINISH("CloudMatch refused the native classic identity (http %ld code %d)",r.status,field(status,"statusCode"));
        }
        // A refused create can still name a session (codes 18 and 89): only an accepted one is recorded.
        if(r.status>=200&&r.status<300&&field(status,"statusCode")==1&&env.seatRecord)env.seatRecord(env.seatContext,sessionId);
    }
    result.hdrShape=sent.hdrRequest;
    result.allocated=true;
    return attach(env,control,allocationBase,sessionId,jwt,device,target,result);
#undef FINISH
}
Result resume(const Environment& env,const char* controlBase,const char* jwt,const char* device,const char* sessionId,const ProbeTarget& target) {
    Result result;
    if(!env.request||!controlBase||!*controlBase||!sessionId||!safeId(sessionId)) {
        std::snprintf(result.reason,sizeof(result.reason),"the resumed classic session has no usable seat");
        std::snprintf(result.message,sizeof(result.message),"not resumed: missing endpoint or session");
        note(env,"CLASSIC-PROBE result %s",result.message);return result;
    }
    note(env,"CLASSIC-PROBE resume target=%dx%d@%d bitrate=%dkbps hdr=%d tenBit=%d identity=NATIVE/NVIDIA-CLASSIC (existing seat, no create)",
         target.width,target.height,target.fps,target.bitrateKbps,target.hdr,target.tenBit);
    // The seat exists: no create, release it at the end as run() does (control origin only).
    result.allocated=true;result.hdrRequested=target.hdr;result.hdrShape=target.hdr?HdrRequest::capabilities:HdrRequest::upstream;
    char control[512];std::snprintf(control,sizeof(control),"%s",controlBase);
    return attach(env,control,control,sessionId,jwt,device,target,result);
}
Result resume(const Environment& env,const char* controlBase,const char* keyboardLayout,const char* jwt,const char* device,const char* sessionId,const Game& game,const ProbeTarget& target) {
    Result result;
    const int appId=std::atoi(game.id);
    if(!env.request||!controlBase||!*controlBase||!sessionId||!safeId(sessionId)||appId<=0) {
        std::snprintf(result.reason,sizeof(result.reason),"the resumed classic session has no usable seat");
        std::snprintf(result.message,sizeof(result.message),"not resumed: missing endpoint, session or game");
        note(env,"CLASSIC-PROBE result %s",result.message);return result;
    }
    note(env,"CLASSIC-PROBE resume target=%dx%d@%d bitrate=%dkbps hdr=%d tenBit=%d appId=%d identity=NATIVE/NVIDIA-CLASSIC (existing seat, RESUME with the create body)",
         target.width,target.height,target.fps,target.bitrateKbps,target.hdr,target.tenBit,appId);
    result.allocated=true;result.hdrRequested=target.hdr;result.hdrShape=target.hdr?HdrRequest::capabilities:HdrRequest::upstream;
    char control[512];std::snprintf(control,sizeof(control),"%s",controlBase);
    char url[768];std::snprintf(url,sizeof(url),"%sv2/session/%s",control,sessionId);
    {
        // The seat as the killed client left it (before RESUME): does it still offer RTSPS?
        const auto r=env.request(env.context,"GET",url,nullptr,jwt,device);
        Json root(r);const auto* session=obj(root.p,"session");
        note(env,"CLASSIC-PROBE resume before http=%ld status=%d%s",r.status,field(session,"status"),r.error?" transport-error":"");
        if(cJSON_IsObject(session)){describeTo(session,env.note,env.noteContext);capture(session,result);}
    }
    // Still queued or being set up: nothing to resume yet (as Cloud::recover), attach() waits for it as run() does.
    if(result.status!=1&&result.status!=6) {
        // RESUME (action 2) with the full native create body: a thin body turned the seat's
        // connectionInfo into WebRTC signaling (usage 14 / protocol 5, /nvst/) with no RTSPS.
        // A RESUME that cannot be sent or fails keeps the seat (allocated, not released): the launcher
        // then keeps it and its session.bin record, as Cloud::recover does for a failed WebRTC RESUME.
        auto kept=[&](const char* why){
            std::snprintf(result.reason,sizeof(result.reason),"the cloud session could not be resumed (%s); it is kept",why);
            std::snprintf(result.message,sizeof(result.message),"not resumed: %s (seat kept)",why);
            note(env,"CLASSIC-PROBE result %s",result.message);return result;
        };
        char subSession[37];if(!newUuid(subSession))return kept("no entropy for the resume identity");
        ProbeTarget sent=target;if(target.hdr)sent.hdrRequest=HdrRequest::capabilities;
        auto* body=cJSON_Parse(createBody(sent,appId,game.title,game.owned,device,subSession).c_str());
        if(body){cJSON_AddNumberToObject(body,"action",2);cJSON_AddStringToObject(body,"data","RESUME");cJSON_AddNullToObject(body,"metaData");cJSON_AddNullToObject(body,"adUpdates");}
        char* encoded=body?cJSON_PrintUnformatted(body):nullptr;cJSON_Delete(body);
        char putUrl[768];std::snprintf(putUrl,sizeof(putUrl),"%s?keyboardLayout=%s&languageCode=%s",url,keyboardLayout&&*keyboardLayout?keyboardLayout:"en-US_qwerty",effectiveGameLanguage(target.gameLanguage));
        const auto r=encoded?env.request(env.context,"PUT",putUrl,encoded,jwt,device):Response{};
        const bool built=encoded!=nullptr;if(encoded)cJSON_free(encoded);
        Json root(r);const auto* status=obj(root.p,"requestStatus");
        note(env,"CLASSIC-PROBE resume put http=%ld statusCode=%d statusDescription=%.64s%s",r.status,field(status,"statusCode"),str(status,"statusDescription"),r.error?" transport-error":"");
        if(const auto* session=obj(root.p,"session");cJSON_IsObject(session))describeTo(session,env.note,env.noteContext);
        // As Cloud::recover: SESSION_NOT_PAUSED (34) is not a failure, the seat is already running.
        const bool notPaused=field(status,"statusCode")==34||std::strstr(str(status,"statusDescription"),"SESSION_NOT_PAUSED");
        if(!built)return kept("out of memory");
        if(r.error)return kept("NVIDIA could not be reached");
        if(!notPaused&&(r.status<200||r.status>=300||field(status,"statusCode")!=1))return kept("NVIDIA refused the resume");
    }
    result.status=result.bitDepth=-1;result.rtsps[0]=0;result.codec[0]=0; // read the seat afresh after RESUME (no stale depth from before it)
    return attach(env,control,control,sessionId,jwt,device,target,result,20);
}
namespace {
Result attach(const Environment& env,const char* control,const char* allocationBase,const char* sessionId,const char* jwt,const char* device,const ProbeTarget& target,Result& result,unsigned endpointPolls) {
    auto done=[&]{note(env,"CLASSIC-PROBE result %s",result.message);return result;};
#define FINISH(...) do{std::snprintf(result.message,sizeof(result.message),__VA_ARGS__);return done();}while(0)
    // Release on the learned control origin first, then the allocation origin.
    auto release=[&]{
        for(const char* base:{control,allocationBase}) {
            char deleteUrl[768];std::snprintf(deleteUrl,sizeof(deleteUrl),"%sv2/session/%s",base,sessionId);
            const auto r=env.request(env.context,"DELETE",deleteUrl,nullptr,jwt,device);
            note(env,"CLASSIC-PROBE release http=%ld%s",r.status,r.error?" transport-error":"");
            if(!r.error&&((r.status>=200&&r.status<300)||r.status==404||r.status==410))return true;
            if(base==allocationBase||!std::strcmp(control,allocationBase))break;
        }
        return false;
    };
    int lastStatus=result.status;
    bool cancelled=false;
    for(unsigned poll=0;poll<env.maxPolls&&result.status!=2&&result.status!=3&&result.status!=7;++poll) {
        if(env.sleep)env.sleep(env.sleepContext,env.pollIntervalMs);
        if(env.cancelled&&env.cancelled(env.cancelContext)){cancelled=result.userQuit=true;note(env,"CLASSIC-PROBE cancelled by the user while the seat was starting (poll %u)",poll);break;}
        char pollUrl[768];std::snprintf(pollUrl,sizeof(pollUrl),"%sv2/session/%s",control,sessionId);
        const auto r=env.request(env.context,"GET",pollUrl,nullptr,jwt,device);
        Json root(r);const auto* session=obj(root.p,"session");
        if(r.error||r.status<200||r.status>=300||!cJSON_IsObject(session)) {
            note(env,"CLASSIC-PROBE poll http=%ld statusCode=%d%s",r.status,field(obj(root.p,"requestStatus"),"statusCode"),r.error?" transport-error":"");
            if(r.status==404)break;
            continue;
        }
        capture(session,result);
        if(env.progress) {
            char line[96];const int queue=field(session,"queuePosition",field(obj(session,"seatSetupInfo"),"queuePosition"));
            if(queue>0)std::snprintf(line,sizeof(line),"Classic session: queue position %d...",queue);
            else std::snprintf(line,sizeof(line),"Classic session: preparing the seat (status %d)...",result.status);
            env.progress(env.progressContext,line);
        }
        if(env.stage&&result.status!=2&&result.status!=3&&result.status!=7)env.stage(env.progressContext,seatProgress(session));
        if(result.status!=lastStatus||result.status==2||result.status==3) {
            describeTo(session,env.note,env.noteContext);lastStatus=result.status;
            if(target.hdr&&(result.status==2||result.status==3)){hdrEcho(env,session,"ready",result.hdrShape);result.hdrEcho=seatHdr(session);}
            if(result.status==2||result.status==3)audioEcho(env,session,"ready",target.audioChannels);
        }
    }
    // Resume: a seat can report ready before it offers an RTSPS endpoint again (live, the first poll
    // after RESUME listed only a usage 14 / protocol 5 entry). Keep polling a bounded while for one.
    for(unsigned poll=0;poll<endpointPolls&&!cancelled&&(result.status==2||result.status==3)&&!*result.rtsps;++poll) {
        if(env.sleep)env.sleep(env.sleepContext,env.pollIntervalMs);
        if(env.cancelled&&env.cancelled(env.cancelContext)){cancelled=result.userQuit=true;note(env,"CLASSIC-PROBE cancelled by the user while waiting for the RTSPS endpoint (poll %u)",poll);break;}
        char pollUrl[768];std::snprintf(pollUrl,sizeof(pollUrl),"%sv2/session/%s",control,sessionId);
        const auto r=env.request(env.context,"GET",pollUrl,nullptr,jwt,device);
        Json root(r);const auto* session=obj(root.p,"session");
        if(r.error||r.status<200||r.status>=300||!cJSON_IsObject(session)){note(env,"CLASSIC-PROBE endpoint poll http=%ld%s",r.status,r.error?" transport-error":"");if(r.status==404)break;continue;}
        capture(session,result);
        if(*result.rtsps||poll%5==4){note(env,"CLASSIC-PROBE endpoint poll %u status=%d rtsps=%d",poll,result.status,*result.rtsps?1:0);describeTo(session,env.note,env.noteContext);}
    }
    result.ready=!cancelled&&(result.status==2||result.status==3);
    // A refusal can still name a session (live: 403 code 18 or 500 code 89 with a sessionId, then poll 404): keep its reason.
    if(!result.ready&&!cancelled&&!*result.reason)std::snprintf(result.reason,sizeof(result.reason),"the cloud seat did not become ready (status %d)",result.status);
    if(result.ready&&env.seatRecord)env.seatRecord(env.seatContext,sessionId);
    if(result.ready&&env.stage){SeatProgress connecting;connecting.stage=Stage::connecting;env.stage(env.progressContext,connecting);}
    if(result.ready&&env.rtsp.open&&env.rtsp.send&&env.rtsp.receive&&env.rtsp.close)probeRtsp(env,sessionId,target,result);
    // Always release the seat, on the learned control origin first, then the allocation origin.
    result.released=release();
    if(env.level>=3&&result.rtspDescribe==200)
        FINISH("%s %dx%d@%d bitDepth=%d rtsp=%d/%d setup=%d announce=%d play=%d frames=%llu key=%llu fps=%.1f decoded=%u presented=%u released=%d",
               result.ready?"granted":"not ready",result.width,result.height,result.fps,result.bitDepth,result.rtspOptions,result.rtspDescribe,
               result.rtspSetup,result.rtspAnnounce,result.rtspPlay,result.frames,result.keyframes,result.streamFps,result.decoded,result.presented,result.released?1:0);
    FINISH("%s %dx%d@%d codec=%s bitDepth=%d hdr=%d status=%d rtsp=%d/%d released=%d",result.ready?"granted":"not ready",
                  result.width,result.height,result.fps,*result.codec?result.codec:"?",result.bitDepth,result.hdr,result.status,
                  result.rtspOptions,result.rtspDescribe,result.released?1:0);
#undef FINISH
}
}
}
