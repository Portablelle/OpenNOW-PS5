// SPDX-License-Identifier: GPL-3.0-or-later
// Protocol adapted from pinned OpenNOW-Switch gfn/catalog and cloud_session.
#include "cloud.hpp"
#include "cloud_endpoint.hpp"
#include "random.hpp"
#include "vendor/cJSON.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <initializer_list>
#include <climits>
#include <cmath>
#include <ctime>
#include <string>
#include <utility>
namespace opennow {
namespace {
const char* str(const cJSON* j,const char* k) {auto* v=cJSON_GetObjectItemCaseSensitive(j,k);return cJSON_IsString(v)?v->valuestring:"";}
const cJSON* obj(const cJSON* j,const char* k) {return cJSON_GetObjectItemCaseSensitive(j,k);}
int num(const cJSON* j,const char* k,int fallback=0) {auto* v=obj(j,k);return cJSON_IsNumber(v)?v->valueint:fallback;}
bool integer(const cJSON* v,int& out) {
    if(cJSON_IsNumber(v)) {
        if(!std::isfinite(v->valuedouble)||v->valuedouble<INT_MIN||v->valuedouble>INT_MAX)return false;
        const int value=static_cast<int>(v->valuedouble);if(v->valuedouble!=value)return false;
        out=value;return true;
    }
    if(!cJSON_IsString(v)||!*v->valuestring)return false;
    const char* p=v->valuestring;const bool negative=*p=='-';if(*p=='-'||*p=='+')++p;
    if(!*p)return false;
    const unsigned limit=static_cast<unsigned>(INT_MAX)+(negative?1u:0u);unsigned value=0;
    for(;*p;++p){if(*p<'0'||*p>'9'||value>(limit-static_cast<unsigned>(*p-'0'))/10)return false;value=value*10+static_cast<unsigned>(*p-'0');}
    out=negative?(value==static_cast<unsigned>(INT_MAX)+1?INT_MIN:-static_cast<int>(value)):static_cast<int>(value);return true;
}
int number(const cJSON* j,const char* key,int fallback=-1) {int value;return integer(obj(j,key),value)?value:fallback;}
bool appId(const char* text,int& out) {
    if(!text||!*text)return false;
    int value=0;
    for(const char* p=text;*p;++p){if(*p<'0'||*p>'9'||value>(INT_MAX-(*p-'0'))/10)return false;value=value*10+(*p-'0');}
    out=value;return value>0;
}
// CloudMatch booleans arrive as JSON booleans or as "true"/"false" strings.
bool flag(const cJSON* v,bool& out) {
    if(cJSON_IsBool(v)){out=cJSON_IsTrue(v);return true;}
    if(!cJSON_IsString(v))return false;
    if(!std::strcmp(v->valuestring,"true")){out=true;return true;}
    if(!std::strcmp(v->valuestring,"false")){out=false;return true;}
    return false;
}
// An ad creative the PS5 player can fetch: HTTPS, printable, no userinfo or fragment.
bool adMediaUrl(const char* url) {
    if(!url||std::strncmp(url,"https://",8)||!url[8]||url[8]=='/'||std::strlen(url)>=sizeof(QueueAd::urls[0]))return false;
    for(const char* p=url;*p;++p)if(static_cast<unsigned char>(*p)<=32||static_cast<unsigned char>(*p)>=127||*p=='@'||*p=='#'||*p=='\\')return false;
    return true;
}
// ASCII case-insensitive comparison of the first n bytes (n=0: whole strings).
bool sameText(const char* a,const char* b,std::size_t n=0) {
    for(std::size_t i=0;!n||i<n;++i) {
        const char x=a[i]>='A'&&a[i]<='Z'?static_cast<char>(a[i]+32):a[i];
        const char y=b[i]>='A'&&b[i]<='Z'?static_cast<char>(b[i]+32):b[i];
        if(x!=y)return false;
        if(!x)return true;
    }
    return true;
}
// ASCII case-insensitive search.
bool hasText(const char* text,const char* word) {
    const std::size_t n=std::strlen(word);
    for(;text&&*text;++text)if(sameText(text,word,n))return true;
    return false;
}
// The URL path's extension (query ignored), at most 7 characters, "" when there is none.
void pathExtension(const char* url,char (&out)[8]) {
    out[0]=0;
    const std::size_t end=std::strcspn(url,"?");
    std::size_t dot=end;
    while(dot>0&&url[dot-1]!='.'&&url[dot-1]!='/')--dot;
    if(!dot||url[dot-1]!='.'||end-dot>=sizeof(out)-1)return;
    out[0]='.';std::memcpy(out+1,url+dot,end-dot);out[end-dot+1]=0;
}
// How likely a creative is to play well here: MP4 first (720p first of all), then files that say
// nothing about their format (the player looks at the bytes), then HLS, then WebM (software VP9
// is the heaviest to decode), then VAST documents (one more request away from the video). Other
// players' formats (Flash, JavaScript VPAID, images) are -1, never tried. Plain HTTP is tried last,
// over HTTPS.
int adMediaScore(const char* url,const char* profile,const char* mime) {
    char extension[8];pathExtension(url,extension);
    const auto says=[&](const char* word){return hasText(profile,word)||hasText(mime,word)||hasText(extension,word);};
    if(says("flash")||says("swf")||says("javascript")||says(".js")||says("image/")||says("vpaid"))return -1;
    if(says("mp4")||says("h264")||says("avc")||says("hevc"))return hasText(profile,"720")?500:400;
    if(says("m3u8")||says("hls")||says("mpegurl"))return 200;
    if(says("webm")||says("vp8")||says("vp9")||says("mkv"))return 150;
    if(says("vast")||says("xml"))return 100;
    return 300;
}
int sessionStatus(const cJSON* session) {
    const auto* status=obj(session,"status");int value;
    if(integer(status,value))return value;
    const char* text=str(session,"status");
    if(!std::strcmp(text,"queued"))return 0;
    if(!std::strcmp(text,"ready")||!std::strcmp(text,"active"))return 2;
    if(!std::strcmp(text,"streaming")||!std::strcmp(text,"playing"))return 3;
    if(!std::strcmp(text,"provisioning")||!std::strcmp(text,"initializing")||!std::strcmp(text,"setup")||!std::strcmp(text,"launching"))return 1;
    if(!std::strcmp(text,"resuming"))return 6;
    if(!std::strcmp(text,"finished"))return 7;
    return -1;
}
bool featureEnabled(const cJSON* feature) {
    if(std::strcmp(str(feature,"key"),"IN_GAME_SETTINGS_PERSISTENCE_ENABLED"))return false;
    if(cJSON_IsTrue(obj(feature,"value")))return true;
    const char* value=str(feature,"value");return (value[0]=='t'||value[0]=='T')&&(value[1]=='r'||value[1]=='R')&&(value[2]=='u'||value[2]=='U')&&(value[3]=='e'||value[3]=='E')&&!value[4];
}
bool hasPersistence(const cJSON* features) {
    if(cJSON_IsObject(features))return featureEnabled(features);
    if(!cJSON_IsArray(features))return false;
    const cJSON* feature;cJSON_ArrayForEach(feature,features)if(featureEnabled(feature))return true;
    return false;
}
bool containsInsensitive(const char* text,const char* needle); // needle upper case
bool truthy(const cJSON* value) {
    if(cJSON_IsBool(value))return cJSON_IsTrue(value);
    if(cJSON_IsNumber(value))return value->valuedouble!=0;
    if(cJSON_IsArray(value))return cJSON_GetArraySize(value)>0;
    const char* text=cJSON_IsString(value)?value->valuestring:"";
    return *text&&!containsInsensitive(text,"FALSE")&&std::strcmp(text,"0")&&!containsInsensitive(text,"DISABLED")&&!containsInsensitive(text,"NONE");
}
// Diagnostics only: does the catalog variant advertise anything HDR (key containing "HDR")?
void catalogHdr(const cJSON* features,Game& game) {
    const cJSON* list=features;
    const auto visit=[&](const cJSON* feature){
        if(game.catalogFeatures<255)++game.catalogFeatures;
        const char* key=str(feature,"key");
        if(game.catalogHdr>=0||!containsInsensitive(key,"HDR"))return;
        game.catalogHdr=truthy(obj(feature,"value"))||truthy(obj(feature,"values"))?1:0;
        std::snprintf(game.catalogHdrKey,sizeof(game.catalogHdrKey),"%s",key);
    };
    if(cJSON_IsObject(list))visit(list);
    else if(cJSON_IsArray(list)){const cJSON* feature;cJSON_ArrayForEach(feature,list)visit(feature);}
}
bool newSubSession(char (&out)[37]) {
    unsigned char bytes[16];if(!randomBytes(bytes,sizeof(bytes)))return false;
    bytes[6]=(bytes[6]&15)|64;bytes[8]=(bytes[8]&63)|128;
    std::snprintf(out,sizeof(out),"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",bytes[0],bytes[1],bytes[2],bytes[3],bytes[4],bytes[5],bytes[6],bytes[7],bytes[8],bytes[9],bytes[10],bytes[11],bytes[12],bytes[13],bytes[14],bytes[15]);
    secureErase(bytes,sizeof(bytes));return true;
}
std::uint64_t monotonicMs() {timespec time{};if(clock_gettime(CLOCK_MONOTONIC,&time))return 0;return static_cast<std::uint64_t>(time.tv_sec)*1000+time.tv_nsec/1000000;}
bool containsInsensitive(const char* text,const char* needle) {
    for(;*text;++text){const char* a=text;const char* b=needle;while(*a&&*b&&((*a>='a'&&*a<='z'?*a-32:*a)==*b)){++a;++b;}if(!*b)return true;}
    return false;
}
bool sessionConflict(const cJSON* root) {
    const auto* status=obj(root,"requestStatus");
    if(number(status,"statusCode")==11||containsInsensitive(str(status,"statusDescription"),"SESSION_LIMIT"))return true;
    for(const auto* code:{obj(status,"unifiedErrorCode"),obj(obj(root,"session"),"errorCode")}) {
        int value;if(integer(code,value)&&value==0x4af1201e)return true;
        if(cJSON_IsString(code)){const char* text=code->valuestring;if(!std::strncmp(text,"0x",2))text+=2;if(std::strlen(text)==8&&containsInsensitive(text,"4AF1201E"))return true;}
    }
    return false;
}
bool controlOrigin(const cJSON* session,char* out,std::size_t capacity) {
    const auto* control=obj(session,"sessionControlInfo");
    if(obj(control,"port")&&number(control,"port")!=443)return false;
    const auto* ip=obj(control,"ip");if(cJSON_IsArray(ip))ip=cJSON_GetArrayItem(ip,0);
    if(!cJSON_IsString(ip)||!*ip->valuestring)return false;
    const char* host=ip->valuestring;char raw[768];
    const int length=std::snprintf(raw,sizeof(raw),std::strstr(host,"://")?"%s":std::strchr(host,':')&&*host!='['?"https://[%s]/":"https://%s/",host);
    if(length<0||static_cast<std::size_t>(length)>=sizeof(raw)||!publicCloudControlUrl(raw)||!cloudControlOrigin(raw,out,capacity))return false;
    const auto size=std::strlen(out);if(!size)return false;
    if(out[size-1]!='/'){if(size+1>=capacity)return false;out[size]='/';out[size+1]=0;}
    return true;
}
const char* acceptedProfile(const cJSON* session,const Session& baseline,bool allowMissing,unsigned capacity,const StreamSettings* envelope,Session& parsed) {
    const auto* request=obj(session,"sessionRequestData");
    const auto* monitor=cJSON_GetArrayItem(obj(request,"clientRequestMonitorSettings"),0);
    const auto* accepted=cJSON_GetArrayItem(obj(session,"monitorSettings"),0);if(!accepted)accepted=monitor;
    const auto* requested=obj(request,"requestedStreamingFeatures");
    const auto* finalized=obj(session,"finalizedStreamingFeatures");
    const auto* normalized=obj(session,"negotiatedStreamProfile");
    for(const auto* value:{finalized,normalized})if(value&&!cJSON_IsNull(value)&&!cJSON_IsObject(value))return "Cloud service returned an invalid accepted profile";
    const auto feature=[&](const char* key){const auto* value=obj(finalized,key);return value?value:obj(requested,key);};
    StreamSettings profile=baseline.settings;
    for(const auto& field:{std::pair{"widthInPixels",&profile.width},std::pair{"heightInPixels",&profile.height},std::pair{"framesPerSecond",&profile.fps}})
        if(obj(accepted,field.first)||!allowMissing)*field.second=number(accepted,field.first);
    int resolutionWidth=-1,resolutionHeight=-1;
    if(const auto* resolution=obj(normalized,"resolution")) {
        if(!cJSON_IsString(resolution))return "Cloud service returned an invalid accepted resolution";
        const char* separator=std::strchr(resolution->valuestring,'x');char width[16];
        if(!separator||separator==resolution->valuestring||static_cast<std::size_t>(separator-resolution->valuestring)>=sizeof(width))return "Cloud service returned an invalid accepted resolution";
        const auto size=static_cast<std::size_t>(separator-resolution->valuestring);std::memcpy(width,resolution->valuestring,size);width[size]=0;
        if(!appId(width,resolutionWidth)||!appId(separator+1,resolutionHeight))return "Cloud service returned an invalid accepted resolution";
        profile.width=resolutionWidth;profile.height=resolutionHeight;
    }
    for(const auto& field:{std::pair{"width",&profile.width},std::pair{"height",&profile.height},std::pair{"fps",&profile.fps}})
        if(const auto* value=obj(normalized,field.first)){if(!integer(value,*field.second))return "Cloud service returned invalid accepted dimensions or frame rate";}
    if(resolutionWidth>0&&(profile.width!=resolutionWidth||profile.height!=resolutionHeight))return "Cloud service returned conflicting accepted dimensions";
    int codec=allowMissing?(baseline.settings.codec()==VideoCodec::hevc?2:1):-1;
    if(const auto* value=feature("codec")){if(!integer(value,codec)||(codec!=1&&codec!=2))return "Cloud service accepted an unsupported codec";}
    if(const auto* value=obj(normalized,"codec")) {
        if(!cJSON_IsString(value))return "Cloud service returned an invalid accepted codec";
        const char* name=value->valuestring;const auto equal=[&](const char* expected){return std::strlen(name)==std::strlen(expected)&&containsInsensitive(name,expected);};
        if(equal("H264")||equal("AVC"))codec=1;else if(equal("H265")||equal("HEVC"))codec=2;else return "Cloud service accepted an unsupported codec";
    }
    int depth=allowMissing?(baseline.settings.tenBit()?10:8):-1,chroma=allowMissing?0:-1;
    if(const auto* value=feature("bitDepth")){int wire;if(!integer(value,wire)||(wire!=0&&wire!=1&&wire!=8&&wire!=10))return "Cloud service returned an invalid accepted bit depth";depth=wire==0?8:wire==1?10:wire;}
    if(const auto* value=feature("chromaFormat")){if(!integer(value,chroma)||chroma!=0)return "Cloud service accepted an unsupported chroma format";}
    if(const auto* value=obj(normalized,"bitDepth")){if(!integer(value,depth)||(depth!=8&&depth!=10))return "Cloud service returned an invalid accepted bit depth";}
    if(const auto* value=obj(normalized,"chromaFormat")){if(!integer(value,chroma)||chroma!=0)return "Cloud service accepted an unsupported chroma format";}
    if(const auto* value=obj(normalized,"colorQuality")) {
        if(!cJSON_IsString(value))return "Cloud service returned an invalid accepted color profile";
        const int color=!std::strcmp(value->valuestring,"8bit_420")?8:!std::strcmp(value->valuestring,"10bit_420")?10:-1;
        if(color<0||(obj(normalized,"bitDepth")&&depth!=color)||(obj(normalized,"chromaFormat")&&chroma!=0))return "Cloud service accepted an unsupported or conflicting color profile";
        depth=color;chroma=0;
    }
    int hdr=allowMissing&&baseline.settings.hdr()?1:0;bool hdrReported=false;
    for(const auto* source:{request,monitor,finalized,session})if(const auto* value=obj(source,"sdrHdrMode")){if(!integer(value,hdr)||(hdr!=0&&hdr!=1))return "Cloud service returned an invalid accepted HDR mode";hdrReported=true;}
    for(const auto* source:{finalized,normalized})if(const auto* value=obj(source,"enableHdr")){if(!cJSON_IsBool(value))return "Cloud service returned an invalid accepted HDR mode";hdr=cJSON_IsTrue(value)?1:0;hdrReported=true;}
    if(!allowMissing&&!hdrReported)return "Existing session is missing its accepted HDR mode";
    // A seat that grants 8 bits without naming a codec (the FREE plan's 1080p60 SDR for a 4K HDR
    // request) takes H.264 SDR: the codec is the client's choice, and this PS5 decodes HEVC only as
    // Main10. Every poll echoes the HDR monitor that was asked for, including those after the first
    // one has already set H.264, so HDR is cleared here for any 8-bit grant, not only an HEVC one.
    if(depth==8&&!obj(finalized,"codec")&&!obj(normalized,"codec")){codec=1;hdr=0;}
    if((codec!=1&&codec!=2)||chroma!=0||(codec==1&&(depth!=8||hdr))||(codec==2&&depth!=10))return "Cloud service accepted an unsupported video profile";
    profile.mode=codec==2?(hdr?VideoMode::hevcMain10HdrHardware:VideoMode::hevcMain10SdrHardware):(baseline.settings.hardware()?VideoMode::h264Hardware:VideoMode::h264Software);
    int value;
    if(feature("maxBitrateKbps")){if(!integer(feature("maxBitrateKbps"),value))return "Cloud service returned an invalid accepted bitrate";profile.bitrate_kbps=value;}
    const auto* policy=obj(normalized,"dynamicStreamingMode");if(!policy)policy=feature("dynamicStreamingMode");
    if(policy){if(!integer(policy,value)||value<0||value>3)return "Cloud service returned an unsupported quality policy";profile.network=value==3?NetworkPolicy::adaptive:NetworkPolicy::fixed;}
    for(const auto* l4s:{feature("enabledL4S"),obj(normalized,"enableL4S")})if(l4s&&(!cJSON_IsBool(l4s)||cJSON_IsTrue(l4s)))return "Existing session requires unsupported L4S transport";
    unsigned channels=allowMissing?baseline.audioChannels:2;
    if(feature("audioChannelCount")){if(!integer(feature("audioChannelCount"),value)||(value!=2&&value!=6&&value!=8))return "Cloud service returned an unsupported audio profile";channels=static_cast<unsigned>(value);}
    else {const cJSON* entry;cJSON_ArrayForEach(entry,obj(request,"metaData"))if(!std::strcmp(str(entry,"key"),"surroundAudioInfo")){if(!integer(obj(entry,"value"),value)||(value!=2&&value!=6&&value!=8))return "Cloud service returned an unsupported audio profile";channels=static_cast<unsigned>(value);}}
    if(channels>capacity)return "Existing session audio exceeds the current output. The session is retained";
    if(channels!=baseline.audioChannels)profile.audio_mode=channels==8?audio::Mode::surround71:channels==6?audio::Mode::surround51:audio::Mode::stereo;
    if(validateSettings(profile)!=SettingsError::none)return "Cloud service accepted unsupported stream settings. The session is retained";
    if(envelope&&(profile.width>envelope->width||profile.height>envelope->height))return "Accepted stream dimensions exceed the allocated envelope";
    parsed.settings=profile;parsed.audioChannels=channels;return nullptr;
}
bool put(char* out,std::size_t cap,const char* in) {if(!in||std::strlen(in)>=cap)return false;std::memcpy(out,in,std::strlen(in)+1);return true;}
template<std::size_t N> bool copy(char (&out)[N],const char* in){return put(out,N,in);}
void wipeJson(cJSON* v) {for(;v;v=v->next){if(v->valuestring)secureErase(v->valuestring,std::strlen(v->valuestring));wipeJson(v->child);}}
struct Json {cJSON* p;explicit Json(const Response& r):p(r.body?cJSON_ParseWithLengthOpts(r.body,r.length+1,nullptr,true):nullptr){}~Json(){wipeJson(p);cJSON_Delete(p);}};
// Digevo advertises a host that does not resolve outside its network (OpenNOW#990). The fallback is
// used only when that host is unreachable, so everyone else keeps its geo-steering.
constexpr const char* digevoIdpId="IsvVBA3Aj8KZ7gwwuRUhB6-tOF2o2F1wncD-XjYv100";
constexpr const char* digevoStaleHost="prod.dig.geforcenow.nvidiagrid.net";
constexpr const char* digevoStaleOrigin="https://prod.dig.geforcenow.nvidiagrid.net/";
constexpr const char* digevoFallbackUrl="https://latam-west.dig.geforcenow.nvidiagrid.net/";
struct RegionList {
    char names[maxRegions][regionNameSize]{},origins[maxRegions][272]{};
    unsigned count=0;
    bool incomplete=false;
};
void parseRegions(const cJSON* root,RegionList& out) noexcept {
    const auto* metadata=obj(root,"metaData");
    if(!cJSON_IsArray(metadata)||(obj(root,"requestStatus")&&number(obj(root,"requestStatus"),"statusCode")!=1)){out.incomplete=true;return;}
    const auto value=[&](const char* key){const cJSON* item;cJSON_ArrayForEach(item,metadata)if(!std::strcmp(str(item,"key"),key))return str(item,"value");return "";};
    const auto add=[&](const char* name){
        if(!*name)return;
        char origin[272];
        if(!validRegionName(name)||!cloudControlOrigin(value(name),origin,sizeof(origin))){out.incomplete=true;return;}
        for(unsigned i=0;i<out.count;++i)if(!std::strcmp(out.names[i],name))return;
        if(out.count==maxRegions){out.incomplete=true;return;}
        copy(out.names[out.count],name);copy(out.origins[out.count++],origin);
    };
    add(value("local-region"));
    const char* names=value("gfn-regions");
    while(*names) {
        const char* end=std::strchr(names,',');if(!end)end=names+std::strlen(names);
        while(names<end&&*names==' ')++names;
        const char* last=end;while(last>names&&last[-1]==' ')--last;
        const auto length=static_cast<std::size_t>(last-names);
        if(length&&length<regionNameSize){char name[regionNameSize];std::memcpy(name,names,length);name[length]=0;add(name);}
        else if(length)out.incomplete=true;
        names=*end?end+1:end;
    }
}
#define OPENNOW_APP_FIELDS "pageInfo{hasNextPage endCursor}items{id title images{GAME_BOX_ART KEY_ART HERO_IMAGE TV_BANNER} variants{id appStore gfn{status features{__typename ... on GfnSubscriptionFeatureValue{key value} ... on GfnSubscriptionFeatureValueList{key values}} library{status}}}}"
const char* searchQuery=R"(query GetSearchFilterResults($vpcId:String!,$locale:String!,$fetchCount:Int!,$cursor:String!,$searchString:String!,$filters:AppFilterFields!){apps(vpcId:$vpcId,language:$locale,orderBy:"itemMetadata.relevance:DESC,sortName:ASC",first:$fetchCount,after:$cursor,searchQuery:$searchString,filters:$filters){)" OPENNOW_APP_FIELDS "}}";
const char* browseQuery=R"(query GetFilterBrowseResults($vpcId:String!,$locale:String!,$fetchCount:Int!,$cursor:String!,$filters:AppFilterFields!){apps(vpcId:$vpcId,language:$locale,orderBy:"itemMetadata.relevance:DESC,sortName:ASC",first:$fetchCount,after:$cursor,filters:$filters){)" OPENNOW_APP_FIELDS "}}";
const char* libraryQuery=R"(query GetFilterBrowseResults($vpcId:String!,$locale:String!,$fetchCount:Int!,$cursor:String!,$filters:AppFilterFields!){apps(vpcId:$vpcId,language:$locale,orderBy:"variants.gfn.library.lastPlayedDate:DESC,computedValues.libraryAddedDate:DESC,sortName:ASC",first:$fetchCount,after:$cursor,filters:$filters){)" OPENNOW_APP_FIELDS "}}";
const char* launchQuery=R"(query OpenNowGame($vpcId:String!,$locale:String!,$ids:[Int]!){apps(vpcId:$vpcId,language:$locale,variantIds:$ids){items{id title images{GAME_BOX_ART KEY_ART HERO_IMAGE TV_BANNER} gfn{playabilityState} variants{id appStore gfn{status library{status playStatus}}}}}})";
#undef OPENNOW_APP_FIELDS
void pickArtwork(char* out,std::size_t capacity,const cJSON* images,std::initializer_list<const char*> keys) {
    out[0]=0;
    for(const char* key:keys)if(artworkUrl(str(images,key))&&put(out,capacity,str(images,key)))return;
}
bool safeId(const char* s) {if(!*s)return false;for(;*s;++s)if(!((*s>='a'&&*s<='z')||(*s>='A'&&*s<='Z')||(*s>='0'&&*s<='9')||*s=='-'||*s=='_'))return false;return true;}
// Rejects placeholders CloudMatch can send (".cloudmatchbeta.nvidiagrid.net", "0.0.0.0", "::") instead of dialing them.
bool usableHost(const char* host) {
    char bare[256];const std::size_t length=std::strlen(host);
    if(*host=='['){if(length<3||host[length-1]!=']'||length-2>=sizeof(bare))return false;std::memcpy(bare,host+1,length-2);bare[length-2]=0;if(!std::strchr(bare,':'))return false;}
    else if(!put(bare,sizeof(bare),host))return false;
    if(!*bare)return false;
    unsigned char address[16]{};
    if(std::strchr(bare,':')){if(inet_pton(AF_INET6,bare,address)!=1)return false;}
    else if(inet_pton(AF_INET,bare,address)!=1)return *bare!='.'&&bare[std::strlen(bare)-1]!='.'&&!std::strstr(bare,"..");
    for(const unsigned char byte:address)if(byte)return true;
    return false;
}
// Accepts wss:// or https:// (rewritten to wss://) with a usable host and an optional numeric port; never userinfo or fragments.
bool secureUrl(char* out,std::size_t capacity,const char* url) {
    const bool https=!std::strncmp(url,"https://",8);
    if(!https&&std::strncmp(url,"wss://",6))return false;
    for(const char* p=url;*p;++p)if(static_cast<unsigned char>(*p)<=32||static_cast<unsigned char>(*p)>=127||*p=='@'||*p=='#'||*p=='\\')return false;
    const char* start=url+(https?8:6);const char* end=start+std::strcspn(start,"/?");
    const char* hostEnd=*start=='['?static_cast<const char*>(std::memchr(start,']',end-start)):start+std::strcspn(start,":/?");
    if(!hostEnd)return false;
    if(*start=='[')++hostEnd;
    char host[256];
    if(hostEnd==start||hostEnd-start>=static_cast<std::ptrdiff_t>(sizeof(host)))return false;
    std::memcpy(host,start,hostEnd-start);host[hostEnd-start]=0;
    if(!usableHost(host))return false;
    if(hostEnd!=end){char* tail=nullptr;const long port=*hostEnd==':'?std::strtol(hostEnd+1,&tail,10):0;if(tail!=end||port<1||port>65535)return false;}
    const int n=std::snprintf(out,capacity,"wss://%s",start);
    if(n<=0||static_cast<std::size_t>(n)>=capacity){out[0]=0;return false;}
    return true;
}
bool connectionAddress(const cJSON* connection,char* host,std::size_t capacity,int& port,const char* fallback="") {
    const auto* ip=obj(connection,"ip");if(cJSON_IsArray(ip))ip=cJSON_GetArrayItem(ip,0);
    if(!put(host,capacity,cJSON_IsString(ip)?ip->valuestring:fallback))return false;
    port=number(connection,"port",0);
    if(const char* scheme=std::strstr(str(connection,"resourcePath"),"://")) {
        const char* start=scheme+3;
        const char* end=start;
        if(*start=='['){end=std::strchr(start,']');if(!end)return false;++end;}
        else while(*end&&*end!=':'&&*end!='/')++end;
        if(end==start||end-start>253)return false;
        for(const char* p=start;p<end;++p)if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='.'||*p=='-'||*p==':'||*p=='['||*p==']'))return false;
        if(!cJSON_IsString(ip)) {
            if(static_cast<std::size_t>(end-start)>=capacity)return false;
            std::memcpy(host,start,end-start);host[end-start]=0;
        }
        if(port<=0&&*end==':') {
            char* tail=nullptr;long parsed=std::strtol(end+1,&tail,10);
            if(tail==end+1||(*tail&&*tail!='/')||parsed<1||parsed>65535)return false;
            port=static_cast<int>(parsed);
        }
    }
    for(const char* p=host;*p;++p)if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='.'||*p=='-'||*p==':'||*p=='['||*p==']'))return false;
    return *host&&usableHost(host)&&port>=0&&port<=65535;
}
bool signalingAddress(char* out,std::size_t capacity,const cJSON* connection,const char* fallback="") {
    const char* path=str(connection,"resourcePath");
    if(!std::strncmp(path,"wss://",6)||!std::strncmp(path,"https://",8))return secureUrl(out,capacity,path);
    char host[256];int port=0;
    if(!connectionAddress(connection,host,sizeof(host),port,fallback))return false;
    const bool bareIpv6=std::strchr(host,':')&&*host!='[';
    int n;
    if(!std::strncmp(path,"rtsps://",8)||!std::strncmp(path,"rtsp://",7))n=std::snprintf(out,capacity,bareIpv6?"wss://[%s]/nvst/":"wss://%s/nvst/",host);
    else {
        if(*path&&(*path!='/'||path[1]=='/'))return false;
        // Protocol 4 entries carry their mapped signaling port; otherwise the port field is the media hint and WSS stays on 443.
        const int signalingPort=number(connection,"appLevelProtocol")==4&&obj(connection,"port")?port:443;
        if(signalingPort<1)return false;
        n=std::snprintf(out,capacity,bareIpv6?"wss://[%s]:%d%s":"wss://%s:%d%s",host,signalingPort,*path?path:"/nvst/");
    }
    if(n<=0||static_cast<std::size_t>(n)>=capacity){out[0]=0;return false;}
    return true;
}

}
bool trustedCloudUrl(const char* url) noexcept {
    if(std::strncmp(url,"https://",8))return false;
    auto* start=url+8;auto* end=start+std::strcspn(start,"/?#");if(*end&&*end!='/')return false;
    for(auto* p=url;*p;++p)if(static_cast<unsigned char>(*p)<=32||*p=='\\'||*p=='@')return false;
    const auto n=static_cast<std::size_t>(end-start);
    for(auto* suffix:{".geforcenow.com",".nvidiagrid.net",".geforce.com"}) {
        auto len=std::strlen(suffix);if(n>len&&!std::strncmp(end-len,suffix,len))return true;
    }
    return false;
}
bool ownedLibraryStatus(const char* status) noexcept {
    return status&&(!std::strcmp(status,"MANUAL")||!std::strcmp(status,"PLATFORM_SYNC")||!std::strcmp(status,"IN_LIBRARY"));
}
bool artworkUrl(const char* url) noexcept {
    static constexpr char prefix[]="https://img.nvidiagrid.net/apps/";
    constexpr std::size_t prefixLength=sizeof(prefix)-1;
    if(!url||std::strncmp(url,prefix,prefixLength))return false;
    const std::size_t length=std::strlen(url);
    if(length<=prefixLength||length>=sizeof(Game::art)||std::strstr(url,".."))return false;
    for(const char* p=url+prefixLength;*p;++p)
        if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='/'||*p=='_'||*p=='-'||*p=='.'))return false;
    return true;
}
namespace {
// A printable token safe in a query string without escaping (user ids, VPC ids).
bool queryToken(const char* text,std::size_t capacity) noexcept {
    if(!text||!*text||std::strlen(text)>=capacity)return false;
    for(const char* p=text;*p;++p)
        if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='-'||*p=='_'||*p=='.'))return false;
    return true;
}
// MES sends storage sizes as text ("100", "12.5"); anything else is unknown.
double gigabytes(const char* text) noexcept {
    if(!text||!*text)return -1;
    char* end=nullptr;const double value=std::strtod(text,&end);
    return end&&!*end&&std::isfinite(value)&&value>=0&&value<1e9?value:-1;
}
}
bool parseSubscription(const Response& r,Subscription& out) noexcept {
    if(r.error||r.status!=200)return false;
    Json j(r);
    if(!cJSON_IsObject(j.p))return false;
    Subscription parsed;parsed.loaded=true;
    const char* tier=str(j.p,"membershipTier");
    copy(parsed.tier,*tier&&std::strlen(tier)<sizeof(parsed.tier)?tier:"FREE");
    for(char* p=parsed.tier;*p;++p)if(static_cast<unsigned char>(*p)<32||*p==127)*p='?';
    parsed.unlimited=!std::strcmp(str(j.p,"subType"),"UNLIMITED");
    bool allowed;if(flag(obj(obj(j.p,"currentSubscriptionState"),"isGamePlayAllowed"),allowed))parsed.playAllowed=allowed;
    int minutes;
    if(integer(obj(j.p,"remainingTimeInMinutes"),minutes)&&minutes>=0)parsed.remainingMinutes=minutes;
    if(integer(obj(j.p,"totalTimeInMinutes"),minutes)&&minutes>=0)parsed.totalMinutes=minutes;
    else {
        // Upstream: allotted + purchased + rolled over when the total is left out.
        int sum=0;bool any=false;
        for(const char* key:{"allottedTimeInMinutes","purchasedTimeInMinutes","rolledOverTimeInMinutes"})
            if(integer(obj(j.p,key),minutes)&&minutes>=0&&minutes<=INT_MAX-sum){sum+=minutes;any=true;}
        if(any)parsed.totalMinutes=sum;
    }
    const char* end=str(j.p,"currentSpanEndDateTime");
    if(std::strlen(end)>=10&&end[4]=='-'&&end[7]=='-') {
        bool digits=true;for(int i:{0,1,2,3,5,6,8,9})digits=digits&&end[i]>='0'&&end[i]<='9';
        if(digits){std::memcpy(parsed.periodEnd,end,10);parsed.periodEnd[10]=0;}
    }
    const cJSON* addon;cJSON_ArrayForEach(addon,obj(j.p,"addons")) {
        if(std::strcmp(str(addon,"type"),"STORAGE")||std::strcmp(str(addon,"subType"),"PERMANENT_STORAGE")||std::strcmp(str(addon,"status"),"OK"))continue;
        parsed.storage=true;
        const cJSON* attribute;cJSON_ArrayForEach(attribute,obj(addon,"attributes")) {
            const char* key=str(attribute,"key");const char* value=str(attribute,"textValue");
            if(!std::strcmp(key,"TOTAL_STORAGE_SIZE_IN_GB"))parsed.storageTotalGb=gigabytes(value);
            else if(!std::strcmp(key,"USED_STORAGE_SIZE_IN_GB"))parsed.storageUsedGb=gigabytes(value);
            else if(!std::strcmp(key,"STORAGE_METRO_REGION_NAME")&&std::strlen(value)<sizeof(parsed.storageRegion)) {
                copy(parsed.storageRegion,value);
                for(char* p=parsed.storageRegion;*p;++p)if(static_cast<unsigned char>(*p)<32||*p==127)*p=' ';
            }
        }
        break;
    }
    auto higherProfile=[](const Subscription::Profile& a,const Subscription::Profile& b){
        const long areaA=long(a.width)*a.height,areaB=long(b.width)*b.height;
        if(areaA!=areaB)return areaA>areaB;
        if(a.fps!=b.fps)return a.fps>b.fps;
        if(a.width!=b.width)return a.width>b.width;
        return a.height>b.height;
    };
    auto dominates=[](const Subscription::Profile& a,const Subscription::Profile& b){
        return a.width>=b.width&&a.height>=b.height&&a.fps>=b.fps&&
               (a.width>b.width||a.height>b.height||a.fps>b.fps);
    };
    const cJSON* entry;cJSON_ArrayForEach(entry,obj(obj(j.p,"features"),"resolutions")) {
        bool entitled=false;
        if(!flag(obj(entry,"isEntitled"),entitled)||!entitled)continue;
        Subscription::Profile p;
        if(!integer(obj(entry,"widthInPixels"),p.width)||!integer(obj(entry,"heightInPixels"),p.height)||!integer(obj(entry,"framesPerSecond"),p.fps))continue;
        if(p.width<=0||p.height<=0||p.fps<=0||p.width>16384||p.height>16384||p.fps>1000)continue;
        bool duplicate=false;
        for(unsigned i=0;i<parsed.profileCount;++i)
            if(parsed.profiles[i]==p){duplicate=true;break;}
        if(duplicate)continue;
        if(parsed.profileCount<Subscription::maxProfiles) {
            parsed.profiles[parsed.profileCount++]=p;
            continue;
        }
        bool pDominated=false;
        for(unsigned i=0;i<parsed.profileCount;++i)
            if(dominates(parsed.profiles[i],p)){pDominated=true;break;}
        unsigned victim=Subscription::maxProfiles;
        for(unsigned i=0;i<parsed.profileCount;++i) {
            bool dominated=dominates(p,parsed.profiles[i]);
            for(unsigned k=0;!dominated&&k<parsed.profileCount;++k)
                if(k!=i&&dominates(parsed.profiles[k],parsed.profiles[i]))dominated=true;
            if(!dominated)continue;
            if(victim==Subscription::maxProfiles||higherProfile(parsed.profiles[victim],parsed.profiles[i]))victim=i;
        }
        if(victim!=Subscription::maxProfiles) {
            if(!pDominated||higherProfile(p,parsed.profiles[victim]))parsed.profiles[victim]=p;
        } else if(!pDominated) {
            unsigned worst=0;
            for(unsigned i=1;i<parsed.profileCount;++i)
                if(higherProfile(parsed.profiles[worst],parsed.profiles[i]))worst=i;
            if(higherProfile(p,parsed.profiles[worst]))parsed.profiles[worst]=p;
        }
    }
    std::sort(parsed.profiles,parsed.profiles+parsed.profileCount,higherProfile);
    out=parsed;return true;
}
bool Cloud::fetchSubscription(const char* jwt,const char* device,const char* userId,Subscription& out) noexcept {
    if(!jwt||!*jwt||!queryToken(userId,256))return false;
    // GFN-PC is an NVIDIA Global VPC: a partner's unknown VPC is left out instead.
    const char* vpc=queryToken(vpc_,sizeof(vpc_))?vpc_:isDefaultProvider(providerId())?"GFN-PC":"";
    char url[512];
    std::snprintf(url,sizeof(url),"https://mes.geforcenow.com/v4/subscriptions?serviceName=gfn_pc&languageCode=en_US%s%s&userId=%s",*vpc?"&vpcId=":"",vpc,userId);
    return parseSubscription(request_(context_,"GET",url,nullptr,jwt,device),out);
}
bool parseCatalog(const Response& r,CloudView& out,char* cursor,std::size_t capacity,bool ownedOnly) noexcept {
    Json j(r);const auto* apps=obj(obj(j.p,"data"),"apps");const auto* items=obj(apps,"items");const auto* page=obj(apps,"pageInfo");
    if(r.status!=200||!cJSON_IsArray(items)||cJSON_GetArraySize(items)>60||!cJSON_IsBool(obj(page,"hasNextPage"))||cJSON_GetArraySize(obj(j.p,"errors")))return false;
    CloudView parsed;parsed.state=CloudState::catalog;parsed.hasNext=cJSON_IsTrue(obj(page,"hasNextPage"));
    if(parsed.hasNext&&(!*str(page,"endCursor")||!std::strcmp(cursor,str(page,"endCursor"))))return false;
    if(!put(cursor,capacity,str(page,"endCursor")))return false;
    const cJSON* app; cJSON_ArrayForEach(app,items) {
        char art[sizeof(Game::art)],hero[sizeof(Game::hero)];
        pickArtwork(art,sizeof(art),obj(app,"images"),{"GAME_BOX_ART","KEY_ART","HERO_IMAGE","TV_BANNER"});
        pickArtwork(hero,sizeof(hero),obj(app,"images"),{"HERO_IMAGE","TV_BANNER","KEY_ART"});
        const cJSON* variant;cJSON_ArrayForEach(variant,obj(app,"variants")) {
            if(parsed.count==60)break;
            const bool owned=ownedLibraryStatus(str(obj(obj(variant,"gfn"),"library"),"status"));
            if(ownedOnly&&!owned)continue;
            auto& game=parsed.games[parsed.count];
            if(!safeId(str(variant,"id"))||!copy(game.id,str(variant,"id"))||!copy(game.title,str(app,"title"))||!copy(game.store,str(variant,"appStore")))return false;
            if(!*game.title||!*game.store){game=Game{};continue;}
            copy(game.art,art);copy(game.hero,hero);game.owned=owned;game.supportsPersistence=hasPersistence(obj(obj(variant,"gfn"),"features"));catalogHdr(obj(obj(variant,"gfn"),"features"),game);
            ++parsed.count;
        }
    }
    copy(parsed.message,parsed.count?"Choose a game and store":ownedOnly?"No games in your library":"No games found in this catalog page");out=parsed;return true;
}
void Cloud::fail(const char* text) noexcept {view_.state=CloudState::failed;std::snprintf(view_.message,sizeof(view_.message),"%s",text);}
void Cloud::failLaunch(const char* text) noexcept {fail(text);view_.launchError=true;view_.stopFailed=false;view_.notEntitled=false;}
void Cloud::clearSession() noexcept {
    secureErase(&session_,sizeof(session_));session_={};allocationSettings_={};controlBase_[0]=0;
    nextPoll_=resumeDeadline_=0;pollFailures_=resumePolls_=unusableReadyPolls_=0;audioCapacity_=2;resumePending_=false;
    view_.queuePosition=view_.setupStep=-1;
    ad_={};view_.adsRequired=view_.queuePaused=false;
}
void Cloud::reset() noexcept {
    clearSession();remote_={};remoteCount_=0;conflictUntil_=currentNow_=0;recoveryBlocked_=false;
    secureErase(remoteIds_,sizeof(remoteIds_));
    const unsigned revision=view_.revision,libraryRevision=library_.revision;
    view_={};library_={};view_.revision=revision;library_.revision=libraryRevision;
    base_[0]=allocationBase_[0]=vpc_[0]=search_[0]=0;
    network_.endpoint[0]=network_.server[0]=network_.error[0]=0;
    for(auto& cursor:browseCursors_)cursor[0]=0;
    for(auto& cursor:libraryCursors_)cursor[0]=0;
    const unsigned syncRevision=librarySyncView_.revision;
    librarySyncView_={};librarySyncView_.revision=syncRevision+1;
    for(auto& s:syncStores_)s={};
    syncStoreCount_=syncPosted_=0;
    syncStarted_=syncNextPoll_=syncCooldownUntil_=syncBannerUntil_=0;
}
void Cloud::setProvider(const char* idpId) noexcept {
    const char* target=validProviderId(idpId)?idpId:defaultProviderId;
    if(!std::strcmp(providerId(),target))return;
    copy(providerId_,target);
    base_[0]=allocationBase_[0]=vpc_[0]=0;
    network_.count=0;network_.preferred[0]=0;
    network_.endpoint[0]=network_.server[0]=network_.error[0]=0;
    for(unsigned i=0;i<maxRegions;++i){network_.latencyMs[i]=0;regionOrigins_[i][0]=0;}
}
bool parseProviders(const Response& r,ProviderView& out) noexcept {
    if(r.error||r.status!=200)return false;
    Json j(r);
    const cJSON* endpoints=obj(obj(j.p,"gfnServiceInfo"),"gfnServiceEndpoints");
    if(!cJSON_IsArray(endpoints))return false;
    ProviderView parsed=defaultProviderView();
    bool sawTrusted=false;
    const cJSON* entry;
    cJSON_ArrayForEach(entry,endpoints) {
        const char* id=str(entry,"idpId");
        const char* url=str(entry,"streamingServiceUrl");
        if(!validProviderId(id)||!trustedCloudUrl(url))continue;
        sawTrusted=true;
        bool duplicate=false;
        for(unsigned i=0;i<parsed.count;++i)if(!std::strcmp(parsed.items[i].idpId,id)){duplicate=true;break;}
        if(duplicate||parsed.count>=maxProviders)continue;
        ProviderEntry item;
        copy(item.idpId,id);
        const char* rawCode=str(entry,"loginProviderCode");
        if(!*rawCode)rawCode=str(entry,"loginProvider");
        sanitizeProviderText(item.code,sizeof(item.code),rawCode);
        const char* rawName=str(entry,"loginProviderDisplayName");
        if(!*rawName)rawName=str(entry,"loginProvider");
        if(!*rawName)rawName=rawCode;
        sanitizeProviderText(item.name,sizeof(item.name),rawName);
        if(!*item.name)copy(item.name,isDefaultProvider(id)?defaultProviderName:"Alliance partner");
        int priority=0;
        if(integer(obj(entry,"loginProviderPriority"),priority))item.priority=priority;
        parsed.items[parsed.count++]=item;
    }
    if(!sawTrusted)return false;
    std::sort(parsed.items,parsed.items+parsed.count,[](const ProviderEntry& a,const ProviderEntry& b){
        const bool aDef=isDefaultProvider(a.idpId),bDef=isDefaultProvider(b.idpId);
        if(aDef!=bDef)return aDef;
        if(a.priority!=b.priority)return a.priority<b.priority;
        return std::strcmp(a.name,b.name)<0;
    });
    parsed.selected=0;
    parsed.loaded=true;
    out=parsed;
    return true;
}
bool Cloud::fetchProviders(ProviderView& out) noexcept {
    char previousId[providerIdSize]{};
    if(out.count>0&&out.selected<out.count&&validProviderId(out.items[out.selected].idpId))
        copy(previousId,out.items[out.selected].idpId);
    auto r=request_(context_,"GET",providerDiscoveryUrl,nullptr,nullptr,nullptr);
    ProviderView parsed;
    if(r.error||!parseProviders(r,parsed)) {
        if(!out.count)out=defaultProviderView();
        out.loading=false;
        copy(out.error,r.error&&*r.error?r.error:"Unable to load alliance partners");
        return false;
    }
    if(*previousId) {
        for(unsigned i=0;i<parsed.count;++i)
            if(!std::strcmp(parsed.items[i].idpId,previousId)){parsed.selected=i;break;}
    }
    out=parsed;
    out.loading=false;
    out.error[0]=0;
    return true;
}
bool parseGameLanguages(const Response& r,GameLanguageView& out) noexcept {
    if(r.error||r.status!=200)return false;
    Json j(r);
    if(!j.p)return false;
    if(const auto* errors=obj(j.p,"errors");cJSON_IsArray(errors)&&cJSON_GetArraySize(errors)>0)return false;
    const cJSON* items=obj(obj(j.p,"data"),"overallGfnSupportedLanguages");
    if(!cJSON_IsArray(items))return false;
    const int size=cJSON_GetArraySize(items);
    if(size<=0||size>static_cast<int>(maxGameLanguages))return false;
    GameLanguageView parsed;
    const cJSON* entry;
    cJSON_ArrayForEach(entry,items) {
        const cJSON* value=obj(entry,"language");
        if(!cJSON_IsString(value)||!validGameLanguage(value->valuestring))return false;
        bool duplicate=false;
        for(unsigned i=0;i<parsed.count;++i)if(!std::strcmp(parsed.items[i],value->valuestring)){duplicate=true;break;}
        if(duplicate)continue;
        if(parsed.count>=maxGameLanguages)return false;
        copy(parsed.items[parsed.count++],value->valuestring);
    }
    if(!parsed.count)return false;
    parsed.loaded=true;
    parsed.loading=false;
    out=parsed;
    return true;
}
bool Cloud::fetchGameLanguages(GameLanguageView& out) noexcept {
    static constexpr const char* query="{\"query\":\"{ overallGfnSupportedLanguages { language } }\"}";
    auto r=request_(context_,"POST",publicGraphqlUrl,query,nullptr,nullptr);
    GameLanguageView parsed;
    if(r.error||!parseGameLanguages(r,parsed)) {
        out.loading=false;
        copy(out.error,r.error&&*r.error?r.error:"Unable to load supported languages");
        return false;
    }
    out=parsed;
    return true;
}
bool Cloud::selectRegion(const char* name) noexcept {
    if(!validRegionName(name)||*session_.id||view_.state==CloudState::starting||view_.state==CloudState::queued||view_.state==CloudState::ready)return false;
    if(std::strcmp(name,network_.preferred)) {
        copy(network_.preferred,name);allocationBase_[0]=network_.endpoint[0]=network_.error[0]=0;
    }
    return true;
}
bool Cloud::refreshRegions(const char* jwt,const char* device) noexcept {
    if(*session_.id||view_.state==CloudState::starting||view_.state==CloudState::queued||view_.state==CloudState::ready)return false;
    allocationBase_[0]=0;
    // Settings refresh reports errors only in network_, preserving catalog and
    // launch errors, selection, pagination and messages.
    CloudView status;
    if(!connect(jwt,device,status,true))return false;
    return allocationEndpoint(jwt,device,status);
}
unsigned Cloud::measureRegions(const char* jwt,const char* device) noexcept {
    if(*session_.id||view_.state==CloudState::starting||view_.state==CloudState::queued||view_.state==CloudState::ready)return 0;
    const std::uint64_t began=monotonicMs();
    unsigned measured=0;
    for(unsigned i=0;i<network_.count&&i<maxRegions;++i) {
        network_.latencyMs[i]=0;
        if(!began||monotonicMs()-began>12000)continue;
        if(trust_&&!trust_(context_,regionOrigins_[i]))continue;
        char url[768];std::snprintf(url,sizeof(url),"%sv2/serverInfo",regionOrigins_[i]);
        // The request time excludes connection setup, like the desktop client's reused-connection HTTPS ping (OpenNOW#1287).
        const auto r=request_(context_,"GET",url,nullptr,jwt,device);
        if(r.error||r.status<200||r.status>=300||!r.roundTripMs)continue;
        network_.latencyMs[i]=r.roundTripMs;++measured;
    }
    return measured;
}
bool Cloud::connect(const char* jwt,const char* device,CloudView& target,bool refresh) noexcept {
    const auto failTarget=[&](const char* text){network_.endpoint[0]=0;copy(network_.error,text);target.state=CloudState::failed;std::snprintf(target.message,sizeof(target.message),"%s",text);return false;};
    if(*base_&&!refresh)return true;
    // Publish discovery atomically: an unsuccessful settings refresh must not
    // discard the last usable catalog route or its VPC and region metadata.
    char discoveredBase[sizeof(base_)]{},discoveredVpc[sizeof(vpc_)]{};
    RegionList regions;
    auto r=request_(context_,"GET",providerDiscoveryUrl,nullptr,nullptr,nullptr);
    if(r.error)return failTarget(r.error);
    {
        Json j(r);
        const cJSON* entry;cJSON_ArrayForEach(entry,obj(obj(j.p,"gfnServiceInfo"),"gfnServiceEndpoints")) {
            if(!std::strcmp(str(entry,"idpId"),providerId())) {
                const char* url=str(entry,"streamingServiceUrl");
                if(trustedCloudUrl(url)&&copy(discoveredBase,url))break;
            }
        }
    }
    if(!*discoveredBase)return failTarget(isDefaultProvider(providerId())?"NVIDIA streaming endpoint unavailable":"Partner streaming endpoint unavailable");
    auto n=std::strlen(discoveredBase);if(discoveredBase[n-1]!='/'&&n+1<sizeof(discoveredBase)){discoveredBase[n]='/';discoveredBase[n+1]=0;}
    const auto serverInfo=[&]{
        char url[768];std::snprintf(url,sizeof(url),"%sv2/serverInfo",discoveredBase);
        return request_(context_,"GET",url,nullptr,jwt,device);
    };
    const bool digevo=!std::strcmp(providerId(),digevoIdpId)&&sameCloudControlOrigin(discoveredBase,digevoStaleOrigin);
    const bool resolved=!digevo||!resolve_||resolve_(context_,digevoStaleHost);
    if(resolved)r=serverInfo();
    if(digevo&&(!resolved||r.error)){copy(discoveredBase,digevoFallbackUrl);r=serverInfo();}
    if(r.error)return failTarget(r.error);
    if(r.status!=200)return failTarget("Unable to read NVIDIA server information");
    {
        Json info(r);
        if(!cJSON_IsObject(info.p)||(obj(info.p,"requestStatus")&&number(obj(info.p,"requestStatus"),"statusCode")!=1))return failTarget("Invalid NVIDIA server information");
        copy(discoveredVpc,str(obj(info.p,"requestStatus"),"serverId"));
        if(!*discoveredVpc&&isDefaultProvider(providerId()))copy(discoveredVpc,"GFN-PC");
        parseRegions(info.p,regions);
    }
    copy(base_,discoveredBase);copy(vpc_,discoveredVpc);
    // Selecting a region rediscovers the list: keep a measurement while its region keeps the same name and origin.
    unsigned latency[maxRegions]{};
    for(unsigned i=0;i<regions.count;++i)for(unsigned j=0;j<network_.count&&j<maxRegions;++j)
        if(!std::strcmp(regions.names[i],network_.names[j])&&!std::strcmp(regions.origins[i],regionOrigins_[j])){latency[i]=network_.latencyMs[j];break;}
    network_.count=regions.count;network_.error[0]=0;
    for(unsigned i=0;i<regions.count;++i){copy(network_.names[i],regions.names[i]);copy(regionOrigins_[i],regions.origins[i]);}
    for(unsigned i=0;i<maxRegions;++i)network_.latencyMs[i]=latency[i];
    if(!*network_.preferred)cloudControlOrigin(base_,network_.endpoint,sizeof(network_.endpoint));
    return true;
}
bool Cloud::allocationEndpoint(const char* jwt,const char* device,CloudView& target) noexcept {
    if(*allocationBase_)return true;
    if(!connect(jwt,device,target))return false;
    const auto failed=[&](const char* text){network_.endpoint[0]=0;copy(network_.error,text);target.state=CloudState::failed;copy(target.message,text);return false;};
    const char* selected=base_;
    if(*network_.preferred) {
        selected=nullptr;
        for(unsigned i=0;i<network_.count;++i)if(!std::strcmp(network_.names[i],network_.preferred)){selected=regionOrigins_[i];break;}
        if(!selected)return failed("Selected region is unavailable. Choose another region or Automatic in Settings > Network");
        if(trust_&&!trust_(context_,selected))return failed("Could not trust the selected region endpoint");
        if(std::strcmp(base_,selected)) {
            char url[768];std::snprintf(url,sizeof(url),"%sv2/serverInfo",selected);
            const auto r=request_(context_,"GET",url,nullptr,jwt,device);
            if(r.error||r.status!=200)return failed("Selected region could not be reached. Retry or choose Automatic in Settings > Network");
            Json info(r);if(!cJSON_IsObject(info.p)||(obj(info.p,"requestStatus")&&number(obj(info.p,"requestStatus"),"statusCode")!=1))return failed("Selected region returned invalid server information");
        }
    }
    copy(allocationBase_,selected);network_.error[0]=0;
    cloudControlOrigin(allocationBase_,network_.endpoint,sizeof(network_.endpoint));
    return true;
}
void Cloud::load(const char* jwt,const char* device,const char* search,bool next) noexcept {
    if(*session_.id){fail("Stop the active session before browsing");return;}
    if(next){if(view_.hasNext)loadPage(CatalogSource::browse,view_.page+1,jwt,device);return;}
    if(!copy(search_,search)){fail("Search text too long");return;}
    for(unsigned i=1;i<catalogMaxPages;++i)browseCursors_[i][0]=0;
    const Game current=view_.current;
    const unsigned revision=view_.revision;
    view_={};view_.current=current;view_.revision=revision;
    loadPage(CatalogSource::browse,0,jwt,device);
}
void Cloud::loadPage(CatalogSource source,unsigned page,const char* jwt,const char* device,int direction) noexcept {
    const bool library=source==CatalogSource::library;
    CloudView& target=library?library_:view_;
    for(unsigned step=0;fetchPage(source,page,jwt,device)&&library&&!target.count&&step<emptyPageSkips;++step) {
        if(direction<0&&page==0)direction=1;
        if(direction>0&&!target.hasNext)return;
        page=direction>0?page+1:page-1;
    }
}
bool Cloud::fetchPage(CatalogSource source,unsigned page,const char* jwt,const char* device) noexcept {
    const bool library=source==CatalogSource::library;
    CloudView& target=library?library_:view_;
    auto& cursors=library?libraryCursors_:browseCursors_;
    const auto failTarget=[&](const char* text){target.state=CloudState::failed;std::snprintf(target.message,sizeof(target.message),"%s",text);return false;};
    if(*session_.id){if(!library)fail("Stop the active session before browsing");return false;}
    if(page>=catalogMaxPages||(page>0&&!*cursors[page]))return failTarget("That catalog page is no longer available");
    target.state=CloudState::loading;
    if(!connect(jwt,device,target))return false;
    auto* root=cJSON_CreateObject();auto* vars=cJSON_AddObjectToObject(root,"variables");
    // NVIDIA rejects searchQuery when it is empty; browsing uses its own operation.
    cJSON_AddStringToObject(root,"query",library?libraryQuery:*search_?searchQuery:browseQuery);
    cJSON_AddStringToObject(vars,"vpcId",vpc_);cJSON_AddStringToObject(vars,"locale","en_US");
    cJSON_AddNumberToObject(vars,"fetchCount",catalogPageSize);cJSON_AddStringToObject(vars,"cursor",cursors[page]);
    if(!library&&*search_)cJSON_AddStringToObject(vars,"searchString",search_);
    auto* filters=cJSON_AddObjectToObject(vars,"filters");
    if(library)cJSON_AddStringToObject(cJSON_AddObjectToObject(cJSON_AddObjectToObject(cJSON_AddObjectToObject(cJSON_AddObjectToObject(filters,"variants"),"gfn"),"library"),"status"),"notEquals","NOT_OWNED");
    char* body=cJSON_PrintUnformatted(root);cJSON_Delete(root);if(!body)return failTarget("Out of memory");
    auto r=request_(context_,"POST","https://games.geforce.com/graphql",body,jwt,device);cJSON_free(body);
    if(r.error)return failTarget(r.error);
    char next[sizeof(cursors[0])];std::memcpy(next,cursors[page],sizeof(next));
    const unsigned revision=target.revision;
    const Game current=target.current;
    const int queuePosition=target.queuePosition,setupStep=target.setupStep;
    if(!parseCatalog(r,target,next,sizeof(next),library)) {
        char msg[128];std::snprintf(msg,sizeof(msg),"%s request failed (HTTP %ld)",library?"Library":"Catalog",r.status);
        return failTarget(msg);
    }
    target.revision=revision+1;target.page=page;target.current=current;
    target.queuePosition=queuePosition;target.setupStep=setupStep;
    for(unsigned i=page+1;i<catalogMaxPages;++i)cursors[i][0]=0;
    if(target.hasNext&&page+1<catalogMaxPages)std::memcpy(cursors[page+1],next,sizeof(next));
    else target.hasNext=false;
    return true;
}
void Cloud::select(int delta) noexcept {if(view_.state!=CloudState::catalog||!view_.count)return;view_.selected=(view_.selected+view_.count+delta)%view_.count;}
void Cloud::focus(unsigned index) noexcept {if(view_.state==CloudState::catalog&&index<view_.count)view_.selected=index;}
void Cloud::launch(const char* jwt,const char* device,std::uint64_t now,const StreamSettings& settings,unsigned audioChannels) noexcept {
    if(view_.state!=CloudState::catalog||view_.selected>=view_.count||*session_.id)return;
    start(view_.games[view_.selected],jwt,device,now,settings,audioChannels);
}
void Cloud::launchEntry(CatalogSource source,unsigned index,const char* jwt,const char* device,std::uint64_t now,const StreamSettings& settings,unsigned audioChannels) noexcept {
    const CloudView& entries=source==CatalogSource::library?library_:view_;
    if(entries.state!=CloudState::catalog||index>=entries.count)return;
    if(source==CatalogSource::browse)view_.selected=index;
    const Game game=entries.games[index];
    start(game,jwt,device,now,settings,audioChannels);
}
void Cloud::launchId(const char* appId,const char* store,const char* jwt,const char* device,std::uint64_t now,const StreamSettings& settings,unsigned audioChannels) noexcept {
    if(*session_.id||view_.state==CloudState::starting||view_.state==CloudState::queued||view_.state==CloudState::ready)return;
    cancelLibrarySync();
    view_.current={};view_.launchError=false;
    unsigned numericId=0;
    if(!appId||!*appId||std::strlen(appId)>=sizeof(Game::id)||!store||std::strlen(store)>=sizeof(Game::store)){failLaunch("Invalid forwarded game identity");return;}
    for(const char* p=appId;*p;++p) {
        if(*p<'0'||*p>'9'||numericId>(2147483647U-static_cast<unsigned>(*p-'0'))/10){failLaunch("Forwarded game ID is not a positive GraphQL Int");return;}
        numericId=numericId*10+static_cast<unsigned>(*p-'0');
    }
    if(!numericId){failLaunch("Forwarded game ID is not a positive GraphQL Int");return;}
    if(!connect(jwt,device,view_)){view_.launchError=true;return;}
    auto* root=cJSON_CreateObject();auto* vars=cJSON_AddObjectToObject(root,"variables");
    cJSON_AddStringToObject(root,"query",launchQuery);
    cJSON_AddStringToObject(vars,"vpcId",vpc_);cJSON_AddStringToObject(vars,"locale","en_US");
    cJSON_AddItemToArray(cJSON_AddArrayToObject(vars,"ids"),cJSON_CreateNumber(numericId));
    char* body=cJSON_PrintUnformatted(root);cJSON_Delete(root);
    if(!body){failLaunch("Out of memory");return;}
    const auto r=request_(context_,"POST","https://games.geforce.com/graphql",body,jwt,device);cJSON_free(body);
    if(r.error){failLaunch(r.error);return;}
    Game game;
    {
        Json result(r);const auto* items=obj(obj(obj(result.p,"data"),"apps"),"items");
        if(r.status!=200||cJSON_GetArraySize(obj(result.p,"errors"))||!cJSON_IsArray(items)||cJSON_GetArraySize(items)>60){failLaunch("Unable to look up forwarded game");return;}
        const cJSON* app;cJSON_ArrayForEach(app,items) {
            const auto* variants=obj(app,"variants");
            if(!cJSON_IsArray(variants)||cJSON_GetArraySize(variants)>128){failLaunch("Invalid forwarded game catalog response");return;}
            const cJSON* variant;cJSON_ArrayForEach(variant,variants) {
                if(std::strcmp(str(variant,"id"),appId))continue;
                if(*game.id){failLaunch("Forwarded game identity is ambiguous");return;}
                if(!copy(game.id,str(variant,"id"))||!copy(game.title,str(app,"title"))||!*game.title||
                   !copy(game.store,str(variant,"appStore"))||!*game.store){failLaunch("Invalid forwarded game catalog response");return;}
                view_.current=game;
                if(*store&&std::strcmp(game.store,store)){failLaunch("Forwarded game store no longer matches the catalog");return;}
                const auto* gfn=obj(variant,"gfn");const auto* library=obj(gfn,"library");
                game.owned=ownedLibraryStatus(str(library,"status"));
                if(!game.owned){failLaunch("This game is not in your NVIDIA library for this store");return;}
                if(std::strcmp(str(obj(app,"gfn"),"playabilityState"),"PLAYABLE")||std::strcmp(str(gfn,"status"),"AVAILABLE")||!std::strcmp(str(library,"playStatus"),"NOT_PLAYABLE")){
                    failLaunch("This store version is not currently playable on GeForce NOW");return;
                }
                pickArtwork(game.art,sizeof(game.art),obj(app,"images"),{"GAME_BOX_ART","KEY_ART","HERO_IMAGE","TV_BANNER"});
                pickArtwork(game.hero,sizeof(game.hero),obj(app,"images"),{"HERO_IMAGE","TV_BANNER","KEY_ART"});
            }
        }
    }
    if(!*game.id){failLaunch("Forwarded game was not found in the NVIDIA catalog");return;}
    start(game,jwt,device,now,settings,audioChannels);
}
void Cloud::dismissLaunchError() noexcept {
    if(*session_.id||!view_.launchError)return;
    view_.launchError=view_.notEntitled=false;view_.state=view_.count?CloudState::catalog:CloudState::idle;copy(view_.message,"Choose a game and store");
}
void Cloud::start(const Game& game,const char* jwt,const char* device,std::uint64_t now,const StreamSettings& requested,unsigned audioChannels) noexcept {
    if(*session_.id||view_.state==CloudState::starting||view_.state==CloudState::queued||view_.state==CloudState::ready)return;
    if(recoveryBlocked_){failLaunch("Check the existing cloud session before launching again");return;}
    cancelLibrarySync();
    view_.current=game;view_.launchError=view_.notEntitled=false;
    int launchId;if(!appId(game.id,launchId)){failLaunch("Catalog variant has no positive bounded launch ID");return;}
    const StreamSettings settings=requested;
    if(validateSettings(settings)!=SettingsError::none){failLaunch("Invalid stream settings");return;}
    if((audioChannels!=2&&audioChannels!=6&&audioChannels!=8)||audio::requestedChannels(settings.audio_mode,audioChannels)!=audioChannels){failLaunch("Invalid audio channel request");return;}
    if(!allocationEndpoint(jwt,device,view_)){view_.launchError=true;return;}
    session_.settings=settings;
    allocationSettings_=settings;
    session_.audioChannels=audioChannels;
    audioCapacity_=audioChannels;
    char subSession[37];if(!newSubSession(subSession)){failLaunch("Could not create cloud session identity");return;}
    currentNow_=now;view_.sessionConflict=false;remote_={};remoteCount_=0;conflictUntil_=0;unusableReadyPolls_=0;
    network_.server[0]=0;
    copy(controlBase_,allocationBase_);
    char netId[128]{},netUrl[768],netBody[256];
    std::snprintf(netUrl,sizeof(netUrl),"%sv2/nettestsession",allocationBase_);
    std::snprintf(netBody,sizeof(netBody),
        R"({"netTestRequestData":{"clientPlatformName":"browser","netTestProfile":{"widthInPixels":%d,"heightInPixels":%d,"framesPerSecond":%d}}})",
        settings.width,settings.height,settings.fps);
    const auto net=request_(context_,"POST",netUrl,
        netBody,jwt,device);
    // Upstream permits an unavailable network test; never reuse its response buffer.
    {Json result(net);if(!net.error&&net.status>=200&&net.status<300&&num(obj(result.p,"requestStatus"),"statusCode")==1){
        const char* id=str(obj(result.p,"netTestSession"),"sessionId");if(safeId(id))copy(netId,id);
    }}
    auto* root=cJSON_CreateObject();auto* req=cJSON_AddObjectToObject(root,"sessionRequestData");
    cJSON_AddNumberToObject(req,"userAge",25);
    cJSON_AddNumberToObject(req,"appId",launchId);cJSON_AddStringToObject(req,"internalTitle",game.title);
    for(auto* key:{"parentSessionId","clientDisplayHdrCapabilities","partnerCustomData"})cJSON_AddNullToObject(req,key);
    if(*netId)cJSON_AddStringToObject(req,"networkTestSessionId",netId);else cJSON_AddNullToObject(req,"networkTestSessionId");
    cJSON_AddStringToObject(req,"clientIdentification","GFN-PC");cJSON_AddStringToObject(req,"deviceHashId",device);cJSON_AddStringToObject(req,"clientVersion","30.0");cJSON_AddStringToObject(req,"clientPlatformName","browser");cJSON_AddStringToObject(req,"sdkVersion","1.0");
    cJSON_AddItemToArray(cJSON_AddArrayToObject(req,"availableSupportedControllers"),cJSON_CreateNumber(2));
    cJSON_AddNumberToObject(req,"preferredController",2);cJSON_AddBoolToObject(req,"useOps",true);
    cJSON_AddBoolToObject(req,"accountLinked",game.owned);cJSON_AddBoolToObject(req,"secureRTSPSupported",false);
    cJSON_AddBoolToObject(req,"enablePersistingInGameSettings",settings.persist_game_settings&&game.supportsPersistence);
    cJSON_AddNumberToObject(req,"streamerVersion",1);cJSON_AddNumberToObject(req,"audioMode",2);cJSON_AddNumberToObject(req,"sdrHdrMode",settings.hdr()?1:0);cJSON_AddNumberToObject(req,"surroundAudioInfo",0);cJSON_AddNumberToObject(req,"remoteControllersBitmap",1);cJSON_AddNumberToObject(req,"enhancedStreamMode",1);cJSON_AddNumberToObject(req,"appLaunchMode",2);cJSON_AddNumberToObject(req,"clientTimezoneOffset",0);
    auto* features=cJSON_AddObjectToObject(req,"requestedStreamingFeatures");
    for(auto* key:{"reflex","cloudGsync","enabledL4S","trueHdr","fallbackToLogicalResolution","vsync"})cJSON_AddBoolToObject(features,key,false);
    for(auto* key:{"mouseMovementFlags","supportedHidDevices","profile","chromaFormat","prefilterMode","prefilterSharpness","prefilterNoiseReduction","hudStreamingMode","hdrColorSpace"})cJSON_AddNumberToObject(features,key,0);
    cJSON_AddNumberToObject(features,"bitDepth",settings.tenBit()?1:0);cJSON_AddNullToObject(features,"hidDevices");cJSON_AddNumberToObject(features,"sdrColorSpace",2);cJSON_AddNumberToObject(features,"maxBitrateKbps",settings.bitrate_kbps);cJSON_AddNumberToObject(features,"codec",settings.codec()==VideoCodec::hevc?2:1);if(settings.network==NetworkPolicy::adaptive)cJSON_AddNumberToObject(features,"dynamicStreamingMode",3);cJSON_AddNumberToObject(features,"audioChannelCount",audioChannels);
    auto* dlss=cJSON_AddObjectToObject(features,"dlssOverrides");for(const char* key:{"srMode","srModel","rrModel","fgMode","fgModel"})cJSON_AddNumberToObject(dlss,key,0);cJSON_AddNumberToObject(dlss,"srScale",100);
    const bool surround=audioChannels>2;
    if(surround)cJSON_AddNumberToObject(req,"requestedAudioFormat",audioChannels==8?3:2);
    auto* meta=cJSON_AddArrayToObject(req,"metaData");
    const auto audioCount=std::to_string(audioChannels);
    const char* keys[]={"SubSessionId","wssignaling","GSStreamerType","surroundAudioInfo"};const char* values[]={subSession,"1","WebRTC",audioCount.c_str()};
    for(int i=0;i<4;++i){auto* m=cJSON_CreateObject();cJSON_AddStringToObject(m,"key",keys[i]);cJSON_AddStringToObject(m,"value",values[i]);cJSON_AddItemToArray(meta,m);}
    auto* monitors=cJSON_AddArrayToObject(req,"clientRequestMonitorSettings");auto* monitor=cJSON_CreateObject();cJSON_AddItemToArray(monitors,monitor);
    for(auto* key:{"monitorId","positionX","positionY"})cJSON_AddNumberToObject(monitor,key,0);
    cJSON_AddNumberToObject(monitor,"widthInPixels",settings.width);cJSON_AddNumberToObject(monitor,"heightInPixels",settings.height);cJSON_AddNumberToObject(monitor,"framesPerSecond",settings.fps);cJSON_AddNumberToObject(monitor,"dpi",96);cJSON_AddNumberToObject(monitor,"sdrHdrMode",settings.hdr()?1:0);if(settings.hdr()){auto* display=cJSON_AddObjectToObject(monitor,"displayData");
     // Preferred content luminance defaults used by the native desktop client;
     // these are negotiation hints, not measured LG panel capabilities.
     cJSON_AddNumberToObject(display,"desiredContentMaxLuminance",1000);cJSON_AddNumberToObject(display,"desiredContentMinLuminance",0);cJSON_AddNumberToObject(display,"desiredContentMaxFrameAverageLuminance",400);
    }else cJSON_AddNullToObject(monitor,"displayData");cJSON_AddNullToObject(monitor,"hdr10PlusGamingData");
    char* body=cJSON_PrintUnformatted(root);cJSON_Delete(root);if(!body){failLaunch("Out of memory");return;}
    char url[768];std::snprintf(url,sizeof(url),"%sv2/session?keyboardLayout=%s&languageCode=%s",allocationBase_,keyboardLayout_,effectiveGameLanguage(settings.game_language));
    view_.state=CloudState::starting;
    auto r=request_(context_,"POST",url,body,jwt,device);cJSON_free(body);parseSession(r);nextPoll_=now+3;
    if(!*session_.id&&(r.error||(r.status>=200&&r.status<300)||r.status==408||r.status==425||r.status==429||r.status>=500))recoveryBlocked_=true;
}
bool Cloud::allocationOrigin(const char* jwt,const char* device,char* out,std::size_t capacity) noexcept {
    allocationError_[0]=0;
    if(!out||!capacity){copy(allocationError_,"No room for the allocation origin");return false;}
    *out=0;
    // Discovery and region resolution write their failure into the view they are given: keep the
    // catalog view intact so the WebRTC fallback (launchEntry) can still start from it.
    const CloudState state=view_.state;char message[sizeof(view_.message)];std::memcpy(message,view_.message,sizeof(message));
    if(!allocationEndpoint(jwt,device,view_)) {
        copy(allocationError_,view_.message);
        view_.state=state;std::memcpy(view_.message,message,sizeof(message));
        return false;
    }
    if(!put(out,capacity,allocationBase_)){*out=0;copy(allocationError_,"Allocation origin too long");return false;}
    return true;
}
bool Cloud::controlEndpoint(const cJSON* session,char* out,std::size_t capacity) noexcept {
    char learned[512];if(!controlOrigin(session,learned,sizeof(learned)))return true;
    if(trust_&&!trust_(context_,learned)){failLaunch("Could not trust the cloud session control endpoint");return false;}
    return put(out,capacity,learned);
}
void Cloud::remoteSeat(const cJSON* session,const char* base) noexcept {
    const int status=sessionStatus(session);const char* id=str(session,"sessionId");
    if(status<1||status>6)return;
    if(!safeId(id)||std::strlen(id)>=sizeof(remote_.id)){remoteCount_=33;return;}
    if(*session_.id&&std::strcmp(id,session_.id))return;
    for(unsigned i=0;i<remoteCount_&&i<32;++i)if(!std::strcmp(id,remoteIds_[i]))return;
    if(remoteCount_>=32){remoteCount_=33;return;}
    int value;const bool hasApp=integer(obj(obj(session,"sessionRequestData"),"appId"),value)&&value>0;
    remoteApps_[remoteCount_]=hasApp?value:0;copy(remoteIds_[remoteCount_++],id);
    if(remoteCount_!=1)return;
    remote_={};copy(remote_.id,id);copy(remote_.base,base);copy(remote_.control,base);
    if(hasApp)std::snprintf(remote_.appId,sizeof(remote_.appId),"%d",value);
    char control[sizeof(remote_.control)];if(controlOrigin(session,control,sizeof(control)))copy(remote_.control,control);
}
RecoveryResult Cloud::recover(const char* jwt,const char* device,std::uint64_t now,const StreamSettings& settings,unsigned audioChannels,const Session* retained,bool allowRetainedResume,const Game* requested) noexcept {
    cancelLibrarySync();
    currentNow_=now;recoveryBlocked_=true;
    const auto failed=[&](const char* message){failLaunch(message);return RecoveryResult::failed;};
    if(requested) {
        int expected;if(!appId(requested->id,expected))return failed("Requested game has an invalid launch ID");
        view_.current=*requested;
    }
    if(validateSettings(settings)!=SettingsError::none||(audioChannels!=2&&audioChannels!=6&&audioChannels!=8))return failed("Invalid recovery stream settings");
    const std::uint64_t began=monotonicMs();
    if(!began)return failed("Could not start the bounded session recovery check");
    // Recovery locates an existing session independently of the preference for
    // the next allocation. A missing manual region must not strand that session.
    if(!connect(jwt,device,view_))return RecoveryResult::failed;
    const bool conflict=view_.sessionConflict;
    const bool matchRequested=requested||conflict;
    const auto conflicted=[&] {
        int app=0;char wanted[16]="none",apps[64]="unknown"; // remoteCount_ 33: more than 32, or one without a usable ID
        if(matchRequested&&appId(view_.current.id,app))std::snprintf(wanted,sizeof(wanted),"%d",app);
        // The first four app IDs, then how many more.
        for(unsigned i=0,used=0;i<remoteCount_&&remoteCount_<=32;++i) {
            if(i==4){std::snprintf(apps+used,sizeof(apps)-used,",+%u",remoteCount_-i);break;}
            char one[16]="missing";if(remoteApps_[i]>0)std::snprintf(one,sizeof(one),"%d",remoteApps_[i]);
            used+=static_cast<unsigned>(std::snprintf(apps+used,sizeof(apps)-used,"%s%s",i?",":"",one));
        }
        std::snprintf(conflictInfo_,sizeof(conflictInfo_),"requested=%s sessions=%u apps=%s",wanted,remoteCount_,apps);
        view_.sessionConflict=true;failLaunch("Another cloud game is active. No session was changed");return RecoveryResult::conflict;
    };
    if(!conflict||now>=conflictUntil_||!remoteCount_) {
        remote_={};remoteCount_=0;secureErase(remoteIds_,sizeof(remoteIds_));
        char regions[32][512]{};unsigned count=1;copy(regions[0],base_);bool incomplete=false;
        char url[768];std::snprintf(url,sizeof(url),"%sv2/serverInfo",base_);
        auto info=request_(context_,"GET",url,nullptr,jwt,device);
        if(info.status==401||info.status==403)return failed("Authentication required to check existing sessions");
        {
            Json root(info);RegionList discovered;
            if(info.error||info.status<200||info.status>=300)incomplete=true;
            else {parseRegions(root.p,discovered);incomplete=discovered.incomplete;}
            for(unsigned i=0;i<discovered.count;++i) {
                const auto* origin=discovered.origins[i];
                bool duplicate=false;
                for(unsigned j=0;j<count;++j)if(!std::strcmp(regions[j],origin)){duplicate=true;break;}
                if(duplicate)continue;
                if(count==32||(trust_&&!trust_(context_,origin))){incomplete=true;continue;}
                copy(regions[count++],origin);
            }
        }
        for(unsigned i=0;i<count;++i) {
            // Checking all 24 current regions sequentially took about 8.4 s from Europe on a PS5; keep headroom.
            const auto elapsed=monotonicMs()-began;if(elapsed>20000){incomplete=true;break;}
            std::snprintf(url,sizeof(url),"%sv2/session",regions[i]);auto response=request_(context_,"GET",url,nullptr,jwt,device);
            if(response.status==401||response.status==403)return failed("Authentication required to check existing sessions");
            Json root(response);const auto* sessions=obj(root.p,"sessions");
            if(response.error||response.status<200||response.status>=300||number(obj(root.p,"requestStatus"),"statusCode")!=1||!cJSON_IsArray(sessions)){incomplete=true;continue;}
            const cJSON* candidate;cJSON_ArrayForEach(candidate,sessions)remoteSeat(candidate,regions[i]);
        }
        if(!remoteCount_&&incomplete)return failed("Could not check every cloud region. Retry session recovery before launching");
    }
    conflictUntil_=0;
    if(!remoteCount_) {
        clearSession();recoveryBlocked_=false;view_.launchError=view_.sessionConflict=false;
        view_.state=view_.count?CloudState::catalog:CloudState::idle;copy(view_.message,"Choose a game and store");return RecoveryResult::none;
    }
    int requestedApp=0,remoteApp=0;
    if(remoteCount_!=1||(matchRequested&&*view_.current.id&&(!appId(view_.current.id,requestedApp)||!appId(remote_.appId,remoteApp)||requestedApp!=remoteApp)))return conflicted();
    if(trust_&&!trust_(context_,remote_.control))return failed("Could not trust the existing session endpoint");
    char lookupBase[512];copy(lookupBase,remote_.control);
    char url[768];std::snprintf(url,sizeof(url),"%sv2/session/%s",remote_.control,remote_.id);
    auto response=request_(context_,"GET",url,nullptr,jwt,device);
    bool lookupFailed=response.error||response.status<200||response.status>=300;
    if(!lookupFailed){Json payload(response);lookupFailed=number(obj(payload.p,"requestStatus"),"statusCode")!=1;}
    if(lookupFailed&&response.status!=401&&response.status!=403&&std::strcmp(remote_.control,remote_.base)) {
        copy(lookupBase,remote_.base);
        std::snprintf(url,sizeof(url),"%sv2/session/%s",remote_.base,remote_.id);response=request_(context_,"GET",url,nullptr,jwt,device);
    }
    if(response.error||response.status<200||response.status>=300)return failed("Unable to refresh the existing cloud session. No new game was launched");
    Json root(response);const auto* session=obj(root.p,"session");
    if(number(obj(root.p,"requestStatus"),"statusCode")!=1||std::strcmp(str(session,"sessionId"),remote_.id))return failed("Existing session lookup returned invalid data or a different ID");
    const int status=sessionStatus(session);
    if(status==7){clearSession();recoveryBlocked_=false;view_.launchError=view_.sessionConflict=false;view_.state=view_.count?CloudState::catalog:CloudState::idle;copy(view_.message,"Cloud session ended");return RecoveryResult::none;}
    if(status<1||status>6)return failed("The existing session is no longer resumable");
    const auto* request=obj(session,"sessionRequestData");
    const int existingApp=number(request,"appId",0);
    if(matchRequested&&*view_.current.id){int requestedApp;if(!appId(view_.current.id,requestedApp)||existingApp!=requestedApp){remoteApps_[0]=existingApp;return conflicted();}}
    const bool retainedMatches=retained&&!std::strcmp(retained->id,remote_.id);
    const bool hasRetained=retainedMatches&&validateSettings(retained->settings)==SettingsError::none;
    const Session saved=hasRetained?*retained:Session{};
    copy(session_.id,remote_.id);session_.recovered=true;copy(controlBase_,lookupBase);
    audioCapacity_=audioChannels;
    if(!controlEndpoint(session,controlBase_,sizeof(controlBase_)))return RecoveryResult::failed;
    if(retainedMatches&&!allowRetainedResume)return failed("This session cannot be resumed. Stop it explicitly to launch again");
    if(existingApp<=0)return failed("Existing session is missing its game identity. The session is retained");
    view_.current={};if(existingApp>0)std::snprintf(view_.current.id,sizeof(view_.current.id),"%d",existingApp);
    copy(view_.current.title,*str(request,"internalTitle")?str(request,"internalTitle"):"Existing cloud game");
    for(const auto* catalog:{&view_,&library_})for(unsigned i=0;i<catalog->count;++i)if(!std::strcmp(catalog->games[i].id,view_.current.id))view_.current=catalog->games[i];
    bool webrtc=false;const cJSON* metadata;cJSON_ArrayForEach(metadata,obj(request,"metaData"))if(!std::strcmp(str(metadata,"key"),"GSStreamerType")&&!std::strcmp(str(metadata,"value"),"WebRTC"))webrtc=true;
    // A classic seat this console recorded (session.bin version 2, same ID) resumes with the native
    // identity and streams on the classic engine. Any other native seat keeps the refusal below.
    const bool classic=hasRetained&&retained->classic&&!webrtc;
    if(!classic) {
        if((!webrtc&&!hasRetained)||cJSON_IsTrue(obj(request,"secureRTSPSupported"))||number(request,"streamerVersion")==14)return failed("Existing session uses an unsupported transport. Stop it explicitly to launch again");
        // Since 2026-10-27 only browser-identity seats get a WebRTC streamer. A seat created
        // with the old native identity (0.3.1 and earlier) never sends an SDP offer after RESUME.
        const char* platform=str(request,"clientPlatformName");
        if(*platform&&!(std::strlen(platform)==7&&containsInsensitive(platform,"BROWSER")))return failed("This session was started by an older OpenNOW version and cannot stream. Stop it explicitly to launch again");
        Session baseline=hasRetained?saved:Session{};if(!hasRetained){baseline.settings=settings;baseline.audioChannels=audioChannels;}
        if(const char* error=acceptedProfile(session,baseline,hasRetained,audioChannels,nullptr,session_))return failed(error);
    } else {
        // The classic engine reads the seat's geometry from its own polls and settles HDR at
        // ANNOUNCE: keep the recorded profile (the create echo is not a reliable HDR answer).
        if(saved.audioChannels!=2&&saved.audioChannels!=6&&saved.audioChannels!=8)return failed("Invalid recorded classic session profile");
        session_.settings=saved.settings;session_.audioChannels=saved.audioChannels;
    }
    session_.classic=classic;
    allocationSettings_=session_.settings;const unsigned channels=session_.audioChannels;const int hdr=session_.settings.hdr()?1:0;
    // Classic: classic::resume sends the RESUME itself, with the full native create body.
    if(!classic&&status>=2&&status<=5) {
        char subSession[37];if(!newSubSession(subSession))return failed("Could not create resume identity. The session is retained");
        auto* body=cJSON_CreateObject();cJSON_AddNumberToObject(body,"action",2);cJSON_AddStringToObject(body,"data","RESUME");cJSON_AddNullToObject(body,"metaData");cJSON_AddNullToObject(body,"adUpdates");
        auto* data=cJSON_AddObjectToObject(body,"sessionRequestData");cJSON_AddNumberToObject(data,"appId",existingApp);cJSON_AddNumberToObject(data,"audioMode",2);cJSON_AddNumberToObject(data,"remoteControllersBitmap",1);cJSON_AddNumberToObject(data,"sdrHdrMode",hdr);
        for(const char* key:{"networkTestSessionId","internalTitle","parentSessionId"})cJSON_AddNullToObject(data,key);
        cJSON_AddItemToArray(cJSON_AddArrayToObject(data,"availableSupportedControllers"),cJSON_CreateNumber(2));cJSON_AddNumberToObject(data,"preferredController",2);
        cJSON_AddStringToObject(data,"clientVersion","30.0");cJSON_AddStringToObject(data,"deviceHashId",device);cJSON_AddNumberToObject(data,"surroundAudioInfo",0);cJSON_AddNumberToObject(data,"clientTimezoneOffset",0);cJSON_AddStringToObject(data,"clientIdentification","GFN-PC");
        cJSON_AddStringToObject(data,"clientPlatformName","browser");cJSON_AddNumberToObject(data,"streamerVersion",1);cJSON_AddBoolToObject(data,"secureRTSPSupported",false);
        cJSON_AddStringToObject(data,"sdkVersion","1.0");cJSON_AddNumberToObject(data,"enhancedStreamMode",1);
        for(const char* key:{"appLaunchMode","enablePersistingInGameSettings"})if(const auto* original=obj(request,key))cJSON_AddItemToObject(data,key,cJSON_Duplicate(original,true));
        auto* entries=cJSON_AddArrayToObject(data,"metaData");const auto count=std::to_string(channels);
        const char* keys[]={"wssignaling","SubSessionId","surroundAudioInfo","GSStreamerType"};const char* values[]={"1",subSession,count.c_str(),"WebRTC"};
        for(unsigned i=0;i<4;++i){auto* entry=cJSON_CreateObject();cJSON_AddStringToObject(entry,"key",keys[i]);cJSON_AddStringToObject(entry,"value",values[i]);cJSON_AddItemToArray(entries,entry);}
        char* encoded=cJSON_PrintUnformatted(body);cJSON_Delete(body);if(!encoded)return failed("Out of memory resuming the existing session");
        std::snprintf(url,sizeof(url),"%sv2/session/%s?keyboardLayout=%s&languageCode=%s",controlBase_,session_.id,keyboardLayout_,effectiveGameLanguage(*settings.game_language?settings.game_language:gameLanguage_));
        auto resumed=request_(context_,"PUT",url,encoded,jwt,device);cJSON_free(encoded);Json result(resumed);const auto* statusData=obj(result.p,"requestStatus");
        const bool notPaused=number(statusData,"statusCode")==34||containsInsensitive(str(statusData,"statusDescription"),"SESSION_NOT_PAUSED");
        if(resumed.error||resumed.status==401||resumed.status==403||(!notPaused&&(resumed.status<200||resumed.status>=300||number(statusData,"statusCode")!=1)))return failed("Cloud session resume failed. The existing session is retained");
    }
    session_.signaling[0]=session_.mediaIp[0]=0;session_.mediaPort=0;session_.signalingSource=SignalingSource::none;
    if(classic) {
        // The classic engine polls the seat itself (classic::resume): tick() leaves it alone.
        recoveryBlocked_=false;view_.launchError=view_.sessionConflict=false;view_.queuePosition=view_.setupStep=-1;
        view_.state=CloudState::queued;copy(view_.message,"Classic session resuming. Waiting for the seat...");return RecoveryResult::pending;
    }
    // A seat this console launched already had a signaling peer: register as a reconnect, as the desktop client does.
    session_.signalingReconnect=hasRetained;
    resumePending_=true;resumeDeadline_=now+90;resumePolls_=pollFailures_=unusableReadyPolls_=0;nextPoll_=now+1;
    recoveryBlocked_=false;view_.launchError=view_.sessionConflict=false;view_.queuePosition=view_.setupStep=-1;
    view_.state=CloudState::queued;copy(view_.message,"Cloud session resuming. Waiting for fresh server status...");return RecoveryResult::pending;
}
void Cloud::parseAds(const cJSON* sess) noexcept {
    bool required=false,known=false;
    for(const cJSON* value:{obj(sess,"sessionAdsRequired"),obj(sess,"isAdsRequired"),obj(obj(sess,"sessionProgress"),"isAdsRequired"),obj(obj(sess,"progressInfo"),"isAdsRequired")})
        if(flag(value,required)){known=true;break;}
    const cJSON* ads=obj(sess,"sessionAds");
    const cJSON* opportunity=obj(sess,"opportunity");
    bool paused=false;
    if(!flag(obj(opportunity,"queuePaused"),paused))paused=sameText(str(opportunity,"state"),"graceperiodstart");
    view_.queuePaused=paused;
    // sessionAds missing or null is a gap between polls: keep the ad being played.
    if(!cJSON_IsArray(ads)){view_.adsRequired=known?required:*ad_.id!=0;if(known&&!required)ad_={};return;}
    const cJSON* first=cJSON_GetArrayItem(ads,0);
    view_.adsRequired=known?required:first!=nullptr;
    const char* id=str(first,"adId");
    if(!first||!*id||std::strlen(id)>=sizeof(ad_.id)){ad_={};return;}
    if(!std::strcmp(ad_.id,id))return;
    QueueAd next{};copy(next.id,id);
    // Every file the ad lists (any of the field names CloudMatch clients have seen), then the
    // ad's own URL fields, ranked by adMediaScore; equal scores keep NVIDIA's order.
    struct Candidate {char url[sizeof(QueueAd::urls[0])];int score;};
    Candidate found[8];unsigned count=0,listed=0;
    std::size_t summary=0;
    const auto offer=[&](const char* url,const char* profile,const char* mime) {
        if(!url||!*url)return;
        ++listed;
        char extension[8];pathExtension(url,extension);
        const bool https=!std::strncmp(url,"https://",8),plain=!std::strncmp(url,"http://",7);
        if(summary+1<sizeof(next.offered)) {
            const int n=std::snprintf(next.offered+summary,sizeof(next.offered)-summary,"%s%.24s/%.24s/%s/%s/%zu",summary?" ":"",
                                      *profile?profile:"-",*mime?mime:"-",https?"https":plain?"http":"other",*extension?extension:"-",std::strlen(url));
            if(n>0)summary=std::min(sizeof(next.offered)-1,summary+static_cast<std::size_t>(n));
        }
        int score=adMediaScore(url,profile,mime);
        if(score<0)return;
        Candidate c{};
        // A URL that does not fit is refused whole, never truncated.
        if(https){if(!copy(c.url,url))return;}
        // Ad CDNs serve the same path over HTTPS: try it, after every HTTPS file.
        else if(plain&&std::strlen(url)+1<sizeof(c.url)){std::snprintf(c.url,sizeof(c.url),"https://%s",url+7);score-=1000;}
        if(!adMediaUrl(c.url))return;
        c.score=score;
        // The same file offered twice keeps its better score (HTTPS over the upgraded HTTP).
        for(unsigned i=0;i<count;++i)if(!std::strcmp(found[i].url,c.url)){found[i].score=std::max(found[i].score,score);return;}
        if(count<sizeof(found)/sizeof(found[0])){found[count++]=c;return;}
        // Full: a better file replaces the worst kept one (the latest of equals); order is kept.
        unsigned worst=0;
        for(unsigned i=1;i<count;++i)if(found[i].score<=found[worst].score)worst=i;
        if(found[worst].score>=score)return;
        for(unsigned i=worst;i+1<count;++i)found[i]=found[i+1];
        found[count-1]=c;
    };
    const cJSON* file;
    cJSON_ArrayForEach(file,obj(first,"adMediaFiles")) {
        const char* url=str(file,"mediaFileUrl");
        for(const char* key:{"url","mediaUrl","adUrl","fileUrl"})if(!*url)url=str(file,key);
        const char* profile=str(file,"encodingProfile");if(!*profile)profile=str(file,"profile");
        const char* mime=str(file,"mimeType");if(!*mime)mime=str(file,"type");
        offer(url,profile,mime);
    }
    for(const char* key:{"adUrl","mediaUrl","videoUrl","url"})offer(str(first,key),"","");
    // Stable: a higher score moves ahead, ties keep their order.
    for(unsigned i=1;i<count;++i)for(unsigned j=i;j>0&&found[j].score>found[j-1].score;--j)std::swap(found[j],found[j-1]);
    for(unsigned i=0;i<count&&next.urlCount<QueueAd::maxUrls;++i)copy(next.urls[next.urlCount++],found[i].url);
    if(!listed)copy(next.offered,"no files");
    const cJSON* length=obj(first,"adLengthInSeconds");
    if(cJSON_IsNumber(length)&&std::isfinite(length->valuedouble)&&length->valuedouble>0&&length->valuedouble<3600)next.lengthMs=static_cast<unsigned>(length->valuedouble*1000);
    ad_=next;
}
bool Cloud::reportAd(const char* adId,AdAction action,unsigned watchedMs,const char* cancelReason,const char* jwt,const char* device) noexcept {
    if(!*session_.id||!adId||!*adId||session_.classic||view_.state!=CloudState::queued)return false;
    auto* body=cJSON_CreateObject();
    auto* updates=body?cJSON_AddArrayToObject(body,"adUpdates"):nullptr;
    auto* update=cJSON_CreateObject();
    if(!updates||!update){cJSON_Delete(update);cJSON_Delete(body);return false;}
    cJSON_AddItemToArray(updates,update);
    cJSON_AddNumberToObject(body,"action",6);
    cJSON_AddStringToObject(update,"adId",adId);
    cJSON_AddNumberToObject(update,"adAction",static_cast<int>(action));
    cJSON_AddNumberToObject(update,"clientTimestamp",static_cast<double>(std::time(nullptr)));
    cJSON_AddNumberToObject(update,"watchedTimeInMs",watchedMs);
    cJSON_AddNumberToObject(update,"pausedTimeInMs",0);
    if(action==AdAction::cancel&&cancelReason&&*cancelReason)cJSON_AddStringToObject(update,"cancelReason",cancelReason);
    char* encoded=cJSON_PrintUnformatted(body);cJSON_Delete(body);
    if(!encoded)return false;
    char url[768];std::snprintf(url,sizeof(url),"%sv2/session/%s",*controlBase_?controlBase_:base_,session_.id);
    auto r=request_(context_,"PUT",url,encoded,jwt,device);cJSON_free(encoded);
    if(r.error||r.status<200||r.status>=300)return false;
    {
        // Validate before applying: a response for another session is refused like a failed
        // report (the launch stays as it is and the next poll decides), never a launch failure.
        Json root(r);
        const cJSON* returned=obj(root.p,"session");
        if(number(obj(root.p,"requestStatus"),"statusCode")!=1||!cJSON_IsObject(returned))return false;
        const char* returnedId=str(returned,"sessionId");
        if(obj(returned,"sessionId")&&std::strcmp(returnedId,session_.id))return false;
        // Invalid data is refused the same way; genuine states (ended 7, paused 4/5) are applied
        // below exactly as a poll would apply them.
        const int state=sessionStatus(returned);
        if(state<0||state>7)return false;
        if(state!=7) {
            char learned[512];
            if(controlOrigin(returned,learned,sizeof(learned))&&trust_&&!trust_(context_,learned))return false;
            Session parsed=session_;StreamSettings envelope=allocationSettings_;
            if(acceptedProfile(returned,session_,true,audioCapacity_,&envelope,parsed)){secureErase(&parsed,sizeof(parsed));return false;}
            secureErase(&parsed,sizeof(parsed));
        }
    }
    return parseSession(r);
}
bool Cloud::parseSession(const Response& r) noexcept {
    view_.queuePosition=view_.setupStep=-1;
    if(!r.error&&r.status==404&&*session_.id){clearSession();recoveryBlocked_=false;failLaunch("Cloud session ended");return false;}
    if(r.error){failLaunch(r.error);return false;}Json root(r);auto* sess=obj(root.p,"session");
    if(!*session_.id&&r.status!=401&&sessionConflict(root.p)) {
        remote_={};remoteCount_=0;
        const cJSON* candidate;cJSON_ArrayForEach(candidate,obj(root.p,"otherUserSessions"))remoteSeat(candidate,*controlBase_?controlBase_:base_);
        remoteSeat(sess,*controlBase_?controlBase_:base_);conflictUntil_=currentNow_+30;
        recoveryBlocked_=true;view_.sessionConflict=true;
        failLaunch("A cloud session is already active. Resume or stop it before launching another game");return false;
    }
    const auto* requestStatus=obj(root.p,"requestStatus");
    const bool patching=r.status>=200&&r.status<300&&number(requestStatus,"statusCode")==41&&std::strstr(str(requestStatus,"statusDescription"),"APP_PATCHING_STATUS");
    if(!patching&&(r.status<200||r.status>=300||number(requestStatus,"statusCode")!=1)){char text[192];const auto* status=requestStatus;
        // Only bounded error fields reach the UI. Never log the response/token/session ID.
        std::snprintf(text,sizeof(text),"HTTP %ld code %d / %.64s / unified %.24s / session %d",
            r.status,num(status,"statusCode",-1),str(status,"statusDescription"),
            str(status,"unifiedErrorCode"),num(sess,"errorCode",-1));
        if(cJSON_IsNumber(obj(status,"unifiedErrorCode")))std::snprintf(text,sizeof(text),"HTTP %ld code %d / %.64s / unified %d / session %d",r.status,num(status,"statusCode",-1),str(status,"statusDescription"),num(status,"unifiedErrorCode"),num(sess,"errorCode",-1));
        if(const char* plain=plainRefusal(number(status,"statusCode"))){copy(view_.refusalError,text);failLaunch(plain);}
        else failLaunch(text);
        view_.notEntitled=number(status,"statusCode")==18||containsInsensitive(str(status,"statusDescription"),"ENTITLEMENT_FAILURE");
        return false;}
    if(!cJSON_IsObject(sess)&&!patching){failLaunch("Cloud session response missing session");return false;}
    const char* returnedId=str(sess,"sessionId");
    if(obj(sess,"sessionId")&&(!safeId(returnedId)||std::strlen(returnedId)>=sizeof(session_.id)||(*session_.id&&std::strcmp(session_.id,returnedId)))){failLaunch("Cloud session response has a different or invalid ID");return false;}
    if(*returnedId)copy(session_.id,returnedId);
    if(!*session_.id){failLaunch("Cloud session response missing ID");return false;}
    const int state=sessionStatus(sess);
    if(state==7){clearSession();recoveryBlocked_=false;failLaunch("Cloud session ended");return false;}
    if((state==4||state==5)&&!resumePending_){failLaunch("Cloud session paused. Resume or stop it before launching again");return false;}
    if(!controlEndpoint(sess,controlBase_,sizeof(controlBase_)))return false;
    if(const char* error=acceptedProfile(sess,session_,true,audioCapacity_,&allocationSettings_,session_)){failLaunch(error);return false;}
    const int step=number(obj(sess,"seatSetupInfo"),"seatSetupStep");view_.setupStep=step>=0&&step<=6?step:-1;
    for(const auto* queue:{obj(sess,"queuePosition"),obj(obj(sess,"seatSetupInfo"),"queuePosition"),obj(obj(sess,"sessionProgress"),"queuePosition"),obj(obj(sess,"progressInfo"),"queuePosition")}){int position;if(integer(queue,position)){view_.queuePosition=position>0?position:-1;break;}}
    parseAds(sess);
    session_.signaling[0]=session_.mediaIp[0]=0;session_.mediaPort=0;session_.signalingSource=SignalingSource::none;
    if(secureUrl(session_.signaling,sizeof(session_.signaling),str(sess,"signalingUrl")))session_.signalingSource=SignalingSource::explicitUrl;
    if(*str(sess,"serverIp"))copy(session_.mediaIp,str(sess,"serverIp"));
    const auto* control=obj(sess,"sessionControlInfo");
    if(!*session_.mediaIp) {char ip[sizeof(session_.mediaIp)];int port=0;if(connectionAddress(control,ip,sizeof(ip),port))copy(session_.mediaIp,ip);}
    const cJSON* conn;
    for(int usage:{14,16}) {
        cJSON_ArrayForEach(conn,obj(sess,"connectionInfo")) {
            if(number(conn,"usage")==usage&&!*session_.signaling&&signalingAddress(session_.signaling,sizeof(session_.signaling),conn,session_.mediaIp))
                session_.signalingSource=usage==14?SignalingSource::streamConnection:SignalingSource::alternateConnection;
        }
    }
    if(!*session_.signaling&&control&&signalingAddress(session_.signaling,sizeof(session_.signaling),control,session_.mediaIp))session_.signalingSource=SignalingSource::sessionControl;
    for(int usage:{2,17,14}) {
        char bestIp[sizeof(session_.mediaIp)]{};int bestPort=0;
        cJSON_ArrayForEach(conn,obj(sess,"connectionInfo")) {
            if(number(conn,"usage")!=usage)continue;
            char ip[sizeof(session_.mediaIp)];int port=0;
            if(connectionAddress(conn,ip,sizeof(ip),port,usage==14?session_.mediaIp:"")&&port>0&&(usage!=14||port>bestPort)) {
                copy(bestIp,ip);bestPort=port;
            }
        }
        if(bestPort){copy(session_.mediaIp,bestIp);session_.mediaPort=bestPort;break;}
    }
    if(*session_.mediaIp&&session_.mediaPort>0) {
        // Display only the media host/port, never signaling URLs or session IDs.
        std::snprintf(network_.server,sizeof(network_.server),std::strchr(session_.mediaIp,':')&&*session_.mediaIp!='['?"[%s]:%d":"%s:%d",session_.mediaIp,session_.mediaPort);
    }
    if(patching||state==6||(resumePending_&&(state==4||state==5))){view_.state=CloudState::queued;copy(view_.message,patching?"Server patching game. Waiting for launch...":"Cloud session resuming. Waiting for server...");}
    else if((state==2||state==3)&&*session_.signaling){resumePending_=false;unusableReadyPolls_=0;ad_={};view_.adsRequired=view_.queuePaused=false;view_.state=CloudState::ready;copy(view_.message,"Cloud session ready. Connecting stream...");}
    else if(state<0||state>3){failLaunch("Unknown cloud session state");return false;}
    else {
        view_.state=CloudState::queued;
        if(state==2||state==3){
            if(++unusableReadyPolls_>=12){failLaunch("NVIDIA did not return a usable streaming address in time. The session is retained");return false;}
            copy(view_.message,"Server ready, but no supported streaming address received");
        }
        else if(view_.queuePaused)copy(view_.message,"Queue paused by GeForce NOW until the ad plays");
        else if(view_.adsRequired&&view_.queuePosition>0)std::snprintf(view_.message,sizeof(view_.message),"Free tier: ads play while you wait - queue position %d",view_.queuePosition);
        else if(view_.setupStep==5)copy(view_.message,"Cleaning up your previous session");
        else if(view_.setupStep==6)copy(view_.message,"Waiting for cloud storage");
        else if(view_.queuePosition>0)std::snprintf(view_.message,sizeof(view_.message),"Waiting for an available rig - queue position %d",view_.queuePosition);
        else if(view_.setupStep==1)copy(view_.message,"Waiting for an available rig");
        else if(view_.setupStep==0)copy(view_.message,"Connecting to GeForce NOW");
        else if(view_.setupStep>=2&&view_.setupStep<=4)copy(view_.message,"Configuring your cloud gaming rig");
        else copy(view_.message,"Preparing your game");
    }
    return true;
}
void Cloud::classicEnded(bool released,const char* message) noexcept {
    if(!session_.classic)return;
    if(!released){recoveryBlocked_=true;failLaunch(message&&*message?message:"Classic session ended, but the cloud seat was not released. Stop it to launch again");return;}
    clearSession();recoveryBlocked_=false;remote_={};remoteCount_=0;conflictUntil_=0;
    view_.launchError=view_.sessionConflict=view_.stopFailed=false;view_.state=view_.count?CloudState::catalog:CloudState::idle;copy(view_.message,"Choose a game and store");
}
void Cloud::tick(const char* jwt,const char* device,std::uint64_t now) noexcept {
    if(view_.state!=CloudState::queued||now<nextPoll_||session_.classic)return;
    currentNow_=now;
    if(resumePending_&&(now>=resumeDeadline_||resumePolls_++>=60)){failLaunch("Cloud session resume timed out. The session is retained");return;}
    nextPoll_=now+3;char url[768];std::snprintf(url,sizeof(url),"%sv2/session/%s",*controlBase_?controlBase_:base_,session_.id);
    auto r=request_(context_,"GET",url,nullptr,jwt,device);
    const bool cancelled=r.error&&(std::strstr(r.error,"cancel")||std::strstr(r.error,"Cancel"));
    const bool transient=(r.error&&!cancelled)||r.status==408||r.status==425||r.status==429||r.status==500||r.status==502||r.status==503||r.status==504;
    if(transient&&++pollFailures_<3){nextPoll_=now+1;return;}
    pollFailures_=0;parseSession(r);
}
bool Cloud::stop(const char* jwt,const char* device) noexcept {
    if(!*session_.id&&recoveryBlocked_){failLaunch("Check the existing cloud session before stopping it");return false;}
    if(*session_.id){
        char url[768];std::snprintf(url,sizeof(url),"%sv2/session/%s",*controlBase_?controlBase_:base_,session_.id);
        auto r=request_(context_,"DELETE",url,nullptr,jwt,device);
        if(r.error||((r.status!=404&&r.status!=410)&&(r.status<200||r.status>=300))){fail("Unable to stop cloud session");view_.stopFailed=true;return false;}
        if(r.status!=204&&r.status!=404&&r.status!=410&&r.length){Json root(r);if(!root.p||(obj(root.p,"requestStatus")&&number(obj(root.p,"requestStatus"),"statusCode")!=1)){fail("Cloud service rejected session cleanup. The session is retained");view_.stopFailed=true;return false;}}
    }
    clearSession();recoveryBlocked_=false;remote_={};remoteCount_=0;conflictUntil_=0;
    cancelLibrarySync();
    view_.launchError=view_.sessionConflict=view_.stopFailed=false;view_.state=view_.count?CloudState::catalog:CloudState::idle;copy(view_.message,"Choose a game and store");return true;
}
namespace {
constexpr const char* userAccountQuery="{ userAccount { storesData { store accountLinkingData { expiresIn accountSyncingData { totalNumberOfSyncedGfnGames syncState syncDate } } } } }";
constexpr std::uint64_t librarySyncCooldownSec=60;
constexpr std::uint64_t librarySyncPollSec=2;
constexpr std::uint64_t librarySyncTimeoutSec=30;
constexpr std::uint64_t librarySyncBannerSec=6;

struct SyncStoreSpec {
    const char* alias;
    const char* apiName;
    const char* label;
    bool supportsLinking;
};
const SyncStoreSpec* lookupSyncStore(const char* raw) noexcept {
    if(!raw||!*raw)return nullptr;
    char norm[40]{};
    std::size_t n=0;
    for(const char* p=raw;*p;++p) {
        if(n+1>=sizeof(norm))return nullptr;
        char ch=*p;
        if(ch>='a'&&ch<='z')ch=static_cast<char>(ch-32);
        else if(ch=='-'||ch==' ')ch='_';
        norm[n++]=ch;
    }
    norm[n]=0;
    static constexpr SyncStoreSpec specs[]={
        {"STEAM","STEAM","Steam",false},
        {"XBOX","XBOX","Xbox",true},
        {"MICROSOFT","XBOX","Xbox",true},
        {"XBOX_GAME_PASS","XBOX","Xbox",true},
        {"UPLAY","UPLAY","Ubisoft",true},
        {"UBISOFT","UPLAY","Ubisoft",true},
        {"UBISOFT_CONNECT","UPLAY","Ubisoft",true},
        {"BATTLENET","BATTLENET","Battle.net",true},
        {"BATTLE_NET","BATTLENET","Battle.net",true},
        {"GOG","GOG","GOG",true},
        {"GAIJIN","GAIJIN","Gaijin",true},
        {"GAIJIN_NET","GAIJIN","Gaijin",true},
    };
    for(const auto& spec:specs)if(!std::strcmp(norm,spec.alias))return &spec;
    return nullptr;
}
bool storeLinkExpired(const cJSON* linking,bool supportsLinking) noexcept {
    // The storesData entry is the link itself: its linking data is optional, also for a connected store.
    if(!supportsLinking||!cJSON_IsObject(linking))return false;
    const auto* val=obj(linking,"expiresIn");
    if(!cJSON_IsString(val)||!*val->valuestring)return false;
    char* end=nullptr;
    const long long expires=std::strtoll(val->valuestring,&end,10);
    if(end==val->valuestring||*end)return false;
    return expires<-1;
}
bool parseDigits(const char* p,int count,int& out) noexcept {
    int v=0;
    for(int i=0;i<count;++i){if(p[i]<'0'||p[i]>'9')return false;v=v*10+(p[i]-'0');}
    out=v;return true;
}
std::int64_t daysFromCivil(int y,unsigned m,unsigned d) noexcept {
    y-=m<=2;
    const int era=(y>=0?y:y-399)/400;
    const unsigned yoe=static_cast<unsigned>(y-era*400);
    const unsigned doy=(153*(m+(m>2?-3:9))+2)/5+d-1;
    const unsigned doe=yoe*365+yoe/4-yoe/100+doy;
    return static_cast<std::int64_t>(era)*146097+static_cast<std::int64_t>(doe)-719468;
}
bool parseRfc3339Ms(const char* text,std::int64_t& outMs) noexcept {
    if(!text||std::strlen(text)<20)return false;
    int y=0,mo=0,d=0,h=0,mi=0,s=0;
    if(text[4]!='-'||text[7]!='-'||(text[10]!='T'&&text[10]!='t'&&text[10]!=' ')||text[13]!=':'||text[16]!=':')return false;
    if(!parseDigits(text,4,y)||!parseDigits(text+5,2,mo)||!parseDigits(text+8,2,d)||
       !parseDigits(text+11,2,h)||!parseDigits(text+14,2,mi)||!parseDigits(text+17,2,s))return false;
    if(mo<1||mo>12||d<1||d>31||h>23||mi>59||s>60)return false;
    const char* p=text+19;
    int ms=0;
    if(*p=='.') {
        ++p;
        int weight=100;
        bool anyDigit=false;
        while(*p>='0'&&*p<='9'){anyDigit=true;if(weight>0){ms+=(*p-'0')*weight;weight/=10;}++p;}
        if(!anyDigit)return false;
    }
    int tzOffsetSec=0;
    if(*p=='Z'||*p=='z')++p;
    else if(*p=='+'||*p=='-') {
        const int sign=*p=='+'?1:-1;++p;
        int tzh=0,tzm=0;
        if(!parseDigits(p,2,tzh)||p[2]!=':'||!parseDigits(p+3,2,tzm)||tzh>23||tzm>59)return false;
        tzOffsetSec=sign*(tzh*3600+tzm*60);
        p+=5;
    } else return false;
    if(*p)return false;
    const std::int64_t days=daysFromCivil(y,static_cast<unsigned>(mo),static_cast<unsigned>(d));
    const std::int64_t sec=days*86400+static_cast<std::int64_t>(h)*3600+static_cast<std::int64_t>(mi)*60+s-tzOffsetSec;
    outMs=sec*1000+ms;
    return true;
}
bool syncDateAdvanced(const char* baseline,const char* current) noexcept {
    if(!current||!*current)return false;
    if(!baseline||!*baseline)return true;
    std::int64_t b=0,c=0;
    if(parseRfc3339Ms(baseline,b)&&parseRfc3339Ms(current,c))return c>b;
    return std::strcmp(current,baseline)!=0;
}
void formatStoreList(const char* firstLabel,const char* secondLabel,unsigned count,char* out,std::size_t cap) noexcept {
    if(count==1)std::snprintf(out,cap,"%s",firstLabel);
    else if(count==2)std::snprintf(out,cap,"%s & %s",firstLabel,secondLabel);
    else std::snprintf(out,cap,"%u stores",count);
}
void formatSyncingMessage(char* out,std::size_t cap,const char* storesText,unsigned completed,unsigned total) noexcept {
    if(total>1&&completed>0)std::snprintf(out,cap,"Syncing %s (%u/%u)\xE2\x80\xA6",storesText,completed,total);
    else std::snprintf(out,cap,"Syncing %s\xE2\x80\xA6",storesText);
}
const cJSON* userAccountStoresArray(const cJSON* root) noexcept {
    const auto* stores=obj(obj(obj(root,"data"),"userAccount"),"storesData");
    if(!cJSON_IsArray(stores)||cJSON_GetArraySize(stores)>128)return nullptr;
    return stores;
}
}
void Cloud::cancelLibrarySync() noexcept {
    syncStoreCount_=0;syncStarted_=syncNextPoll_=syncBannerUntil_=0;
    for(auto& s:syncStores_)s={};
    if(librarySyncView_.stage!=LibrarySyncStage::idle||librarySyncView_.active||*librarySyncView_.message) {
        const unsigned rev=librarySyncView_.revision;
        librarySyncView_={};librarySyncView_.revision=rev+1;
    }
}
void Cloud::finishLibrarySync(LibrarySyncStage stage,const char* message,unsigned page,const char* jwt,const char* device) noexcept {
    loadPage(CatalogSource::library,page,jwt,device);
    const unsigned rev=librarySyncView_.revision;
    librarySyncView_={};
    librarySyncView_.total=librarySyncView_.failed=syncStoreCount_;
    librarySyncView_.revision=rev+1;
    const bool refreshed=library_.state!=CloudState::failed;
    librarySyncView_.stage=refreshed?stage:LibrarySyncStage::failed;
    copy(librarySyncView_.message,refreshed?message:"Library refresh failed");
    syncStoreCount_=0;syncBannerUntil_=0;
}
void Cloud::syncLibrary(const char* jwt,const char* device,std::uint64_t now,unsigned page) noexcept {
    if(*session_.id||librarySyncView_.active)return;
    if(!jwt||!*jwt){finishLibrarySync(LibrarySyncStage::failed,"Store sync unavailable \xC2\xB7 Library refreshed",page,jwt,device);return;}
    if(now<syncCooldownUntil_) {
        const unsigned remaining=static_cast<unsigned>(syncCooldownUntil_-now);
        char msg[sizeof(LibrarySyncView::message)];
        std::snprintf(msg,sizeof(msg),"Library refreshed \xC2\xB7 Store sync on cooldown (%u sec)",remaining);
        finishLibrarySync(LibrarySyncStage::cooldown,msg,page,jwt,device);
        return;
    }
    auto* root=cJSON_CreateObject();
    if(!root){finishLibrarySync(LibrarySyncStage::failed,"Store sync unavailable \xC2\xB7 Library refreshed",page,jwt,device);return;}
    cJSON_AddStringToObject(root,"query",userAccountQuery);
    char* queryBody=cJSON_PrintUnformatted(root);cJSON_Delete(root);
    if(!queryBody){finishLibrarySync(LibrarySyncStage::failed,"Store sync unavailable \xC2\xB7 Library refreshed",page,jwt,device);return;}
    const auto accountResp=request_(context_,"POST","https://games.geforce.com/graphql",queryBody,jwt,device);
    cJSON_free(queryBody);
    if(accountResp.error||accountResp.status!=200){finishLibrarySync(LibrarySyncStage::failed,"Store sync unavailable \xC2\xB7 Library refreshed",page,jwt,device);return;}
    syncStoreCount_=0;
    for(auto& s:syncStores_)s={};
    {
        Json parsed(accountResp);
        if(!parsed.p||cJSON_GetArraySize(obj(parsed.p,"errors"))){finishLibrarySync(LibrarySyncStage::failed,"Store sync unavailable \xC2\xB7 Library refreshed",page,jwt,device);return;}
        const auto* stores=userAccountStoresArray(parsed.p);
        if(!stores){finishLibrarySync(LibrarySyncStage::failed,"Store sync unavailable \xC2\xB7 Library refreshed",page,jwt,device);return;}
        const cJSON* item;
        cJSON_ArrayForEach(item,stores) {
            const auto* spec=lookupSyncStore(str(item,"store"));
            if(!spec)continue;
            const auto* linking=obj(item,"accountLinkingData");
            if(storeLinkExpired(linking,spec->supportsLinking))continue;
            bool duplicate=false;
            for(unsigned i=0;i<syncStoreCount_;++i)if(!std::strcmp(syncStores_[i].apiName,spec->apiName)){duplicate=true;break;}
            if(duplicate||syncStoreCount_>=maxSyncStores)continue;
            auto& dst=syncStores_[syncStoreCount_++];
            copy(dst.apiName,spec->apiName);
            copy(dst.label,spec->label);
            const auto* syncing=obj(linking,"accountSyncingData");
            copy(dst.baselineDate,str(syncing,"syncDate"));
            copy(dst.baselineState,str(syncing,"syncState"));
            dst.state=StoreSyncState::pending;
        }
    }
    if(syncStoreCount_==0){finishLibrarySync(LibrarySyncStage::done,"Library refreshed",page,jwt,device);return;}
    syncPosted_=0;syncStarted_=syncBannerUntil_=0;
    char storesText[64]{};
    formatStoreList(syncStores_[0].label,syncStoreCount_>1?syncStores_[1].label:"",syncStoreCount_,storesText,sizeof(storesText));
    const unsigned rev=librarySyncView_.revision;
    librarySyncView_={};
    librarySyncView_.stage=LibrarySyncStage::syncing;
    librarySyncView_.total=syncStoreCount_;
    librarySyncView_.active=true;
    librarySyncView_.revision=rev+1;
    formatSyncingMessage(librarySyncView_.message,sizeof(librarySyncView_.message),storesText,0,syncStoreCount_);
}
void Cloud::tickLibrarySync(const char* jwt,const char* device,std::uint64_t now) noexcept {
    if(!librarySyncView_.active) {
        // The banner time starts here, after the blocking Library refresh that ended the sync.
        if(librarySyncView_.stage==LibrarySyncStage::idle)return;
        if(!syncBannerUntil_)syncBannerUntil_=now+librarySyncBannerSec;
        else if(now>=syncBannerUntil_) {
            const unsigned rev=librarySyncView_.revision;
            librarySyncView_={};librarySyncView_.revision=rev+1;
            syncBannerUntil_=0;
        }
        return;
    }
    if(*session_.id){cancelLibrarySync();return;}
    if(librarySyncView_.stage==LibrarySyncStage::refreshing) {
        loadPage(CatalogSource::library,0,jwt,device);
        unsigned completed=0,failed=0;
        for(unsigned i=0;i<syncStoreCount_;++i) {
            if(syncStores_[i].state==StoreSyncState::done)++completed;
            else if(syncStores_[i].state==StoreSyncState::failed)++failed;
        }
        const unsigned total=syncStoreCount_;
        char storesText[64]{};
        formatStoreList(total?syncStores_[0].label:"",total>1?syncStores_[1].label:"",total,storesText,sizeof(storesText));
        const unsigned rev=librarySyncView_.revision;
        librarySyncView_={};
        librarySyncView_.total=total;
        librarySyncView_.completed=completed;
        librarySyncView_.failed=failed;
        librarySyncView_.active=false;
        librarySyncView_.revision=rev+1;
        // What is known of the stores, then of the Library: neither result stands for the other.
        const bool refreshed=library_.state!=CloudState::failed,allSynced=completed==total;
        librarySyncView_.stage=!refreshed||failed==total?LibrarySyncStage::failed:allSynced?LibrarySyncStage::done:LibrarySyncStage::partial;
        char stores[96];
        if(allSynced)std::snprintf(stores,sizeof(stores),"Synced %s",storesText);
        else if(completed)std::snprintf(stores,sizeof(stores),"Synced %u of %u stores",completed,total);
        else copy(stores,failed==total?"Store sync failed":"Store sync not confirmed");
        std::snprintf(librarySyncView_.message,sizeof(librarySyncView_.message),"%s \xC2\xB7 Library %s",stores,!refreshed?"refresh failed":allSynced?"updated":"refreshed");
        syncStoreCount_=0;syncStarted_=syncNextPoll_=0;
        return;
    }
    if(librarySyncView_.stage!=LibrarySyncStage::syncing)return;
    if(syncPosted_<syncStoreCount_) {
        // One request per tick: a launch can run, and cancel the rest, between two stores.
        auto& store=syncStores_[syncPosted_++];
        char url[96];
        std::snprintf(url,sizeof(url),"https://als.geforcenow.com/v1/sync/%s",store.apiName);
        const auto r=request_(context_,"POST",url,"{}",jwt,device);
        // No answer is not a refusal: the sync may run, so polling decides and the cooldown applies.
        const bool accepted=r.error||r.status==202||r.status==200||r.status==204,rateLimited=!r.error&&r.status==429;
        if(accepted||rateLimited)syncCooldownUntil_=now+librarySyncCooldownSec;
        if(!accepted)store.state=StoreSyncState::failed;
        if(rateLimited)while(syncPosted_<syncStoreCount_)syncStores_[syncPosted_++].state=StoreSyncState::failed;
        if(syncPosted_<syncStoreCount_)return;
        for(unsigned i=0;i<syncStoreCount_;++i)if(syncStores_[i].state!=StoreSyncState::failed)return;
        finishLibrarySync(LibrarySyncStage::failed,rateLimited?"Store sync rate-limited \xC2\xB7 Library refreshed":"Store sync unavailable \xC2\xB7 Library refreshed",library_.page,jwt,device);
        return;
    }
    // The polling window starts on the first tick after the requests, however long they took.
    if(!syncStarted_){syncStarted_=now;syncNextPoll_=now+librarySyncPollSec;return;}
    if(now>=syncStarted_+librarySyncTimeoutSec) {
        librarySyncView_.stage=LibrarySyncStage::refreshing;
        librarySyncView_.active=true;
        std::snprintf(librarySyncView_.message,sizeof(librarySyncView_.message),"Refreshing library\xE2\x80\xA6");
        ++librarySyncView_.revision;
        return;
    }
    if(now<syncNextPoll_)return;
    syncNextPoll_=now+librarySyncPollSec;
    auto* root=cJSON_CreateObject();
    if(!root)return;
    cJSON_AddStringToObject(root,"query",userAccountQuery);
    char* queryBody=cJSON_PrintUnformatted(root);cJSON_Delete(root);
    if(!queryBody)return;
    const auto r=request_(context_,"POST","https://games.geforce.com/graphql",queryBody,jwt,device);
    cJSON_free(queryBody);
    if(r.error||r.status!=200)return;
    Json parsed(r);
    if(!parsed.p||cJSON_GetArraySize(obj(parsed.p,"errors")))return;
    const auto* stores=userAccountStoresArray(parsed.p);
    if(!stores)return;
    unsigned completed=0,failed=0,pending=0;
    for(unsigned i=0;i<syncStoreCount_;++i) {
        auto& dst=syncStores_[i];
        if(dst.state==StoreSyncState::pending) {
            const cJSON* match=nullptr;
            const cJSON* item;
            cJSON_ArrayForEach(item,stores) {
                const auto* spec=lookupSyncStore(str(item,"store"));
                if(spec&&!std::strcmp(spec->apiName,dst.apiName)){match=item;break;}
            }
            const auto* spec=lookupSyncStore(dst.apiName);
            if(!match||storeLinkExpired(obj(match,"accountLinkingData"),spec&&spec->supportsLinking)) {
                dst.state=StoreSyncState::failed;
            } else {
                const auto* syncing=obj(obj(match,"accountLinkingData"),"accountSyncingData");
                const char* curState=str(syncing,"syncState");
                const char* curDate=str(syncing,"syncDate");
                const bool advanced=syncDateAdvanced(dst.baselineDate,curDate);
                if(!std::strcmp(curState,"SYNC_SUCCESS")&&advanced)dst.state=StoreSyncState::done;
                // NVIDIA documents no state list: a new state without a new date may only mean "running".
                else if(std::strcmp(curState,"SYNC_SUCCESS")&&*curState&&(advanced||(std::strcmp(curState,dst.baselineState)&&
                        (std::strstr(curState,"FAIL")||std::strstr(curState,"ERROR")))))dst.state=StoreSyncState::failed;
            }
        }
        if(dst.state==StoreSyncState::done)++completed;
        else if(dst.state==StoreSyncState::failed)++failed;
        else ++pending;
    }
    if(pending==0) {
        librarySyncView_.stage=LibrarySyncStage::refreshing;
        librarySyncView_.completed=completed;
        librarySyncView_.failed=failed;
        librarySyncView_.active=true;
        std::snprintf(librarySyncView_.message,sizeof(librarySyncView_.message),"Refreshing library\xE2\x80\xA6");
        ++librarySyncView_.revision;
    } else if(completed!=librarySyncView_.completed||failed!=librarySyncView_.failed) {
        librarySyncView_.completed=completed;
        librarySyncView_.failed=failed;
        char storesText[64]{};
        formatStoreList(syncStores_[0].label,syncStoreCount_>1?syncStores_[1].label:"",syncStoreCount_,storesText,sizeof(storesText));
        formatSyncingMessage(librarySyncView_.message,sizeof(librarySyncView_.message),storesText,completed,syncStoreCount_);
        ++librarySyncView_.revision;
    }
}
}
