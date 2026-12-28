#include "cloud.hpp"
#include "vendor/cJSON.h"
#include <cassert>
#include <cstring>
#include <string>
#include <cstdio>
#include <map>
#include <vector>
using namespace opennow;
static Response response(const char* s){return {200,const_cast<char*>(s),std::strlen(s),nullptr};}
struct Mock {
 std::map<std::string,const char*> byCursor,listsByUrl,seatByUrl;
 std::map<std::string,long> listStatuses,seatStatuses,infoStatuses;
 std::map<std::string,unsigned> roundTrips;
 unsigned graphql=0,posts=0,deletes=0,nettests=0,puts=0,lists=0,attempts=0;
 bool reject=false,stopError=false,pollError=false,rejectTrust=false;
 const char* poll=nullptr;std::string body,netBody,catalogBody,putBody,deleteUrl;
 const char* catalog=nullptr;const char* created=nullptr;long stopStatus=200,pollStatus=200,putStatus=200,createStatus=200;
 StreamSettings* mutateSettings=nullptr;
 const char* stopBody="{}";
 const char* serverInfo=R"({"requestStatus":{"statusCode":1,"serverId":"GFN-PC"},"metaData":[]})";
 const char* remote=R"({"requestStatus":{"statusCode":1},"sessions":[]})";
 const char* lookup=nullptr;
 const char* putResponse=R"({"requestStatus":{"statusCode":1}})";
 std::vector<std::string> urls,trusted;
};
static bool trust(void* p,const char* url){auto& mock=*static_cast<Mock*>(p);mock.trusted.emplace_back(url);return !mock.rejectTrust;}
static Response request(void* p,const char* method,const char* url,const char* body,const char*,const char*) {
 auto& m=*static_cast<Mock*>(p);
 m.urls.emplace_back(url);
 if(std::strstr(url,"serviceUrls"))return response(R"({"gfnServiceInfo":{"gfnServiceEndpoints":[{"idpId":"PDiAhv2kJTFeQ7WOPqiQ2tRZ7lGhR2X11dXvM4TZSxg","streamingServiceUrl":"https://test.geforcenow.com/"}]}})");
 if(std::strstr(url,"serverInfo")){auto r=response(m.serverInfo);if(auto status=m.infoStatuses.find(url);status!=m.infoStatuses.end())r.status=status->second;if(auto rtt=m.roundTrips.find(url);rtt!=m.roundTrips.end())r.roundTripMs=rtt->second;return r;}
 if(std::strstr(url,"graphql")){m.catalogBody=body;++m.graphql;
  if(!m.byCursor.empty()){auto* root=cJSON_Parse(body);std::string cursor=cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root,"variables"),"cursor")->valuestring;cJSON_Delete(root);
   auto found=m.byCursor.find(cursor);if(found==m.byCursor.end()){auto r=response("{}");r.status=500;return r;}return response(found->second);}
  if(m.catalog)return response(m.catalog);
  return response(R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[{"title":"Fixture Game","variants":[{"id":"42","appStore":"XBOX"},{"id":"43","appStore":"STEAM"}]}]}}})");}
 if(std::strstr(url,"nettestsession")){++m.nettests;m.netBody=body;if(m.mutateSettings){*m.mutateSettings={};m.mutateSettings=nullptr;}return response(R"({"requestStatus":{"statusCode":1},"netTestSession":{"sessionId":"net-fixture"}})");}
 if(!std::strcmp(method,"PUT")){++m.puts;m.putBody=body;auto r=response(m.putResponse);r.status=m.putStatus;return r;}
 if(!std::strcmp(method,"GET")&&std::string(url).ends_with("/v2/session")){++m.lists;auto found=m.listsByUrl.find(url);auto r=response(found==m.listsByUrl.end()?m.remote:found->second);auto status=m.listStatuses.find(url);if(status!=m.listStatuses.end())r.status=status->second;return r;}
 if(!std::strcmp(method,"POST")){++m.attempts;if(m.reject){auto r=response(R"({"requestStatus":{"statusCode":4,"statusDescription":"INTERNAL_ERROR_STATUS","unifiedErrorCode":123}})");r.status=500;return r;}++m.posts;m.body=body;if(m.created){auto r=response(m.created);r.status=m.createStatus;return r;}return response(R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-id","status":0,"queuePosition":5}})");}
 if(!std::strcmp(method,"DELETE")){++m.deletes;m.deleteUrl=url;auto r=response(m.stopBody);r.status=m.stopStatus;if(m.stopError)r.error="fixture network failure";return r;}
 if(auto found=m.seatByUrl.find(url);found!=m.seatByUrl.end()){auto r=response(found->second);if(auto status=m.seatStatuses.find(url);status!=m.seatStatuses.end())r.status=status->second;return r;}
 if(m.lookup)return response(m.lookup);
 if(m.poll||m.pollStatus!=200||m.pollError){auto r=response(m.poll?m.poll:"{}");r.status=m.pollStatus;if(m.pollError)r.error="fixture network failure";return r;}
 return response(R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-id","status":2,"signalingUrl":"wss://test.geforcenow.com/nvst/"}})");
}
static std::string existingSeat(int status=4) {
 return std::string(R"({"sessionId":"fixture-id","status":)")+std::to_string(status)+R"(,"sessionControlInfo":{"ip":["203.0.113.50"],"port":"443"},"sessionRequestData":{"appId":"42","internalTitle":"Fixture Game","clientPlatformName":"browser","appLaunchMode":1,"enablePersistingInGameSettings":true,"streamerVersion":1,"secureRTSPSupported":false,"sdrHdrMode":0,"clientRequestMonitorSettings":[{"widthInPixels":1280,"heightInPixels":720,"framesPerSecond":60,"sdrHdrMode":0}],"requestedStreamingFeatures":{"codec":1,"bitDepth":0,"chromaFormat":0,"maxBitrateKbps":12000,"dynamicStreamingMode":3,"audioChannelCount":2},"metaData":[{"key":"GSStreamerType","value":"WebRTC"}]},"signalingUrl":"wss://stale.geforcenow.com/nvst/"})";
}
static std::string envelope(const std::string& seat){return std::string(R"({"requestStatus":{"statusCode":1},"session":)")+seat+"}";}
static std::string remoteList(const std::string& seats){return std::string(R"({"requestStatus":{"statusCode":1},"sessions":[)")+seats+"]}";}
static void requestParityTests() {
 Mock mock;Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");std::string previous;
 for(unsigned i=0;i<2;++i) {
  client.launch("fixture-jwt","fixture-device",1);
  auto* body=cJSON_Parse(mock.body.c_str());const auto* data=cJSON_GetObjectItemCaseSensitive(body,"sessionRequestData");assert(data);
  assert(cJSON_GetObjectItemCaseSensitive(data,"appId")->valueint==42&&!cJSON_GetObjectItemCaseSensitive(data,"cmsId"));
  assert(!std::strcmp(cJSON_GetObjectItemCaseSensitive(data,"internalTitle")->valuestring,"Fixture Game"));
  assert(!std::strcmp(cJSON_GetObjectItemCaseSensitive(data,"clientPlatformName")->valuestring,"browser"));
  assert(cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(data,"partnerCustomData"))&&cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(data,"accountLinked")));
  assert(cJSON_GetObjectItemCaseSensitive(data,"preferredController")->valueint==2&&cJSON_GetObjectItemCaseSensitive(data,"clientTimezoneOffset")->valueint==0);
  assert(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(data,"clientRequestMonitorSettings"),0),"dpi")->valueint==96);
  const auto* dlss=cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(data,"requestedStreamingFeatures"),"dlssOverrides");
  for(const char* key:{"srMode","srModel","rrModel","fgMode","fgModel"})assert(cJSON_GetObjectItemCaseSensitive(dlss,key)->valueint==0);
  assert(cJSON_GetObjectItemCaseSensitive(dlss,"srScale")->valueint==100&&!cJSON_GetObjectItemCaseSensitive(dlss,"fgMultiplier"));
  std::string subSession;const cJSON* entry;cJSON_ArrayForEach(entry,cJSON_GetObjectItemCaseSensitive(data,"metaData"))if(!std::strcmp(cJSON_GetObjectItemCaseSensitive(entry,"key")->valuestring,"SubSessionId"))subSession=cJSON_GetObjectItemCaseSensitive(entry,"value")->valuestring;
  assert(subSession.size()==36&&subSession[14]=='4'&&std::strchr("89ab",subSession[19])&&subSession!=previous&&subSession!="fixture-device");previous=subSession;
  cJSON_Delete(body);assert(mock.netBody.find("\"clientPlatformName\":\"browser\"")!=std::string::npos);assert(client.stop("fixture-jwt","fixture-device"));
 }
 for(const char* features:{R"([{"key":"IN_GAME_SETTINGS_PERSISTENCE_ENABLED","value":true}])",R"({"key":"IN_GAME_SETTINGS_PERSISTENCE_ENABLED","value":"TRUE"})",R"([{"key":"IN_GAME_SETTINGS_PERSISTENCE_ENABLED","value":false}])",R"([{"key":"OTHER","value":true}])"}) {
  const bool supported=(std::strstr(features,"true")&&!std::strstr(features,"OTHER"))||std::strstr(features,"TRUE");
  const auto catalog=std::string(R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[{"title":"Owned fixture","variants":[{"id":"42","appStore":"STEAM","gfn":{"library":{"status":"MANUAL"},"features":)")+features+"}}]}]}}}";
  mock.catalog=catalog.c_str();client.load("fixture-jwt","fixture-device");assert(client.view().games[0].supportsPersistence==supported);
  assert(mock.catalogBody.find("GfnSubscriptionFeatureValue")!=std::string::npos);
  for(bool enabled:{false,true}){StreamSettings settings;settings.persist_game_settings=enabled;client.launch("fixture-jwt","fixture-device",1,settings);auto* body=cJSON_Parse(mock.body.c_str());const auto* data=cJSON_GetObjectItemCaseSensitive(body,"sessionRequestData");assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(data,"accountLinked")));assert(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(data,"enablePersistingInGameSettings"))==(enabled&&supported));cJSON_Delete(body);assert(client.stop("fixture-jwt","fixture-device"));}
 }
 for(const char* id:{"0","2147483648","99999999999999999999999999999999999999999","-42","2147483647"}) {
  const auto catalog=std::string(R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[{"title":"ID fixture","variants":[{"id":")")+id+R"(","appStore":"STEAM"}]}]}}})";
  mock.catalog=catalog.c_str();client.load("fixture-jwt","fixture-device");const auto posts=mock.posts,nettests=mock.nettests;client.launch("fixture-jwt","fixture-device",1);
  if(!std::strcmp(id,"2147483647")){assert(mock.posts==posts+1&&*client.session().id);assert(client.stop("fixture-jwt","fixture-device"));}
  else assert(mock.posts==posts&&mock.nettests==nettests&&client.view().launchError);
 }
}
static void conflictTests() {
 for(const std::string& status:{std::string(R"({"statusCode":11})"),std::string(R"({"statusCode":4,"statusDescription":"session_limit"})"),std::string(R"({"statusCode":4,"unifiedErrorCode":"0x4af1201e"})"),std::string(R"({"statusCode":4,"unifiedErrorCode":)")+std::to_string(0x4af1201e)+"}"}) {
  Mock mock;const auto seat=existingSeat(),created=std::string("{\"requestStatus\":")+status+",\"otherUserSessions\":["+seat+"]}",lookup=envelope(seat);mock.created=created.c_str();mock.createStatus=403;mock.lookup=lookup.c_str();Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");client.launch("fixture-jwt","fixture-device",1);
  assert(client.view().sessionConflict&&!*client.session().id&&mock.attempts==1&&mock.puts==0&&mock.deletes==0);
  client.dismissLaunchError();client.launch("fixture-jwt","fixture-device",2);assert(mock.attempts==1);
  assert(client.recover("fixture-jwt","fixture-device",3,StreamSettings{})==RecoveryResult::pending&&mock.lists==0&&mock.puts==1&&mock.attempts==1&&mock.deletes==0);
  assert(client.stop("fixture-jwt","fixture-device"));
 }
 {
  Mock mock;auto seat=existingSeat();seat.replace(seat.find("\"appId\":\"42\""),12,"\"appId\":\"43\"");const auto created=std::string(R"({"requestStatus":{"statusCode":11},"otherUserSessions":[)")+seat+"]}";mock.created=created.c_str();Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");client.launch("fixture-jwt","fixture-device",1);
  assert(client.recover("fixture-jwt","fixture-device",2,StreamSettings{})==RecoveryResult::conflict&&mock.puts==0&&mock.deletes==0&&!*client.session().id);
  assert(!std::strcmp(client.conflictInfo(),"requested=42 sessions=1 apps=43"));
  assert(client.recover("fixture-jwt","fixture-device",32,StreamSettings{})==RecoveryResult::none&&mock.lists==1&&mock.attempts==1);
 }
 {
  Mock mock;mock.createStatus=401;mock.created=R"({"requestStatus":{"statusCode":11}})";Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");client.launch("fixture-jwt","fixture-device",1);assert(!client.view().sessionConflict&&client.view().launchError&&!client.view().notEntitled&&!*client.session().id);
 }
 {
  // Cloud storage unavailable (live: 500 code 89): said plainly, nothing held, and the next launch checks for a session first.
  Mock mock;mock.createStatus=500;mock.created=R"({"requestStatus":{"statusCode":89,"statusDescription":"USER_STORAGE_NOT_AVAILABLE CA8C3011","unifiedErrorCode":-896782319},"session":{"sessionId":"refused-seat","status":1,"errorCode":1}})";
  Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");client.launch("fixture-jwt","fixture-device",1);
  assert(client.view().launchError&&!client.view().notEntitled&&!std::strcmp(client.view().message,"NVIDIA cloud storage is temporarily unavailable (code 89)"));
  assert(!*client.session().id&&client.recoveryRequired());
  // A report keeps CloudMatch's own error, and only while that message is the one shown.
  assert(!std::strcmp(client.view().reportMessage(),"HTTP 500 code 89 / USER_STORAGE_NOT_AVAILABLE CA8C3011 / unified -896782319 / session 1"));
  assert(client.recover("fixture-jwt","fixture-device",2,StreamSettings{})==RecoveryResult::none);
  mock.created=R"({"requestStatus":{"statusCode":4,"statusDescription":"INTERNAL_ERROR_STATUS"}})";client.launch("fixture-jwt","fixture-device",3);
  assert(std::strstr(client.view().message,"INTERNAL_ERROR_STATUS")&&!std::strcmp(client.view().reportMessage(),client.view().message));
 }
 {
  // Limited mode (live: 500 code 81): the same, a plain message and CloudMatch's own error in the report.
  Mock mock;mock.createStatus=500;mock.created=R"({"requestStatus":{"statusCode":81,"statusDescription":"STREAMING_NOT_ALLOWED_IN_LIMITED_MODE 8A91000D","unifiedErrorCode":-1970208755},"session":{"sessionId":"","status":0,"errorCode":0}})";
  Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");client.launch("fixture-jwt","fixture-device",1);
  assert(client.view().launchError&&!client.view().notEntitled&&!client.view().sessionConflict&&!*client.session().id&&client.recoveryRequired());
  assert(!std::strcmp(client.view().message,"GeForce NOW is in limited mode: NVIDIA refused streaming (code 81)"));
  assert(!std::strcmp(client.view().reportMessage(),"HTTP 500 code 81 / STREAMING_NOT_ALLOWED_IN_LIMITED_MODE 8A91000D / unified -1970208755 / session 0"));
 }
 {
  // NVIDIA's entitlement refusal (statusCode 18) is flagged so the UI can explain it; the raw code stays in the message.
  Mock mock;mock.createStatus=403;mock.created=R"({"requestStatus":{"statusCode":18,"statusDescription":"ENTITLEMENT_FAILURE_STATUS 8A910006","unifiedErrorCode":-1970208762},"session":{"sessionId":"","status":0,"errorCode":0}})";
  Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");client.launch("fixture-jwt","fixture-device",0);
  assert(client.view().launchError&&client.view().notEntitled&&!client.view().sessionConflict&&!*client.session().id);
  assert(std::strstr(client.view().message,"code 18")&&std::strstr(client.view().message,"ENTITLEMENT_FAILURE_STATUS")&&!std::strcmp(client.view().current.store,"XBOX"));
  client.dismissLaunchError();assert(!client.view().launchError&&!client.view().notEntitled);
  mock.created=R"({"requestStatus":{"statusCode":4,"statusDescription":"INTERNAL_ERROR_STATUS"}})";mock.createStatus=500;
  client.launch("fixture-jwt","fixture-device",0);assert(client.view().launchError&&!client.view().notEntitled);
  // Another entitlement-service failure is not an ownership refusal: it stays reportable.
  client.dismissLaunchError();mock.created=R"({"requestStatus":{"statusCode":180,"statusDescription":"ENTITLEMENT_SERVICE_UNAVAILABLE"}})";mock.createStatus=503;
  client.launch("fixture-jwt","fixture-device",0);assert(client.view().launchError&&!client.view().notEntitled);
 }
}
static void retainedProfileTests() {
 for(int retainedKind:{0,1,2}) {
  Mock mock;auto* root=cJSON_Parse(existingSeat().c_str());auto* data=cJSON_GetObjectItemCaseSensitive(root,"sessionRequestData");cJSON_DeleteItemFromObjectCaseSensitive(data,"requestedStreamingFeatures");cJSON_DeleteItemFromObjectCaseSensitive(data,"clientRequestMonitorSettings");cJSON_DeleteItemFromObjectCaseSensitive(data,"sdrHdrMode");cJSON_DeleteItemFromObjectCaseSensitive(data,"metaData");char* encoded=cJSON_PrintUnformatted(root);const std::string seat=encoded;cJSON_free(encoded);cJSON_Delete(root);
  const auto listed=remoteList(seat),lookup=envelope(seat);mock.remote=listed.c_str();mock.lookup=lookup.c_str();Session saved;std::snprintf(saved.id,sizeof(saved.id),"%s",retainedKind==2?"different-id":"fixture-id");saved.settings=settingsFor(StreamProfile::smooth);saved.settings.bitrate_kbps=17000;
  Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");
  assert(client.recover("fixture-jwt","fixture-device",1,StreamSettings{},2,retainedKind?&saved:nullptr)==(retainedKind==1?RecoveryResult::pending:RecoveryResult::failed));
  if(retainedKind==1)assert(client.session().settings.width==1280&&client.session().settings.height==720&&client.session().settings.fps==60&&client.session().settings.bitrate_kbps==17000&&mock.puts==1&&client.session().signalingReconnect);
  else assert(mock.puts==0);
  assert(mock.deletes==0&&mock.posts==0);assert(client.stop("fixture-jwt","fixture-device"));
 }
 {
  Mock mock;auto* root=cJSON_Parse(existingSeat().c_str());auto* data=cJSON_GetObjectItemCaseSensitive(root,"sessionRequestData");auto* features=cJSON_GetObjectItemCaseSensitive(data,"requestedStreamingFeatures");cJSON_ReplaceItemInObjectCaseSensitive(features,"codec",cJSON_CreateNumber(2));cJSON_ReplaceItemInObjectCaseSensitive(features,"bitDepth",cJSON_CreateNumber(1));cJSON_AddNumberToObject(root,"sdrHdrMode",0);char* encoded=cJSON_PrintUnformatted(root);const std::string seat=encoded;cJSON_free(encoded);cJSON_Delete(root);
  const auto listed=remoteList(seat),lookup=envelope(seat);mock.remote=listed.c_str();mock.lookup=lookup.c_str();Session saved;std::strcpy(saved.id,"fixture-id");saved.settings=settingsFor(StreamProfile::native_hdr120);saved.audioChannels=8;
  Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");assert(client.recover("fixture-jwt","fixture-device",1,StreamSettings{},8,&saved)==RecoveryResult::pending);
  assert(client.session().settings.mode==VideoMode::hevcMain10SdrHardware&&client.session().settings.width==1280&&client.session().settings.fps==60&&client.session().settings.bitrate_kbps==12000&&client.session().audioChannels==2);
  assert(saved.settings.hdr());assert(client.stop("fixture-jwt","fixture-device"));
 }
}
static void acceptedProfileTests() {
 {
  // OPN-MCU6TY: a 4K HEVC HDR request on the FREE plan; the seat grants 1080p60 at 8 bits and names no
  // codec, while the echoed monitor still asks for HDR. The stream takes H.264 SDR, not a refusal.
  Mock mock;mock.created=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-id","status":1,"sessionRequestData":{"sdrHdrMode":0,"clientRequestMonitorSettings":[{"widthInPixels":3840,"heightInPixels":2160,"framesPerSecond":120,"sdrHdrMode":1}]},"monitorSettings":[{"widthInPixels":1920,"heightInPixels":1080,"framesPerSecond":60,"sdrHdrMode":0}],"finalizedStreamingFeatures":{"bitDepth":0,"chromaFormat":0,"trueHdr":false}}})";
  Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");client.launch("fixture-jwt","fixture-device",1,settingsFor(StreamProfile::native_hdr120));
  assert(client.view().state==CloudState::queued&&client.session().settings.mode==VideoMode::h264Hardware&&!client.session().settings.hdr());
  assert(client.session().settings.width==1920&&client.session().settings.height==1080&&client.session().settings.fps==60);
  // Every later poll echoes the same HDR monitor while the session already holds H.264: it stays H.264 SDR.
  const std::string seat=R"("sessionRequestData":{"sdrHdrMode":0,"clientRequestMonitorSettings":[{"widthInPixels":3840,"heightInPixels":2160,"framesPerSecond":120,"sdrHdrMode":1}]},"monitorSettings":[{"widthInPixels":1920,"heightInPixels":1080,"framesPerSecond":60,"sdrHdrMode":0}],"finalizedStreamingFeatures":{"bitDepth":0,"chromaFormat":0,"trueHdr":false}}})";
  const std::string queued=R"({"requestStatus":{"statusCode":1},"session":{"status":1,)"+seat,ready=R"({"requestStatus":{"statusCode":1},"session":{"status":2,"signalingUrl":"wss://test.geforcenow.com/nvst/",)"+seat;
  mock.poll=queued.c_str();client.tick("fixture-jwt","fixture-device",4);
  assert(client.view().state==CloudState::queued&&client.session().settings.mode==VideoMode::h264Hardware&&!client.session().settings.hdr());
  mock.poll=ready.c_str();client.tick("fixture-jwt","fixture-device",8);
  assert(client.view().state==CloudState::ready&&client.session().settings.mode==VideoMode::h264Hardware&&!client.session().settings.hdr());
  assert(client.session().settings.width==1920&&client.session().settings.height==1080&&client.session().settings.fps==60);
  assert(client.stop("fixture-jwt","fixture-device"));
  // A seat that names HEVC at 8 bits is still refused: this PS5 decodes HEVC only as Main10.
  Mock named;named.created=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-id","status":1,"sdrHdrMode":0,"monitorSettings":[{"widthInPixels":1920,"heightInPixels":1080,"framesPerSecond":60}],"finalizedStreamingFeatures":{"codec":2,"bitDepth":0,"chromaFormat":0}}})";
  Cloud refused(request,&named);refused.load("fixture-jwt","fixture-device");refused.launch("fixture-jwt","fixture-device",1,settingsFor(StreamProfile::native_hdr120));
  assert(refused.view().state==CloudState::failed&&!std::strcmp(refused.view().message,"Cloud service accepted an unsupported video profile"));
  assert(refused.stop("fixture-jwt","fixture-device"));
 }
 {
  Mock mock;mock.created=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-id","status":1,"sdrHdrMode":0,"monitorSettings":[{"widthInPixels":1920,"heightInPixels":1080,"framesPerSecond":60}],"finalizedStreamingFeatures":{"codec":1,"bitDepth":0,"chromaFormat":0}}})";
  Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");client.launch("fixture-jwt","fixture-device",1,settingsFor(StreamProfile::native_hdr120));
  assert(client.view().state==CloudState::queued&&client.session().settings.mode==VideoMode::h264Hardware&&!client.session().settings.hdr());
  assert(client.session().settings.width==1920&&client.session().settings.height==1080&&client.session().settings.fps==60);
  mock.poll=R"({"requestStatus":{"statusCode":1},"session":{"status":2,"signalingUrl":"wss://test.geforcenow.com/nvst/","negotiatedStreamProfile":{"resolution":"1280x720","width":1280,"height":720,"fps":60,"codec":"hevc","colorQuality":"10bit_420","bitDepth":10,"chromaFormat":0,"enableHdr":false}}})";
  client.tick("fixture-jwt","fixture-device",4);
  assert(client.view().state==CloudState::ready&&client.session().settings.mode==VideoMode::hevcMain10SdrHardware&&client.session().settings.width==1280&&client.session().settings.height==720);
  assert(client.stop("fixture-jwt","fixture-device"));
 }
 for(const char* invalid:{R"(,"sdrHdrMode":"bad")",R"(,"sdrHdrMode":2)",R"(,"finalizedStreamingFeatures":{"sdrHdrMode":"1x"})",R"(,"finalizedStreamingFeatures":{"sdrHdrMode":2})",R"(,"negotiatedStreamProfile":{"enableHdr":2})",R"(,"negotiatedStreamProfile":{"enableHdr":"false"})",R"(,"negotiatedStreamProfile":{"codec":"AV1"})",R"(,"finalizedStreamingFeatures":{"codec":99},"negotiatedStreamProfile":{"codec":"H264"})",R"(,"finalizedStreamingFeatures":{"bitDepth":99},"negotiatedStreamProfile":{"colorQuality":"8bit_420"})",R"(,"negotiatedStreamProfile":{"resolution":"1920xbad"})",R"(,"negotiatedStreamProfile":{"resolution":"1280x720","width":1920})",R"(,"negotiatedStreamProfile":{"colorQuality":"10bit_444"})",R"(,"negotiatedStreamProfile":{"fps":60.5})",R"(,"negotiatedStreamProfile":{"chromaFormat":1})"}) {
  Mock mock;const auto original=existingSeat(1);const auto seat=original.substr(0,original.size()-1)+invalid+"}",created=envelope(seat),listed=remoteList(seat);
  mock.created=created.c_str();Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");client.launch("fixture-jwt","fixture-device",1);
  assert(client.view().state==CloudState::failed&&*client.session().id&&mock.deletes==0);assert(client.stop("fixture-jwt","fixture-device"));
  mock.remote=listed.c_str();mock.lookup=created.c_str();Session saved;std::strcpy(saved.id,"fixture-id");saved.settings=settingsFor(StreamProfile::smooth);
  assert(client.recover("fixture-jwt","fixture-device",2,StreamSettings{},2,&saved)==RecoveryResult::failed);
  assert(client.session().recovered&&*client.session().id&&mock.puts==0&&mock.deletes==1);assert(client.stop("fixture-jwt","fixture-device"));
 }
 {
  Mock mock;auto* root=cJSON_Parse(existingSeat().c_str());auto* data=cJSON_GetObjectItemCaseSensitive(root,"sessionRequestData");cJSON_DeleteItemFromObjectCaseSensitive(data,"clientRequestMonitorSettings");cJSON_DeleteItemFromObjectCaseSensitive(data,"requestedStreamingFeatures");cJSON_DeleteItemFromObjectCaseSensitive(data,"sdrHdrMode");auto* normalized=cJSON_AddObjectToObject(root,"negotiatedStreamProfile");cJSON_AddStringToObject(normalized,"resolution","1280x720");cJSON_AddNumberToObject(normalized,"fps",60);cJSON_AddStringToObject(normalized,"codec","H264");cJSON_AddStringToObject(normalized,"colorQuality","8bit_420");cJSON_AddBoolToObject(normalized,"enableHdr",false);char* encoded=cJSON_PrintUnformatted(root);const std::string seat=encoded;cJSON_free(encoded);cJSON_Delete(root);
  const auto listed=remoteList(seat),lookup=envelope(seat);mock.remote=listed.c_str();mock.lookup=lookup.c_str();Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");assert(client.recover("fixture-jwt","fixture-device",1,StreamSettings{})==RecoveryResult::pending);
  assert(client.session().settings.width==1280&&client.session().settings.height==720&&client.session().settings.fps==60&&client.session().settings.codec()==VideoCodec::h264);assert(client.stop("fixture-jwt","fixture-device"));
 }
 for(bool matches:{false,true}) {
  Mock mock;const auto seat=existingSeat(),listed=remoteList(seat),lookup=envelope(seat);mock.remote=listed.c_str();mock.lookup=lookup.c_str();Session saved;std::strcpy(saved.id,matches?"fixture-id":"different-id");Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");
  assert(client.recover("fixture-jwt","fixture-device",1,StreamSettings{},2,&saved,false)==(matches?RecoveryResult::failed:RecoveryResult::pending));
  assert(mock.puts==static_cast<unsigned>(!matches)&&*client.session().id&&client.session().recovered&&mock.deletes==0);
  // A seat this console never saved is not its own reconnect.
  assert(!client.session().signalingReconnect);assert(client.stop("fixture-jwt","fixture-device"));
 }
 for(long status:{200L,500L,503L}) {
  Mock mock;mock.created="{}";mock.createStatus=status;Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");client.launch("fixture-jwt","fixture-device",1);assert(client.recoveryRequired()&&!*client.session().id);client.dismissLaunchError();client.launch("fixture-jwt","fixture-device",2);assert(mock.attempts==1);
  assert(client.recover("fixture-jwt","fixture-device",3,StreamSettings{})==RecoveryResult::none&&!client.recoveryRequired());
 }
}
static void recoveryTests() {
 for(bool missingApp:{false,true}) {
  Mock mock;const auto seat=existingSeat();
  auto* root=cJSON_Parse(seat.c_str());assert(root);
  if(missingApp)cJSON_DeleteItemFromObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(root,"sessionRequestData"),"appId");
  char* encoded=cJSON_PrintUnformatted(root);assert(encoded);const auto listed=remoteList(encoded);cJSON_free(encoded);cJSON_Delete(root);
  const auto lookup=envelope(seat);mock.remote=listed.c_str();mock.lookup=lookup.c_str();
  Cloud client(request,&mock,trust);client.load("fixture-jwt","fixture-device");
  Game requested=client.view().games[0];std::strcpy(requested.id,"0042");
  assert(client.recover("fixture-jwt","fixture-device",1,StreamSettings{},2,nullptr,true,&requested)==(missingApp?RecoveryResult::conflict:RecoveryResult::pending));
  assert(!mock.posts&&!mock.deletes&&mock.puts==static_cast<unsigned>(!missingApp));
  if(missingApp)assert(!std::strcmp(client.conflictInfo(),"requested=42 sessions=1 apps=missing"));
  else assert(client.stop("fixture-jwt","fixture-device"));
 }
 {
  Mock mock;mock.created="{}";mock.createStatus=500;
  const auto seat=existingSeat(),listed=remoteList(seat),lookup=envelope(seat);
  mock.remote=listed.c_str();mock.lookup=lookup.c_str();Cloud client(request,&mock,trust);
  client.load("fixture-jwt","fixture-device");client.launch("fixture-jwt","fixture-device",1);
  assert(client.recoveryRequired()&&!client.view().sessionConflict&&mock.posts==1);
  client.dismissLaunchError();
  const Game other=client.view().games[1];
  assert(client.recover("fixture-jwt","fixture-device",2,StreamSettings{},2,nullptr,true,&other)==RecoveryResult::conflict);
  assert(!mock.puts&&!mock.deletes&&mock.posts==1&&!*client.session().id&&!std::strcmp(client.view().current.id,"43"));
  assert(!std::strcmp(client.conflictInfo(),"requested=43 sessions=1 apps=42"));
  const Game original=client.view().games[0];
  assert(client.recover("fixture-jwt","fixture-device",3,StreamSettings{},2,nullptr,true,&original)==RecoveryResult::pending);
  assert(mock.puts==1&&!mock.deletes&&mock.posts==1);
  assert(client.stop("fixture-jwt","fixture-device"));
 }
 for(int status:{1,2,3,4,5,6}) {
  Mock mock;const auto seat=existingSeat(status),listed=remoteList(seat),lookup=envelope(seat);
  mock.remote=listed.c_str();mock.lookup=lookup.c_str();Cloud client(request,&mock,trust);
  client.load("fixture-jwt","fixture-device");
  assert(client.recover("fixture-jwt","fixture-device",10,StreamSettings{})==RecoveryResult::pending);
  assert(mock.posts==0&&mock.nettests==0&&mock.deletes==0&&mock.puts==static_cast<unsigned>(status>=2&&status<=5));
  assert(client.session().recovered&&!std::strcmp(client.session().id,"fixture-id"));
  assert(client.session().settings.width==1280&&client.session().settings.height==720&&client.session().settings.fps==60&&client.session().settings.bitrate_kbps==12000);
  assert(client.view().state==CloudState::queued&&!*client.session().signaling);
  assert(!mock.trusted.empty()&&mock.trusted.back()=="https://203.0.113.50/");
  assert(mock.urls.back().starts_with("https://203.0.113.50/v2/session/fixture-id"));
  if(mock.puts) {
   auto* root=cJSON_Parse(mock.putBody.c_str());assert(root);
   assert(cJSON_GetObjectItemCaseSensitive(root,"action")->valueint==2);
   assert(!std::strcmp(cJSON_GetObjectItemCaseSensitive(root,"data")->valuestring,"RESUME"));
   const auto* data=cJSON_GetObjectItemCaseSensitive(root,"sessionRequestData");
   assert(cJSON_GetObjectItemCaseSensitive(data,"appLaunchMode")->valueint==1&&cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(data,"enablePersistingInGameSettings")));
   assert(!std::strcmp(cJSON_GetObjectItemCaseSensitive(data,"deviceHashId")->valuestring,"fixture-device"));
   for(const char* key:{"clientRequestMonitorSettings","requestedStreamingFeatures","codec","maxBitrateKbps","requestedAudioFormat","cmsId"})assert(!cJSON_GetObjectItemCaseSensitive(data,key));
   assert(!std::strcmp(cJSON_GetObjectItemCaseSensitive(data,"clientPlatformName")->valuestring,"browser"));
   cJSON_Delete(root);
  }
  client.launch("fixture-jwt","fixture-device",10);assert(mock.posts==0);
  mock.lookup=nullptr;client.tick("fixture-jwt","fixture-device",10);assert(client.view().state==CloudState::queued);
  client.tick("fixture-jwt","fixture-device",11);assert(client.view().state==CloudState::ready);
  assert(client.stop("fixture-jwt","fixture-device")&&!client.session().recovered);
  assert(mock.deleteUrl=="https://203.0.113.50/v2/session/fixture-id");
 }
 {
  // A recovered seat without a stored clientPlatformName resumes with the browser platform.
  Mock mock;auto seat=existingSeat(4);const std::string stored="\"clientPlatformName\":\"browser\",";seat.erase(seat.find(stored),stored.size());
  const auto listed=remoteList(seat),lookup=envelope(seat);
  mock.remote=listed.c_str();mock.lookup=lookup.c_str();Cloud client(request,&mock,trust);client.load("fixture-jwt","fixture-device");
  assert(client.recover("fixture-jwt","fixture-device",10,StreamSettings{})==RecoveryResult::pending&&mock.puts==1);
  auto* root=cJSON_Parse(mock.putBody.c_str());const auto* data=cJSON_GetObjectItemCaseSensitive(root,"sessionRequestData");
  assert(!std::strcmp(cJSON_GetObjectItemCaseSensitive(data,"clientPlatformName")->valuestring,"browser"));
  cJSON_Delete(root);assert(client.stop("fixture-jwt","fixture-device"));
 }
 for(const char* platform:{"Windows","GFN-PC"}) {
  // A seat created with the old native identity gets no WebRTC offer after RESUME: refuse it, keep it, let Stop end it.
  Mock mock;auto seat=existingSeat(4);const std::string stored="\"clientPlatformName\":\"browser\"";seat.replace(seat.find(stored),stored.size(),std::string("\"clientPlatformName\":\"")+platform+"\"");
  const auto listed=remoteList(seat),lookup=envelope(seat);
  mock.remote=listed.c_str();mock.lookup=lookup.c_str();Cloud client(request,&mock,trust);client.load("fixture-jwt","fixture-device");
  assert(client.recover("fixture-jwt","fixture-device",10,StreamSettings{})==RecoveryResult::failed);
  assert(mock.puts==0&&mock.posts==0&&mock.deletes==0&&std::strstr(client.view().message,"older OpenNOW version"));
  // Nothing tried to end this session yet: the UI must not claim a failed cleanup.
  assert(client.view().state==CloudState::failed&&!client.view().stopFailed&&*client.session().id);
  mock.stopStatus=500;assert(!client.stop("fixture-jwt","fixture-device")&&client.view().stopFailed&&*client.session().id);
  mock.stopStatus=200;assert(client.stop("fixture-jwt","fixture-device")&&!client.view().stopFailed&&mock.deleteUrl=="https://203.0.113.50/v2/session/fixture-id");
 }
 {
  // The stored platform is compared case-insensitively.
  Mock mock;auto seat=existingSeat(4);const std::string stored="\"clientPlatformName\":\"browser\"";seat.replace(seat.find(stored),stored.size(),"\"clientPlatformName\":\"Browser\"");
  const auto listed=remoteList(seat),lookup=envelope(seat);
  mock.remote=listed.c_str();mock.lookup=lookup.c_str();Cloud client(request,&mock,trust);client.load("fixture-jwt","fixture-device");
  assert(client.recover("fixture-jwt","fixture-device",10,StreamSettings{})==RecoveryResult::pending&&mock.puts==1);
  assert(mock.putBody.find("\"clientPlatformName\":\"browser\"")!=std::string::npos);
  assert(client.stop("fixture-jwt","fixture-device"));
 }
 {
  Mock mock;const auto seat=existingSeat(),listed=remoteList(seat);auto* root=cJSON_Parse(seat.c_str());cJSON_DeleteItemFromObjectCaseSensitive(root,"sessionControlInfo");char* encoded=cJSON_PrintUnformatted(root);const auto lookup=envelope(encoded);cJSON_free(encoded);cJSON_Delete(root);
  mock.remote=listed.c_str();mock.lookup=lookup.c_str();mock.seatByUrl["https://203.0.113.50/v2/session/fixture-id"]=R"({"requestStatus":{"statusCode":4}})";
  Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");assert(client.recover("fixture-jwt","fixture-device",1,StreamSettings{})==RecoveryResult::pending);
  assert(mock.urls.back().starts_with("https://test.geforcenow.com/v2/session/fixture-id?")&&mock.puts==1);assert(client.stop("fixture-jwt","fixture-device"));
  mock.seatStatuses["https://203.0.113.50/v2/session/fixture-id"]=401;
  assert(client.recover("fixture-jwt","fixture-device",2,StreamSettings{})==RecoveryResult::failed&&mock.puts==1);
  assert(mock.urls.back()=="https://203.0.113.50/v2/session/fixture-id");
 }
 {
  Mock mock;Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");
  assert(client.recover("fixture-jwt","fixture-device",1,StreamSettings{})==RecoveryResult::none&&mock.posts==0&&mock.lists==1);
  mock.remote="{}";
  assert(client.recover("fixture-jwt","fixture-device",2,StreamSettings{})==RecoveryResult::failed);
  client.dismissLaunchError();client.launch("fixture-jwt","fixture-device",3);assert(mock.posts==0);
  mock.remote=R"({"requestStatus":{"statusCode":1},"sessions":[]})";
  assert(client.recover("fixture-jwt","fixture-device",4,StreamSettings{})==RecoveryResult::none);
  client.launch("fixture-jwt","fixture-device",5);assert(mock.posts==1);assert(client.stop("fixture-jwt","fixture-device"));
 }
 {
  Mock mock;Cloud client(request,&mock,trust);client.load("fixture-jwt","fixture-device");
  mock.serverInfo=R"({"requestStatus":{"statusCode":1},"metaData":[{"key":"local-region","value":"west"},{"key":"gfn-regions","value":"west, east"},{"key":"west","value":"https://west.geforcenow.com/"},{"key":"east","value":"https://east.geforcenow.com/"}]})";
  const auto seat=existingSeat(),listed=remoteList(seat),lookup=envelope(seat);
  mock.listsByUrl["https://east.geforcenow.com/v2/session"]=listed.c_str();mock.lookup=lookup.c_str();
  mock.listStatuses["https://west.geforcenow.com/v2/session"]=503;
  assert(client.recover("fixture-jwt","fixture-device",1,StreamSettings{})==RecoveryResult::pending);
  assert(mock.lists==3&&mock.puts==1&&mock.posts==0);assert(client.stop("fixture-jwt","fixture-device"));
  mock.listsByUrl.clear();mock.lookup=nullptr;
  assert(client.recover("fixture-jwt","fixture-device",2,StreamSettings{})==RecoveryResult::failed&&mock.posts==0);
 }
 {
  Mock mock;const auto seat=existingSeat(),listed=remoteList(seat+","+seat);mock.remote=listed.c_str();
  const auto lookup=envelope(seat);mock.lookup=lookup.c_str();Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");
  assert(client.recover("fixture-jwt","fixture-device",1,StreamSettings{})==RecoveryResult::pending&&mock.puts==1);
  assert(client.stop("fixture-jwt","fixture-device"));
  std::string other=seat;other.replace(other.find("fixture-id"),10,"different-id");const auto multiple=remoteList(seat+","+other);mock.remote=multiple.c_str();
  assert(client.recover("fixture-jwt","fixture-device",2,StreamSettings{})==RecoveryResult::conflict&&mock.deletes==1&&mock.puts==1);
  assert(!std::strcmp(client.conflictInfo(),"requested=none sessions=2 apps=42,42"));
  client.dismissLaunchError();client.launch("fixture-jwt","fixture-device",3);assert(mock.posts==0);
 }
 {
  // Conflict diagnostics: the app the seat lookup returns when it is the one that differs, and a bounded list.
  Mock mock;const auto seat=existingSeat(),listed=remoteList(seat);auto changed=seat;changed.replace(changed.find("\"appId\":\"42\""),12,"\"appId\":\"77\"");
  const auto lookup=envelope(changed);mock.remote=listed.c_str();mock.lookup=lookup.c_str();
  Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");const Game requested=client.view().games[0];
  const auto conflict=[&](std::uint64_t now,const char* info){
   assert(client.recover("fixture-jwt","fixture-device",now,StreamSettings{},2,nullptr,true,&requested)==RecoveryResult::conflict);
   return !std::strcmp(client.conflictInfo(),info);
  };
  assert(conflict(1,"requested=42 sessions=1 apps=77"));
  const auto many=[&](unsigned count){std::string seats;for(unsigned i=0;i<count;++i)seats+=(i?",":"")+std::string(R"({"status":2,"sessionId":"seat-)")+std::to_string(i)+R"(","sessionRequestData":{"appId":"2147483647"}})";return remoteList(seats);};
  const auto full=many(32),over=many(40);
  mock.remote=full.c_str();assert(conflict(2,"requested=42 sessions=32 apps=2147483647,2147483647,2147483647,2147483647,+28"));
  mock.remote=over.c_str();assert(conflict(3,"requested=42 sessions=33 apps=unknown"));
 }
 for(const char* replacement:{"native","profile","dimensions","audio"}) {
  Mock mock;auto* root=cJSON_Parse(existingSeat().c_str());auto* data=cJSON_GetObjectItemCaseSensitive(root,"sessionRequestData");auto* features=cJSON_GetObjectItemCaseSensitive(data,"requestedStreamingFeatures");
  if(!std::strcmp(replacement,"native"))cJSON_ReplaceItemInObjectCaseSensitive(data,"secureRTSPSupported",cJSON_CreateBool(true));
  if(!std::strcmp(replacement,"profile"))cJSON_ReplaceItemInObjectCaseSensitive(features,"codec",cJSON_CreateNumber(3));
  if(!std::strcmp(replacement,"audio"))cJSON_ReplaceItemInObjectCaseSensitive(features,"audioChannelCount",cJSON_CreateNumber(8));
  if(!std::strcmp(replacement,"dimensions"))cJSON_ReplaceItemInObjectCaseSensitive(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(data,"clientRequestMonitorSettings"),0),"widthInPixels",cJSON_CreateNumber(7680));
  char* encoded=cJSON_PrintUnformatted(root);const std::string seat=encoded; cJSON_free(encoded);cJSON_Delete(root);
  const auto listed=remoteList(seat),lookup=envelope(seat);mock.remote=listed.c_str();mock.lookup=lookup.c_str();Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");
  assert(client.recover("fixture-jwt","fixture-device",1,StreamSettings{})==RecoveryResult::failed);
  assert(client.session().recovered&&*client.session().id&&mock.puts==0&&mock.posts==0&&mock.deletes==0);
  assert(client.stop("fixture-jwt","fixture-device")&&mock.deletes==1);
 }
 for(long http:{200L,409L,401L,403L}) {
  Mock mock;const auto seat=existingSeat(),listed=remoteList(seat),lookup=envelope(seat);mock.remote=listed.c_str();mock.lookup=lookup.c_str();
  mock.putStatus=http;mock.putResponse=R"({"requestStatus":{"statusCode":"34","statusDescription":"SESSION_NOT_PAUSED"}})";
  Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");
  assert(client.recover("fixture-jwt","fixture-device",1,StreamSettings{})==(http==401||http==403?RecoveryResult::failed:RecoveryResult::pending));
  assert(mock.posts==0&&mock.deletes==0&&client.session().recovered);assert(client.stop("fixture-jwt","fixture-device"));
 }
 {
  Mock mock;const auto seat=existingSeat(6),listed=remoteList(seat),lookup=envelope(seat);mock.remote=listed.c_str();mock.lookup=lookup.c_str();Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");
  assert(client.recover("fixture-jwt","fixture-device",1,StreamSettings{})==RecoveryResult::pending);
  mock.lookup=nullptr;client.tick("fixture-jwt","fixture-device",91);
  assert(client.view().state==CloudState::failed&&client.session().recovered&&mock.deletes==0&&mock.posts==0);
  assert(client.stop("fixture-jwt","fixture-device"));
 }
}
// A seat created by the classic engine (native identity, no GSStreamerType=WebRTC).
static std::string classicSeat(int status=4) {
 auto* root=cJSON_Parse(existingSeat(status).c_str());auto* data=cJSON_GetObjectItemCaseSensitive(root,"sessionRequestData");
 cJSON_ReplaceItemInObjectCaseSensitive(data,"clientPlatformName",cJSON_CreateString("Windows"));cJSON_ReplaceItemInObjectCaseSensitive(data,"streamerVersion",cJSON_CreateString("14"));
 cJSON_ReplaceItemInObjectCaseSensitive(data,"secureRTSPSupported",cJSON_CreateTrue());cJSON_ReplaceItemInObjectCaseSensitive(data,"metaData",cJSON_CreateArray());
 cJSON_DeleteItemFromObjectCaseSensitive(root,"signalingUrl");
 char* encoded=cJSON_PrintUnformatted(root);std::string seat=encoded;cJSON_free(encoded);cJSON_Delete(root);return seat;
}
static void classicRecoveryTests() {
 // Only a retained classic record with the same ID makes a native seat resumable; anything else keeps the refusal.
 for(int kind:{0,1,2,3}) {
  Mock mock;const auto seat=classicSeat(),listed=remoteList(seat),lookup=envelope(seat);mock.remote=listed.c_str();mock.lookup=lookup.c_str();
  Session saved;std::strcpy(saved.id,kind==3?"different-id":"fixture-id");saved.settings=settingsFor(StreamProfile::native_hdr120);saved.classic=kind!=2;
  Cloud client(request,&mock,trust);client.load("fixture-jwt","fixture-device");
  assert(client.recover("fixture-jwt","fixture-device",1,StreamSettings{},2,kind?&saved:nullptr)==(kind==1?RecoveryResult::pending:RecoveryResult::failed));
  assert(mock.posts==0&&mock.deletes==0);
  if(kind!=1){assert(mock.puts==0&&std::strstr(client.view().message,"unsupported transport")&&!client.session().classic);assert(client.stop("fixture-jwt","fixture-device"));continue;}
  // Cloud sends no RESUME for a classic seat: classic::resume sends it with the full native create body.
  assert(mock.puts==0&&client.session().classic&&client.session().recovered&&!client.session().signalingReconnect);
  assert(client.session().settings==saved.settings&&client.session().audioChannels==2&&client.view().state==CloudState::queued);
  assert(!std::strcmp(client.controlBase(),"https://203.0.113.50/"));
  // tick() never polls a classic seat (the classic engine does); launches stay blocked by the session.
  const auto requests=mock.urls.size();client.tick("fixture-jwt","fixture-device",100);client.launch("fixture-jwt","fixture-device",100);
  assert(mock.urls.size()==requests&&client.view().state==CloudState::queued&&mock.posts==0);
  // Released by the classic engine: forgotten locally, back to the catalog, no DELETE from Cloud.
  client.classicEnded(true);
  assert(!*client.session().id&&!client.session().classic&&!client.recoveryRequired()&&client.view().state==CloudState::catalog&&mock.deletes==0);
 }
 {
  // Still held (the classic DELETE failed): kept, failed, recovery required; Stop deletes it on the control origin.
  Mock mock;const auto seat=classicSeat(2),listed=remoteList(seat),lookup=envelope(seat);mock.remote=listed.c_str();mock.lookup=lookup.c_str();
  Session saved;std::strcpy(saved.id,"fixture-id");saved.settings=settingsFor(StreamProfile::native_4k120);saved.classic=true;
  Cloud client(request,&mock,trust);client.load("fixture-jwt","fixture-device");
  assert(client.recover("fixture-jwt","fixture-device",1,StreamSettings{},2,&saved)==RecoveryResult::pending&&mock.puts==0);
  client.classicEnded(false);
  assert(*client.session().id&&client.session().classic&&client.recoveryRequired()&&client.view().state==CloudState::failed&&std::strstr(client.view().message,"not released"));
  assert(client.stop("fixture-jwt","fixture-device")&&mock.deleteUrl=="https://203.0.113.50/v2/session/fixture-id"&&!client.session().classic);
  // classicEnded has no effect on a WebRTC session.
  client.classicEnded(true);assert(client.view().state==CloudState::catalog);
 }
 for(unsigned channels:{6u,8u}) {
  // Surround: the recorded channel count is kept for classic::resume (its RESUME carries createBody's audio format).
  Mock mock;const auto seat=classicSeat(),listed=remoteList(seat),lookup=envelope(seat);mock.remote=listed.c_str();mock.lookup=lookup.c_str();
  Session saved;std::strcpy(saved.id,"fixture-id");saved.settings=settingsFor(StreamProfile::native_4k120);saved.audioChannels=channels;saved.classic=true;
  Cloud client(request,&mock,trust);client.load("fixture-jwt","fixture-device");
  assert(client.recover("fixture-jwt","fixture-device",1,StreamSettings{},channels,&saved)==RecoveryResult::pending&&client.session().audioChannels==channels&&mock.puts==0);
  assert(client.stop("fixture-jwt","fixture-device"));
 }
 for(int status:{1,6}) {
  // Queued or still setting up: nothing to resume yet, the classic engine polls it.
  Mock mock;const auto seat=classicSeat(status),listed=remoteList(seat),lookup=envelope(seat);mock.remote=listed.c_str();mock.lookup=lookup.c_str();
  Session saved;std::strcpy(saved.id,"fixture-id");saved.settings=settingsFor(StreamProfile::native_4k120);saved.classic=true;
  Cloud client(request,&mock,trust);client.load("fixture-jwt","fixture-device");
  assert(client.recover("fixture-jwt","fixture-device",1,StreamSettings{},2,&saved)==RecoveryResult::pending&&mock.puts==0&&client.session().classic);
  assert(client.stop("fixture-jwt","fixture-device"));
 }
 {
  // A WebRTC seat with a stale classic flag stays a WebRTC resume.
  Mock mock;const auto seat=existingSeat(),listed=remoteList(seat),lookup=envelope(seat);mock.remote=listed.c_str();mock.lookup=lookup.c_str();
  Session saved;std::strcpy(saved.id,"fixture-id");saved.settings=settingsFor(StreamProfile::smooth);saved.classic=true;
  Cloud client(request,&mock,trust);client.load("fixture-jwt","fixture-device");
  assert(client.recover("fixture-jwt","fixture-device",1,StreamSettings{},2,&saved)==RecoveryResult::pending&&!client.session().classic);
  assert(mock.putBody.find("\"clientPlatformName\":\"browser\"")!=std::string::npos&&mock.putBody.find("WebRTC")!=std::string::npos);
  assert(client.stop("fixture-jwt","fixture-device"));
 }
}
static void progressAndCleanupTests() {
 Mock mock;Cloud client(request,&mock,trust);client.load("fixture-jwt","fixture-device");
 for(int step:{0,1,2,3,4,5,6,99,-1}) {
  client.launch("fixture-jwt","fixture-device",1);
  const auto fixture=std::string(R"({"requestStatus":{"statusCode":"1"},"session":{"status":"1","seatSetupInfo":{"seatSetupStep":)")+std::to_string(step)+R"(,"queuePosition":"5"}}})";
  mock.poll=fixture.c_str();client.tick("fixture-jwt","fixture-device",4);
  assert(client.view().state==CloudState::queued&&client.view().queuePosition==5&&client.view().setupStep==(step>=0&&step<=6?step:-1));
  if(step==5)assert(std::strstr(client.view().message,"Cleaning"));else if(step==6)assert(std::strstr(client.view().message,"storage"));else assert(std::strstr(client.view().message,"queue position 5"));
  assert(client.stop("fixture-jwt","fixture-device"));
 }
 for(const char* body:{R"({"queuePosition":"7","seatSetupInfo":{"queuePosition":3}})",R"({"sessionProgress":{"queuePosition":"7"}})",R"({"progressInfo":{"queuePosition":7}})"}) {
  client.launch("fixture-jwt","fixture-device",1);auto* seat=cJSON_Parse(body);cJSON_AddStringToObject(seat,"status","1");char* encoded=cJSON_PrintUnformatted(seat);const auto fixture=envelope(encoded);cJSON_free(encoded);cJSON_Delete(seat);
  mock.poll=fixture.c_str();client.tick("fixture-jwt","fixture-device",4);assert(client.view().queuePosition==7);assert(client.stop("fixture-jwt","fixture-device"));
 }
 for(const char* value:{"0","-5","1.5","true","\"1x\"","2147483648"}) {
  client.launch("fixture-jwt","fixture-device",1);const auto fixture=std::string(R"({"requestStatus":{"statusCode":1},"session":{"status":1,"queuePosition":)")+value+R"(,"seatSetupInfo":{"seatSetupStep":99}}})";
  mock.poll=fixture.c_str();client.tick("fixture-jwt","fixture-device",4);assert(client.view().queuePosition==-1&&client.view().setupStep==-1&&std::strstr(client.view().message,"Preparing"));assert(client.stop("fixture-jwt","fixture-device"));
 }
 mock.poll=nullptr;client.launch("fixture-jwt","fixture-device",1);mock.pollStatus=503;
 client.tick("fixture-jwt","fixture-device",4);assert(client.view().state==CloudState::queued);
 client.tick("fixture-jwt","fixture-device",5);assert(client.view().state==CloudState::queued);
 client.tick("fixture-jwt","fixture-device",6);assert(client.view().state==CloudState::failed&&*client.session().id);
 assert(client.stop("fixture-jwt","fixture-device"));mock.pollStatus=200;
 for(const char* body:{"not json",R"({"requestStatus":{"statusCode":"4"}})"}){client.launch("fixture-jwt","fixture-device",1);mock.stopBody=body;assert(!client.stop("fixture-jwt","fixture-device")&&*client.session().id&&client.view().stopFailed);mock.stopBody="{}";assert(client.stop("fixture-jwt","fixture-device"));}
 for(bool missing:{false,true}) {
  client.launch("fixture-jwt","fixture-device",1);const auto deletes=mock.deletes;mock.pollStatus=missing?404:200;mock.poll=R"({"requestStatus":{"statusCode":1},"session":{"status":7}})";
  client.tick("fixture-jwt","fixture-device",4);assert(!*client.session().id&&mock.deletes==deletes);client.dismissLaunchError();assert(client.view().state==CloudState::catalog);mock.pollStatus=200;
 }
 mock.poll=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"foreign-id","status":2}})";client.launch("fixture-jwt","fixture-device",1);client.tick("fixture-jwt","fixture-device",4);assert(client.view().state==CloudState::failed&&!std::strcmp(client.session().id,"fixture-id"));assert(client.stop("fixture-jwt","fixture-device"));
}
static void regionTests() {
 Mock mock;
 mock.serverInfo=R"({"requestStatus":{"statusCode":1,"serverId":"fixture-vpc"},"metaData":[{"key":"local-region","value":"west"},{"key":"gfn-regions","value":"west, east, west, invalid, private"},{"key":"west","value":"https://west.geforcenow.com/"},{"key":"east","value":"https://east.geforcenow.com/"},{"key":"invalid","value":"http://east.geforcenow.com/"},{"key":"private","value":"https://127.0.0.1/"}]})";
 Cloud client(request,&mock,trust);
 client.load("fixture-jwt","fixture-device");
 assert(client.network().count==2&&!*client.network().preferred);
 assert(!std::strcmp(client.network().endpoint,"https://test.geforcenow.com/"));
 assert(!mock.lists&&!mock.posts&&!mock.nettests);
 assert(client.selectRegion("east")&&!*client.network().endpoint);
 assert(client.refreshRegions("fixture-jwt","fixture-device"));
 assert(mock.urls.back()=="https://east.geforcenow.com/v2/serverInfo");
 assert(!std::strcmp(client.network().endpoint,"https://east.geforcenow.com/"));
 assert(mock.trusted.back()=="https://east.geforcenow.com/");
 {
  // Each region is timed once; failures and unknown timings stay unmeasured.
  mock.roundTrips["https://west.geforcenow.com/v2/serverInfo"]=42;mock.roundTrips["https://east.geforcenow.com/v2/serverInfo"]=17;
  assert(client.measureRegions("fixture-jwt","fixture-device")==2&&client.network().latencyMs[0]==42&&client.network().latencyMs[1]==17);
  mock.infoStatuses["https://east.geforcenow.com/v2/serverInfo"]=503;mock.roundTrips["https://west.geforcenow.com/v2/serverInfo"]=0;
  assert(client.measureRegions("fixture-jwt","fixture-device")==0&&!client.network().latencyMs[0]&&!client.network().latencyMs[1]);
  mock.infoStatuses.clear();mock.roundTrips.clear();
  mock.rejectTrust=true;assert(client.measureRegions("fixture-jwt","fixture-device")==0);mock.rejectTrust=false;
  mock.roundTrips["https://east.geforcenow.com/v2/serverInfo"]=17;assert(client.measureRegions("fixture-jwt","fixture-device")==1);
  // Selecting a region rediscovers the list; unchanged regions keep their measurement, moved ones lose it.
  assert(client.selectRegion("west")&&client.refreshRegions("fixture-jwt","fixture-device")&&client.network().latencyMs[1]==17);
  const char* before=mock.serverInfo;std::string moved=before;moved.replace(moved.find("https://east.geforcenow.com/"),28,"https://east2.geforcenow.com/");mock.serverInfo=moved.c_str();
  assert(client.refreshRegions("fixture-jwt","fixture-device")&&!client.network().latencyMs[1]);
  mock.serverInfo=before;assert(client.selectRegion("east")&&client.refreshRegions("fixture-jwt","fixture-device"));mock.roundTrips.clear();
 }
 client.launch("fixture-jwt","fixture-device",1);
 assert(mock.urls.back().starts_with("https://east.geforcenow.com/v2/session?"));
 assert(!client.selectRegion("west")&&!client.refreshRegions("fixture-jwt","fixture-device"));
 assert(!std::strcmp(client.network().preferred,"east"));
 assert(client.stop("fixture-jwt","fixture-device"));
 assert(mock.deleteUrl=="https://east.geforcenow.com/v2/session/fixture-id");
 assert(client.selectRegion("missing"));
 assert(!client.refreshRegions("fixture-jwt","fixture-device")&&*client.network().error&&!*client.network().endpoint);
 const auto posts=mock.posts;
 {  // The classic launch resolves first: its failure leaves the catalog for the WebRTC fallback.
  char origin[512]="stale";
  assert(!client.allocationOrigin("fixture-jwt","fixture-device",origin,sizeof(origin))&&!*origin);
  assert(std::strstr(client.allocationError(),"Selected region is unavailable")&&client.view().state==CloudState::catalog&&!client.view().launchError);
 }
 client.launchEntry(CatalogSource::browse,0,"fixture-jwt","fixture-device",2,StreamSettings{});
 assert(mock.posts==posts&&client.view().launchError); // Never fall back silently from an unavailable manual choice.
 client.dismissLaunchError();
 assert(client.view().state==CloudState::catalog);
 assert(client.selectRegion("west"));
 mock.infoStatuses["https://west.geforcenow.com/v2/serverInfo"]=503;
 assert(!client.refreshRegions("fixture-jwt","fixture-device")&&!*client.network().endpoint);
 assert(client.selectRegion(""));
 assert(client.refreshRegions("fixture-jwt","fixture-device"));
 assert(!std::strcmp(client.network().endpoint,"https://test.geforcenow.com/"));
 assert(client.view().state==CloudState::catalog&&!*client.network().error);
 {  // Too small an output buffer is an error with a reason, not an empty success.
  char tiny[1]={'x'};
  assert(!client.allocationOrigin("fixture-jwt","fixture-device",tiny,sizeof(tiny))&&!*tiny&&!std::strcmp(client.allocationError(),"Allocation origin too long"));
  char origin[512];assert(client.allocationOrigin("fixture-jwt","fixture-device",origin,sizeof(origin))&&*origin&&!*client.allocationError());
 }
 assert(!client.selectRegion("https://east.geforcenow.com/")&&!client.selectRegion("../west"));
 assert(client.selectRegion("east"));mock.rejectTrust=true;
 assert(!client.refreshRegions("fixture-jwt","fixture-device")&&!*client.network().endpoint);
 mock.rejectTrust=false;assert(client.selectRegion(""));assert(client.refreshRegions("fixture-jwt","fixture-device"));
 client.launch("fixture-jwt","fixture-device",3);
 mock.poll=R"({"requestStatus":{"statusCode":1},"session":{"status":2,"signalingUrl":"wss://stream.geforcenow.com/nvst/","connectionInfo":[{"usage":2,"ip":"203.0.113.42","port":48010}]}})";
 client.tick("fixture-jwt","fixture-device",6);
 assert(!std::strcmp(client.network().server,"203.0.113.42:48010"));
 assert(client.stop("fixture-jwt","fixture-device"));
 assert(!std::strcmp(client.network().server,"203.0.113.42:48010"));
 client.launch("fixture-jwt","fixture-device",7);assert(!*client.network().server);
 mock.poll=R"({"requestStatus":{"statusCode":1},"session":{"status":2,"signalingUrl":"wss://stream.geforcenow.com/nvst/","connectionInfo":[{"usage":2,"ip":"[2001:db8::42]","port":48010}]}})";
 client.tick("fixture-jwt","fixture-device",10);
 assert(!std::strcmp(client.network().server,"[2001:db8::42]:48010"));
 assert(client.stop("fixture-jwt","fixture-device"));
 for(const char* preferred:{"missing","east"}) {
  Mock recovery;recovery.serverInfo=mock.serverInfo;
  recovery.infoStatuses["https://east.geforcenow.com/v2/serverInfo"]=503;
  const auto seat=existingSeat(),listed=remoteList(seat),lookup=envelope(seat);
  recovery.listsByUrl["https://west.geforcenow.com/v2/session"]=listed.c_str();recovery.lookup=lookup.c_str();
  Cloud resumed(request,&recovery,trust);resumed.load("fixture-jwt","fixture-device");
  assert(resumed.selectRegion(preferred));
  Session retained;std::snprintf(retained.id,sizeof(retained.id),"fixture-id");
  assert(resumed.recover("fixture-jwt","fixture-device",1,StreamSettings{},2,&retained)==RecoveryResult::pending);
  assert(!std::strcmp(resumed.network().preferred,preferred)&&recovery.puts==1&&!recovery.posts);
  assert(resumed.stop("fixture-jwt","fixture-device"));
  assert(recovery.deleteUrl=="https://203.0.113.50/v2/session/fixture-id");
  resumed.launch("fixture-jwt","fixture-device",2);
  assert(!recovery.posts&&resumed.view().launchError&&*resumed.network().error);
 }
 {
  Mock recovery;recovery.serverInfo=mock.serverInfo;
  Cloud resumed(request,&recovery,trust);resumed.load("fixture-jwt","fixture-device");
  assert(resumed.selectRegion("east"));
  // Even an inconclusive global check must not override the next allocation's preference.
  assert(resumed.recover("fixture-jwt","fixture-device",1,StreamSettings{})==RecoveryResult::failed);
  recovery.serverInfo=R"({"requestStatus":{"statusCode":1},"metaData":[{"key":"gfn-regions","value":"west,east"},{"key":"west","value":"https://west.geforcenow.com/"},{"key":"east","value":"https://east.geforcenow.com/"}]})";
  assert(resumed.recover("fixture-jwt","fixture-device",2,StreamSettings{})==RecoveryResult::none);
  resumed.launch("fixture-jwt","fixture-device",3);
  assert(recovery.urls.back().starts_with("https://east.geforcenow.com/v2/session?"));
  assert(resumed.stop("fixture-jwt","fixture-device"));
 }
 {
  // NVIDIA's region names contain spaces and parentheses; rejecting them made every recovery inconclusive.
  Mock named;Cloud client(request,&named,trust);client.load("fixture-jwt","fixture-device");
  named.serverInfo=R"json({"requestStatus":{"statusCode":1},"metaData":[{"key":"local-region","value":"France 1"},{"key":"gfn-regions","value":"Northern California (USA), France 1, United Kingdom 2"},{"key":"Northern California (USA)","value":"https://us-california-north.geforcenow.com"},{"key":"France 1","value":"https://eu-france-1.geforcenow.com"},{"key":"United Kingdom 2","value":"https://eu-united-kingdom-2.geforcenow.com"}]})json";
  assert(client.recover("fixture-jwt","fixture-device",1,StreamSettings{})==RecoveryResult::none);
  assert(client.refreshRegions("fixture-jwt","fixture-device")&&client.network().count==3);
  assert(client.selectRegion("Northern California (USA)")&&client.selectRegion("France 1"));
  assert(!client.selectRegion("https://east.geforcenow.com/")&&!client.selectRegion("../west"));
 }
 for(bool catalogError:{false,true}) {
  Mock browsing;Cloud independent(request,&browsing,trust);
  independent.load("fixture-jwt","fixture-device");
  independent.loadPage(CatalogSource::library,0,"fixture-jwt","fixture-device");
  if(catalogError){browsing.catalog="{}";independent.load("fixture-jwt","fixture-device");}
  const auto catalog=independent.view(),library=independent.library();
  browsing.infoStatuses["https://test.geforcenow.com/v2/serverInfo"]=503;
  assert(!independent.refreshRegions("fixture-jwt","fixture-device"));
  assert(!std::memcmp(&catalog,&independent.view(),sizeof(catalog))&&!std::memcmp(&library,&independent.library(),sizeof(library)));
  // Keep the discovery service down: browsing must still use its cached route.
  browsing.catalog=nullptr;
  const auto graphql=browsing.graphql;
  const auto requests=browsing.urls.size();
  independent.load("fixture-jwt","fixture-device","Fixture");
  independent.loadPage(CatalogSource::library,0,"fixture-jwt","fixture-device");
  assert(independent.view().state==CloudState::catalog&&independent.library().state==CloudState::catalog);
  assert(browsing.graphql==graphql+2&&browsing.urls.size()==requests+2);
  const auto refreshedCatalog=independent.view(),refreshedLibrary=independent.library();
  browsing.infoStatuses.clear();
  assert(independent.refreshRegions("fixture-jwt","fixture-device"));
  assert(!std::memcmp(&refreshedCatalog,&independent.view(),sizeof(catalog))&&!std::memcmp(&refreshedLibrary,&independent.library(),sizeof(library)));
  assert(independent.selectRegion("missing")&&!independent.refreshRegions("fixture-jwt","fixture-device"));
  browsing.catalog=nullptr;
  independent.load("fixture-jwt","fixture-device","Fixture");
  independent.loadPage(CatalogSource::library,0,"fixture-jwt","fixture-device");
  assert(independent.view().state==CloudState::catalog&&independent.library().state==CloudState::catalog);
  assert(!std::strcmp(independent.network().preferred,"missing")&&*independent.network().error);
 }
}
static void queueAdTests() {
 Mock mock;Cloud client(request,&mock,trust);client.load("fixture-jwt","fixture-device");
 client.launch("fixture-jwt","fixture-device",1);
 // The 720p MP4 profile wins over HLS and WebM, whatever the order.
 mock.poll=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-id","status":1,"queuePosition":1,"sessionAdsRequired":true,
  "sessionAds":[{"adId":"ad-1","adLengthInSeconds":15,"adMediaFiles":[{"mediaFileUrl":"https://ads.example/a.m3u8","encodingProfile":"hlsadaptive"},
  {"mediaFileUrl":"https://ads.example/a.webm","encodingProfile":"webm"},{"mediaFileUrl":"https://ads.example/a.mp4?x=1","encodingProfile":"mp4deinterlaced720p"}]}]}})";
 client.tick("fixture-jwt","fixture-device",4);
 assert(client.view().state==CloudState::queued&&client.view().adsRequired&&!client.view().queuePaused);
 assert(!std::strcmp(client.queueAd().id,"ad-1")&&!std::strcmp(client.queueAd().urls[0],"https://ads.example/a.mp4?x=1")&&client.queueAd().lengthMs==15000);
 // HLS then WebM stay as fallbacks; the log summary names every file without its URL.
 assert(client.queueAd().urlCount==3&&!std::strcmp(client.queueAd().urls[1],"https://ads.example/a.m3u8")&&!std::strcmp(client.queueAd().urls[2],"https://ads.example/a.webm"));
 assert(std::strstr(client.queueAd().offered,"webm/-/https/.webm/")&&!std::strstr(client.queueAd().offered,"ads.example"));
 assert(std::strstr(client.view().message,"ads play while you wait"));
 // A null sessionAds between polls keeps the ad being played.
 mock.poll=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-id","status":1,"queuePosition":1,"sessionAds":null,"opportunity":{"state":"gracePeriodStart"}}})";
 client.tick("fixture-jwt","fixture-device",8);
 assert(!std::strcmp(client.queueAd().id,"ad-1")&&client.view().adsRequired&&client.view().queuePaused);
 assert(std::strstr(client.view().message,"Queue paused"));
 // The ad update: PUT v2/session with action 6 and one adUpdates entry.
 mock.putResponse=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-id","status":1,"queuePosition":1,"sessionAdsRequired":true,
  "sessionAds":[{"adId":"ad-2","adUrl":"https://ads.example/b.MP4","adMediaFiles":[{"mediaFileUrl":"http://ads.example/plain.mp4","encodingProfile":"mp4deinterlaced720p"}]}]}})";
 assert(client.reportAd("ad-1",AdAction::finish,15012,nullptr,"fixture-jwt","fixture-device"));
 auto* put=cJSON_Parse(mock.putBody.c_str());assert(put);
 assert(cJSON_GetObjectItemCaseSensitive(put,"action")->valueint==6);
 auto* update=cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(put,"adUpdates"),0);
 assert(!std::strcmp(cJSON_GetObjectItemCaseSensitive(update,"adId")->valuestring,"ad-1"));
 assert(cJSON_GetObjectItemCaseSensitive(update,"adAction")->valueint==4&&cJSON_GetObjectItemCaseSensitive(update,"watchedTimeInMs")->valueint==15012);
 assert(!cJSON_GetObjectItemCaseSensitive(update,"cancelReason"));cJSON_Delete(put);
 assert(mock.urls.back().ends_with("v2/session/fixture-id"));
 // The returned session is applied: the next ad, with plain HTTP refused and the top-level MP4 kept.
 assert(!std::strcmp(client.queueAd().id,"ad-2")&&!std::strcmp(client.queueAd().urls[0],"https://ads.example/b.MP4")&&!client.queueAd().lengthMs);
 // Plain HTTP is retried over HTTPS, after every HTTPS file.
 assert(client.queueAd().urlCount==2&&!std::strcmp(client.queueAd().urls[1],"https://ads.example/plain.mp4"));
 // A cancel carries its reason; a refused report leaves the launch as it was.
 mock.putResponse=R"({"requestStatus":{"statusCode":4}})";
 assert(!client.reportAd("ad-2",AdAction::cancel,0,"error","fixture-jwt","fixture-device"));
 assert(mock.putBody.find("\"cancelReason\":\"error\"")!=std::string::npos&&mock.putBody.find("\"adAction\":5")!=std::string::npos);
 assert(client.view().state==CloudState::queued&&!client.view().launchError&&!std::strcmp(client.queueAd().id,"ad-2"));
 // A report answered for another session is refused without failing the launch.
 mock.putResponse=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"other-id","status":1,"queuePosition":1}})";
 assert(!client.reportAd("ad-2",AdAction::finish,1000,nullptr,"fixture-jwt","fixture-device"));
 assert(client.view().state==CloudState::queued&&!client.view().launchError&&!std::strcmp(client.session().id,"fixture-id"));
 // So is one for this session with an invalid stream profile: the report stays retryable.
 mock.putResponse=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-id","status":1,"queuePosition":1,"negotiatedStreamProfile":{"codec":"VP9"}}})";
 assert(!client.reportAd("ad-2",AdAction::finish,1000,nullptr,"fixture-jwt","fixture-device"));
 assert(client.view().state==CloudState::queued&&!client.view().launchError);
 mock.putResponse=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-id","status":42}})";
 assert(!client.reportAd("ad-2",AdAction::finish,1000,nullptr,"fixture-jwt","fixture-device"));
 assert(client.view().state==CloudState::queued&&!client.view().launchError);
 // Other field names, unknown formats and long signed URLs are kept; Flash/VPAID only: no URL, the ad still has its id.
 {
  std::string longUrl="https://cdn.example/v/"+std::string(1500,'a');
  const std::string poll=std::string(R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-id","status":1,"sessionAdsRequired":true,"sessionAds":[{"adId":"ad-x","adMediaFiles":[)")+
   R"({"url":"https://cdn.example/hls/master.m3u8","profile":"hls"},{"mediaUrl":")"+longUrl+R"(","mimeType":"video/unknown"},{"mediaFileUrl":"https://cdn.example/clip.mp4","mimeType":"video/mp4"}]}]}})";
  mock.poll=poll.c_str();client.tick("fixture-jwt","fixture-device",12);
  assert(!std::strcmp(client.queueAd().id,"ad-x")&&client.queueAd().urlCount==3);
  assert(!std::strcmp(client.queueAd().urls[0],"https://cdn.example/clip.mp4")&&client.queueAd().urls[1]==longUrl&&std::strstr(client.queueAd().urls[2],"master.m3u8"));
 }
 // Nine unknown files then the 720p MP4: the MP4 is still kept, first. An HTTP offer before the same
 // file over HTTPS takes the HTTPS score. A URL too long to keep whole is refused, not truncated.
 {
  std::string files;
  for(int i=0;i<9;++i)files+=R"({"url":"https://cdn.example/u)"+std::to_string(i)+R"("},)";
  files+=R"({"mediaFileUrl":"http://cdn.example/same.mp4","encodingProfile":"mp4"},{"mediaFileUrl":"https://cdn.example/same.mp4","encodingProfile":"mp4"},)";
  files+=R"({"mediaFileUrl":"https://cdn.example/)"+std::string(2100,'z')+R"(.mp4","encodingProfile":"mp4deinterlaced720p"},)";
  files+=R"({"mediaFileUrl":"https://cdn.example/best.mp4","encodingProfile":"mp4deinterlaced720p"})";
  const std::string poll=std::string(R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-id","status":1,"sessionAdsRequired":true,"sessionAds":[{"adId":"ad-y","adMediaFiles":[)")+files+"]}]}}";
  mock.poll=poll.c_str();client.tick("fixture-jwt","fixture-device",16);
  assert(!std::strcmp(client.queueAd().id,"ad-y")&&client.queueAd().urlCount==4);
  assert(!std::strcmp(client.queueAd().urls[0],"https://cdn.example/best.mp4")&&!std::strcmp(client.queueAd().urls[1],"https://cdn.example/same.mp4"));
  assert(!std::strcmp(client.queueAd().urls[2],"https://cdn.example/u0"));
 }
 mock.poll=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-id","status":1,"sessionAdsRequired":true,"sessionAds":[{"adId":"ad-3","adMediaFiles":[{"mediaFileUrl":"https://ads.example/c.swf","mimeType":"application/x-shockwave-flash"},{"mediaFileUrl":"https://ads.example/v.js","mimeType":"application/javascript","apiFramework":"VPAID"}]}]}})";
 client.tick("fixture-jwt","fixture-device",20);
 assert(!std::strcmp(client.queueAd().id,"ad-3")&&!*client.queueAd().urls[0]&&!client.queueAd().urlCount);
 // No more ads: cleared. Ready: cleared, and reports are refused.
 mock.poll=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-id","status":1,"sessionAdsRequired":false,"sessionAds":[]}})";
 client.tick("fixture-jwt","fixture-device",24);
 assert(!*client.queueAd().id&&!client.view().adsRequired);
 mock.poll=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-id","status":1,"sessionAdsRequired":true,"sessionAds":[{"adId":"ad-4","adUrl":"https://ads.example/d.mp4"}]}})";
 client.tick("fixture-jwt","fixture-device",28);assert(!std::strcmp(client.queueAd().id,"ad-4"));
 mock.poll=nullptr;client.tick("fixture-jwt","fixture-device",32);
 assert(client.view().state==CloudState::ready&&!*client.queueAd().id&&!client.view().adsRequired);
 const unsigned puts=mock.puts;
 assert(!client.reportAd("ad-4",AdAction::start,0,nullptr,"fixture-jwt","fixture-device")&&mock.puts==puts);
 assert(client.stop("fixture-jwt","fixture-device"));
}
static std::string mesUrl;
static const char* mesBody="{}";
static Response mesRequest(void*,const char*,const char* url,const char*,const char*,const char*) {
 if(std::strstr(url,"mes.geforcenow.com")){mesUrl=url;return response(mesBody);}
 if(std::strstr(url,"serviceUrls"))return response(R"({"gfnServiceInfo":{"gfnServiceEndpoints":[{"idpId":"PDiAhv2kJTFeQ7WOPqiQ2tRZ7lGhR2X11dXvM4TZSxg","streamingServiceUrl":"https://test.geforcenow.com/"}]}})");
 if(std::strstr(url,"serverInfo"))return response(R"({"requestStatus":{"statusCode":1,"serverId":"NP-AMS-08"},"metaData":[]})");
 if(std::strstr(url,"graphql"))return response(R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[]}}})");
 auto r=response("{}");r.status=404;return r;
}
static void subscriptionTests() {
 Subscription s;
 // Ultimate, unlimited, storage, entitled and non-entitled profiles out of order.
 assert(parseSubscription(response(R"({"membershipTier":"ULTIMATE","subType":"UNLIMITED","remainingTimeInMinutes":"0",
  "currentSpanEndDateTime":"2027-01-08T10:00:00Z","currentSubscriptionState":{"state":"ACTIVE","isGamePlayAllowed":true},
  "addons":[{"type":"STORAGE","subType":"PERMANENT_STORAGE","status":"OK","attributes":[{"key":"TOTAL_STORAGE_SIZE_IN_GB","textValue":"200"},
   {"key":"USED_STORAGE_SIZE_IN_GB","textValue":"37.5"},{"key":"STORAGE_METRO_REGION_NAME","textValue":"Europe West"}]}],
  "features":{"resolutions":[{"widthInPixels":1920,"heightInPixels":1080,"framesPerSecond":60,"isEntitled":true},
   {"widthInPixels":5120,"heightInPixels":2880,"framesPerSecond":120,"isEntitled":false},
   {"widthInPixels":3840,"heightInPixels":2160,"framesPerSecond":120,"isEntitled":true},
   {"widthInPixels":2560,"heightInPixels":1440,"framesPerSecond":240,"isEntitled":"true"}]}})"),s));
 assert(s.loaded&&!std::strcmp(s.tier,"ULTIMATE")&&s.unlimited&&s.playAllowed&&s.remainingMinutes==0);
 assert(!std::strcmp(s.periodEnd,"2027-01-08"));
 assert(s.storage&&s.storageTotalGb==200&&s.storageUsedGb==37.5&&!std::strcmp(s.storageRegion,"Europe West"));
 assert(s.profileCount==3&&s.profiles[0].width==3840&&s.profiles[2].width==1920);
 assert(subscriptionAllows(s,3840,2160,120)&&subscriptionAllows(s,2560,1440,240)&&!subscriptionAllows(s,3840,2160,240)&&!subscriptionAllows(s,5120,2880,60));
 const auto most=subscriptionMaximum(s);assert(most.width==3840&&most.height==2160&&most.fps==240);
 // Free: tier missing falls back to FREE, total summed from its parts, no storage, play blocked.
 assert(parseSubscription(response(R"({"allottedTimeInMinutes":60,"purchasedTimeInMinutes":30,"remainingTimeInMinutes":12,
  "currentSubscriptionState":{"isGamePlayAllowed":false},"addons":[{"type":"STORAGE","subType":"PERMANENT_STORAGE","status":"EXPIRED"}],
  "features":{"resolutions":[{"widthInPixels":1920,"heightInPixels":1080,"framesPerSecond":60,"isEntitled":true},{"widthInPixels":-5,"heightInPixels":1080,"framesPerSecond":60,"isEntitled":true}]}})"),s));
 assert(!std::strcmp(s.tier,"FREE")&&!s.unlimited&&!s.playAllowed&&s.remainingMinutes==12&&s.totalMinutes==90&&!s.storage&&!s.periodEnd[0]);
 assert(s.profileCount==1&&!subscriptionAllows(s,2560,1440,60)&&!subscriptionAllows(s,1920,1080,120)&&subscriptionAllows(s,1280,720,30));
 // No entitled profile: nothing is capped; failures leave the last answer.
 assert(parseSubscription(response(R"({"membershipTier":"PERFORMANCE","features":{"resolutions":[]}})"),s));
 assert(!std::strcmp(s.tier,"PERFORMANCE")&&s.remainingMinutes==-1&&s.totalMinutes==-1&&subscriptionAllows(s,3840,2160,120)&&subscriptionMaximum(s).width==0);
 auto failed=response("{}");failed.status=401;
 assert(!parseSubscription(failed,s)&&!parseSubscription(response("not json"),s)&&!parseSubscription(response("[]"),s));
 assert(!std::strcmp(s.tier,"PERFORMANCE"));
 // The request names the discovered VPC and the user; unsafe ids are never sent.
 Cloud cloud(mesRequest,nullptr);
 cloud.load("jwt","device","");
 mesBody=R"({"membershipTier":"ULTIMATE"})";
 assert(cloud.fetchSubscription("jwt","device","1234-abcd",s)&&!std::strcmp(s.tier,"ULTIMATE"));
 assert(mesUrl=="https://mes.geforcenow.com/v4/subscriptions?serviceName=gfn_pc&languageCode=en_US&vpcId=NP-AMS-08&userId=1234-abcd");
 mesUrl.clear();
 assert(!cloud.fetchSubscription("jwt","device","a&b=c",s)&&!cloud.fetchSubscription("jwt","device","",s)&&!cloud.fetchSubscription("","device","id",s)&&mesUrl.empty());
 {
  // Ascending lists longer than the old 24-entry cap must still keep 3840x2160 after 3840x1600@240.
  std::string body=R"({"membershipTier":"ULTIMATE","features":{"resolutions":[)";
  for(int i=0;i<28;++i){
   if(i)body+=',';
   body+=R"({"widthInPixels":)"+std::to_string(1024+i*32)+R"(,"heightInPixels":)"+std::to_string(600+i*16)+R"(,"framesPerSecond":60,"isEntitled":true})";
  }
  body+=R"(,{"widthInPixels":3840,"heightInPixels":1600,"framesPerSecond":240,"isEntitled":true})";
  body+=R"(,{"widthInPixels":3840,"heightInPixels":2160,"framesPerSecond":120,"isEntitled":true}]}})";
  assert(parseSubscription(response(body.c_str()),s));
  assert(s.profileCount==30&&s.profiles[0].width==3840&&s.profiles[0].height==2160&&s.profiles[0].fps==120);
  assert(subscriptionAllows(s,3840,2160,120)&&subscriptionAllows(s,3840,1600,240));
  const auto capped=subscriptionMaximum(s);assert(capped.width==3840&&capped.height==2160&&capped.fps==240);
 }
 {
  // Lists exceeding maxProfiles (with duplicates) must still retain undominated maxima and drop dominated entries.
  std::string body=R"({"membershipTier":"ULTIMATE","features":{"resolutions":[)";
  bool first=true;
  for(int i=0;i<80;++i){
   if(!first)body+=',';first=false;
   const int w=640+i*16,h=360+i*10;
   body+=R"({"widthInPixels":)"+std::to_string(w)+R"(,"heightInPixels":)"+std::to_string(h)+R"(,"framesPerSecond":30,"isEntitled":true})";
  }
  body+=R"(,{"widthInPixels":640,"heightInPixels":360,"framesPerSecond":30,"isEntitled":true})";
  body+=R"(,{"widthInPixels":2560,"heightInPixels":1440,"framesPerSecond":240,"isEntitled":true})";
  body+=R"(,{"widthInPixels":3840,"heightInPixels":2160,"framesPerSecond":120,"isEntitled":true})";
  body+=R"(,{"widthInPixels":3840,"heightInPixels":2160,"framesPerSecond":120,"isEntitled":true}]}})";
  assert(parseSubscription(response(body.c_str()),s));
  assert(s.profileCount==Subscription::maxProfiles);
  assert(s.profiles[0].width==3840&&s.profiles[0].height==2160&&s.profiles[0].fps==120);
  assert(subscriptionAllows(s,3840,2160,120)&&subscriptionAllows(s,2560,1440,240)&&!subscriptionAllows(s,3840,2160,240));
  const auto full=subscriptionMaximum(s);assert(full.width==3840&&full.height==2160&&full.fps==240);
 }
 {
  // A dominated incoming profile must not evict an undominated entry from a full table.
  std::string body=R"({"membershipTier":"ULTIMATE","features":{"resolutions":[{"widthInPixels":1920,"heightInPixels":1080,"framesPerSecond":120,"isEntitled":true},{"widthInPixels":3840,"heightInPixels":2160,"framesPerSecond":60,"isEntitled":true})";
  for(int i=0;i<62;++i){
   body+=R"(,{"widthInPixels":)"+std::to_string(2000+i*16)+R"(,"heightInPixels":)"+std::to_string(1060-i*2)+R"(,"framesPerSecond":120,"isEntitled":true})";
  }
  body+=R"(,{"widthInPixels":3840,"heightInPixels":1600,"framesPerSecond":60,"isEntitled":true}]}})";
  assert(parseSubscription(response(body.c_str()),s));
  assert(s.profileCount==Subscription::maxProfiles);
  assert(subscriptionAllows(s,1920,1080,120)&&subscriptionAllows(s,3840,2160,60));
 }
}
static void providerTextTests() {
 const auto clean=[](const std::string& in){char out[providerNameSize];sanitizeProviderText(out,sizeof(out),in.c_str());return std::string(out);};
 assert(clean("GFN.AM")=="GFN.AM"&&clean("a\tb\x7f\n")=="ab"&&clean("").empty());
 // Two, three and four byte characters at every position around the limit (63 bytes and the terminator).
 for(const std::string ch:{"\xc3\xa9","\xe6\x97\xa5","\xf0\x9f\x8e\xae"})
  for(std::size_t before=providerNameSize-6;before<providerNameSize;++before) {
   const std::string ascii(before,'x');
   const bool fits=before+ch.size()<providerNameSize;
   assert(clean(ascii+ch)==(fits?ascii+ch:ascii)&&clean(ascii+ch+ch+ch).size()<providerNameSize);
   assert(clean(ascii+ch+"tail").rfind(fits?ascii+ch:ascii,0)==0);
  }
 std::string kana;for(int i=0;i<30;++i)kana+="\xe3\x82\xab";
 assert(clean(kana)==kana.substr(0,63));
 // Malformed bytes (stray, cut short, overlong, surrogate, above U+10FFFF) go; what surrounds them stays.
 for(const char* bad:{"\x80","\xff","\xc3","\xe6\x97","\xf0\x9f\x8e","\xc0\xaf","\xe0\x80\xaf","\xed\xa0\x80","\xf4\x90\x80\x80","\xf5\x80\x80\x80"})
  assert(clean(std::string("A")+bad+"B")=="AB"&&clean(std::string("A")+bad)=="A");
}
static void providerLockTests() {
 ProviderView view=defaultProviderView();view.count=2;view.selected=1;
 std::snprintf(view.items[1].idpId,providerIdSize,"partner_B");
 // No retained session: nothing changes.
 lockProvider(view,{});assert(view.count==2&&!std::strcmp(selectedProvider(view).idpId,"partner_B"));
 // A retained session offers its own provider only, whatever was selected or is loading.
 ProviderEntry retained;std::snprintf(retained.idpId,providerIdSize,"partner_A");std::snprintf(retained.name,providerNameSize,"Partner A");
 view.loading=true;lockProvider(view,retained);
 assert(view.count==1&&!view.loading&&!std::strcmp(selectedProvider(view).idpId,"partner_A")&&!std::strcmp(selectedProvider(view).name,"Partner A"));
}
static void providerTests() {
 struct ProviderMock {
  std::string serverInfoUrl;
  bool failServiceUrls=false;
  static Response req(void* ctx,const char*,const char* url,const char*,const char*,const char*) {
   auto& self=*static_cast<ProviderMock*>(ctx);
   if(std::strstr(url,"serviceUrls")) {
    if(self.failServiceUrls)return {0,nullptr,0,"offline"};
    return response(R"({"gfnServiceInfo":{"gfnServiceEndpoints":[
     {"idpId":"z6t8yLbASocZyaERyRoWvr4cm3P2lN7qZgqNqmPpJOs","loginProviderDisplayName":"Invalid duplicate","streamingServiceUrl":"https://evil.example/"},
     {"idpId":"z6t8yLbASocZyaERyRoWvr4cm3P2lN7qZgqNqmPpJOs","loginProvider":"GCS","loginProviderCode":"GCS","loginProviderDisplayName":"GFN.AM","loginProviderPriority":16,"streamingServiceUrl":"https://am-west.gcs.geforcenow.nvidiagrid.net/"},
     {"idpId":"PDiAhv2kJTFeQ7WOPqiQ2tRZ7lGhR2X11dXvM4TZSxg","loginProvider":"NVIDIA","loginProviderCode":"NVIDIA","loginProviderDisplayName":"NVIDIA","loginProviderPriority":1,"streamingServiceUrl":"https://prod.cloudmatchbeta.nvidiagrid.net/"},
     {"idpId":"QwbAt7Fqmb5vmdOCuXtIlAF3YOACR4rot7xirVFlnkE","loginProvider":"StarHub","loginProviderCode":"STR","loginProviderDisplayName":"StarHub","loginProviderPriority":9,"streamingServiceUrl":"https://prod.str.geforcenow.nvidiagrid.net/"},
     {"idpId":"bad id","loginProviderDisplayName":"BadId","loginProviderPriority":2,"streamingServiceUrl":"https://prod.bad.geforcenow.nvidiagrid.net/"},
     {"idpId":"untrusted_1","loginProviderDisplayName":"Untrusted","loginProviderPriority":3,"streamingServiceUrl":"https://evil.example/"}
    ]}})");
   }
   if(std::strstr(url,"serverInfo")) {
    self.serverInfoUrl=url;
    return response(R"({"requestStatus":{"statusCode":1,"serverId":"NPA-GCS-EVN-01"},"metaData":[{"key":"gfn-regions","value":"Caucasus South"},{"key":"Caucasus South","value":"https://am-west.gcs.geforcenow.nvidiagrid.net"}]})");
   }
   if(std::strstr(url,"graphql"))return response(R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[]}}})");
   auto r=response("{}");r.status=404;return r;
  }
 };
 // Filling the provider list with partners must not displace NVIDIA Global.
 std::string full="{\"gfnServiceInfo\":{\"gfnServiceEndpoints\":[";
 for(unsigned i=0;i<maxProviders;++i) {
  if(i)full+=",";
  full+="{\"idpId\":\"partner_"+std::to_string(i)+"\",\"streamingServiceUrl\":\"https://prod.cloudmatchbeta.nvidiagrid.net/\"}";
 }
 full+="]}}";
 ProviderView fullProviders;
 assert(parseProviders(response(full.c_str()),fullProviders)&&fullProviders.count==maxProviders);
 assert(isDefaultProvider(fullProviders.items[0].idpId));
 ProviderMock mock;
 Cloud cloud(ProviderMock::req,&mock,trust);
 ProviderView providers=defaultProviderView();
 assert(cloud.fetchProviders(providers)&&providers.loaded&&!providers.loading&&!*providers.error);
 // NVIDIA Global is always index 0, invalid/untrusted entries dropped, remaining sorted by priority.
 assert(providers.count==3&&providers.selected==0);
 assert(isDefaultProvider(providers.items[0].idpId)&&!std::strcmp(providers.items[0].name,"NVIDIA"));
 assert(!std::strcmp(providers.items[1].name,"StarHub")&&providers.items[1].priority==9);
 assert(!std::strcmp(providers.items[2].name,"GFN.AM")&&providers.items[2].priority==16);
 // Re-fetching preserves selection when the partner is still listed, and keeps previous list on failure.
 providers.selected=2;
 assert(cloud.fetchProviders(providers)&&providers.selected==2&&!std::strcmp(providers.items[2].name,"GFN.AM"));
 mock.failServiceUrls=true;
 assert(!cloud.fetchProviders(providers)&&providers.count==3&&providers.selected==2&&*providers.error);
 mock.failServiceUrls=false;
 // Switching provider routes discovery to that partner's streamingServiceUrl and clears stale region preference.
 assert(cloud.selectRegion("Old Region"));
 cloud.setProvider("z6t8yLbASocZyaERyRoWvr4cm3P2lN7qZgqNqmPpJOs");
 assert(!*cloud.network().preferred&&cloud.network().count==0);
 cloud.load("jwt","device","");
 assert(mock.serverInfoUrl=="https://am-west.gcs.geforcenow.nvidiagrid.net/v2/serverInfo");
}
// One partner endpoint; hosts in unreachable fail at the transport level, those in unresolved have no address.
struct PartnerMock {
 std::string id,serviceUrl,serverInfo=R"({"requestStatus":{"statusCode":1,"serverId":"NP-PARTNER-01"},"metaData":[]})";
 std::string unreachable,unresolved,catalogBody,mes;
 long infoStatus=200;
 std::vector<std::string> infos,resolved;
 static Response req(void* ctx,const char*,const char* url,const char* body,const char*,const char*) {
  auto& self=*static_cast<PartnerMock*>(ctx);
  static std::string services;
  if(std::strstr(url,"serviceUrls")) {
   services=R"({"gfnServiceInfo":{"gfnServiceEndpoints":[{"idpId":")"+self.id+R"(","loginProviderDisplayName":"Partner","streamingServiceUrl":")"+self.serviceUrl+"\"}]}}";
   return response(services.c_str());
  }
  if(std::strstr(url,"serverInfo")) {
   self.infos.emplace_back(url);
   if(!self.unreachable.empty()&&std::strstr(url,self.unreachable.c_str()))return {0,nullptr,0,"Connection timed out"};
   auto r=response(self.serverInfo.c_str());r.status=self.infoStatus;return r;
  }
  if(std::strstr(url,"mes.geforcenow.com")){self.mes=url;return response(R"({"membershipTier":"ULTIMATE"})");}
  if(std::strstr(url,"graphql")){self.catalogBody=body;return response(R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[]}}})");}
  auto r=response("{}");r.status=404;return r;
 }
 static bool resolve(void* ctx,const char* host) {
  auto& self=*static_cast<PartnerMock*>(ctx);self.resolved.emplace_back(host);return self.unresolved!=host;
 }
};
static void digevoFallbackTests() {
 const std::string idp="IsvVBA3Aj8KZ7gwwuRUhB6-tOF2o2F1wncD-XjYv100",host="prod.dig.geforcenow.nvidiagrid.net";
 const std::string native="https://"+host+"/v2/serverInfo",fallback="https://latam-west.dig.geforcenow.nvidiagrid.net/v2/serverInfo";
 const auto connect=[&](PartnerMock& mock,ResolveHost resolve=PartnerMock::resolve) {
  if(mock.id.empty())mock.id=idp;
  if(mock.serviceUrl.empty())mock.serviceUrl="https://"+host+"/";
  Cloud cloud(PartnerMock::req,&mock,nullptr,resolve);cloud.setProvider(mock.id.c_str());cloud.load("jwt","device","");
  return std::pair{cloud.view().state,std::string(cloud.network().endpoint)};
 };
 using Urls=std::vector<std::string>;
 { // Resolvable: the advertised host stays, whether or not a resolver is wired.
  PartnerMock mock;const auto [state,endpoint]=connect(mock);
  assert(state==CloudState::catalog&&endpoint=="https://"+host+"/"&&mock.infos==Urls{native}&&mock.resolved==Urls{host});
  PartnerMock bare;assert(connect(bare,nullptr).first==CloudState::catalog&&bare.infos==Urls{native});
 }
 { // No address: the dead host is never requested.
  for(const char* slash:{"","/"}) {
   PartnerMock mock;mock.serviceUrl="https://"+host+slash;mock.unresolved=host;const auto [state,endpoint]=connect(mock);
   assert(state==CloudState::catalog&&endpoint=="https://latam-west.dig.geforcenow.nvidiagrid.net/"&&mock.infos==Urls{fallback});
  }
 }
 { // An address that does not answer falls back too; an HTTP error is an answer and does not.
  PartnerMock mock;mock.unreachable=host;assert(connect(mock).first==CloudState::catalog&&mock.infos==(Urls{native,fallback}));
  PartnerMock refused;refused.infoStatus=503;assert(connect(refused).first==CloudState::failed&&refused.infos==Urls{native});
  PartnerMock dead;dead.unreachable=".dig.geforcenow";assert(connect(dead).first==CloudState::failed&&dead.infos==(Urls{native,fallback}));
 }
 { // Once Digevo advertises another host, or for any other partner, nothing is resolved or replaced.
  PartnerMock moved;moved.serviceUrl="https://new.dig.geforcenow.nvidiagrid.net/";moved.unreachable="new.dig";
  assert(connect(moved).first==CloudState::failed&&moved.resolved.empty()&&moved.infos.size()==1);
  PartnerMock other;other.id="partner_A";other.unresolved=other.unreachable=host;
  assert(connect(other).first==CloudState::failed&&other.resolved.empty()&&other.infos==Urls{native});
 }
}
static void partnerVpcTests() {
 const auto vpc=[](const PartnerMock& mock) {
  auto* root=cJSON_Parse(mock.catalogBody.c_str());
  const std::string value=cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root,"variables"),"vpcId")->valuestring;
  cJSON_Delete(root);return value;
 };
 // The service URL has no trailing slash here: the provider is listed and reached all the same.
 PartnerMock mock;mock.id="partner_A";mock.serviceUrl="https://prod.str.geforcenow.nvidiagrid.net";
 Cloud cloud(PartnerMock::req,&mock);cloud.setProvider("partner_A");
 ProviderView providers=defaultProviderView();
 assert(cloud.fetchProviders(providers)&&providers.count==2&&!std::strcmp(providers.items[1].idpId,"partner_A"));
 Subscription plan;
 cloud.load("jwt","device","");
 assert(mock.infos.back()=="https://prod.str.geforcenow.nvidiagrid.net/v2/serverInfo"&&vpc(mock)=="NP-PARTNER-01");
 assert(cloud.fetchSubscription("jwt","device","user",plan)&&mock.mes.ends_with("&vpcId=NP-PARTNER-01&userId=user"));
 // Without a serverId only NVIDIA Global falls back to GFN-PC.
 for(const char* info:{R"({"requestStatus":{"statusCode":1},"metaData":[]})",R"({"requestStatus":{"statusCode":1,"serverId":""},"metaData":[]})"})
  for(const char* id:{"partner_A",defaultProviderId}) {
   mock.id=id;mock.serverInfo=info;mock.catalogBody.clear();
   Cloud fresh(PartnerMock::req,&mock);fresh.setProvider(id);fresh.load("jwt","device","");
   const bool global=isDefaultProvider(id);
   assert(fresh.view().state==CloudState::catalog&&vpc(mock)==(global?"GFN-PC":""));
   assert(fresh.fetchSubscription("jwt","device","user",plan)&&mock.mes.ends_with(global?"en_US&vpcId=GFN-PC&userId=user":"en_US&userId=user"));
  }
}
int main(){
 providerTextTests();providerLockTests();providerTests();digevoFallbackTests();partnerVpcTests();
 subscriptionTests();
 regionTests();
 requestParityTests();conflictTests();retainedProfileTests();acceptedProfileTests();recoveryTests();classicRecoveryTests();progressAndCleanupTests();queueAdTests();
 {
  Mock rejectedStop;Cloud client(request,&rejectedStop,trust);client.load("fixture-jwt","fixture-device");
  client.launch("fixture-jwt","fixture-device",1);
  rejectedStop.stopBody=R"({"requestStatus":{"statusCode":4}})";
  assert(!client.stop("fixture-jwt","fixture-device"));
  assert(!std::strcmp(client.session().id,"fixture-id"));
  rejectedStop.stopBody=R"({"requestStatus":{"statusCode":1}})";
  assert(client.stop("fixture-jwt","fixture-device"));
 }
 {
  Mock fresh;Cloud client(request,&fresh);client.load("fixture-jwt","fixture-device");
  assert(client.view().revision==1);
  client.focus(7);assert(client.view().selected==0);
  client.focus(1);assert(client.view().selected==1);client.focus(0);
  client.launch("fixture-jwt","fixture-device",1);
  assert(fresh.posts==1&&client.view().state==CloudState::queued);
  assert(client.view().queuePosition==5&&client.view().setupStep==-1);
  assert(fresh.body.find("\"userAge\":25")!=std::string::npos);
  auto* launchBody=cJSON_Parse(fresh.body.c_str());assert(launchBody);
  auto* launchData=cJSON_GetObjectItemCaseSensitive(launchBody,"sessionRequestData");
  auto* controllers=cJSON_GetObjectItemCaseSensitive(launchData,"availableSupportedControllers");
  assert(cJSON_IsArray(controllers)&&cJSON_GetArraySize(controllers)==1);
  assert(cJSON_GetArrayItem(controllers,0)->valueint==2);
  assert(cJSON_GetObjectItemCaseSensitive(launchData,"remoteControllersBitmap")->valueint==1);
  assert(cJSON_GetObjectItemCaseSensitive(launchData,"appLaunchMode")->valueint==2);
  cJSON_Delete(launchBody);
  assert(client.stop("fixture-jwt","fixture-device"));
 }
 {
  Mock audioMock;Cloud client(request,&audioMock);client.load("fixture-jwt","fixture-device");
  for(auto mode:{audio::Mode::automatic,audio::Mode::stereo,audio::Mode::surround51,audio::Mode::surround71}){
   for(unsigned capacity:{2u,8u}){
    StreamSettings settings;settings.audio_mode=mode;const auto channels=audio::requestedChannels(mode,capacity);
    client.launch("fixture-jwt","fixture-device",1,settings,channels);
    assert(client.session().audioChannels==channels&&client.session().settings.audio_mode==mode);
    auto* root=cJSON_Parse(audioMock.body.c_str());assert(root);
    const auto* request=cJSON_GetObjectItemCaseSensitive(root,"sessionRequestData");
    const auto* features=cJSON_GetObjectItemCaseSensitive(request,"requestedStreamingFeatures");
    assert(cJSON_GetObjectItemCaseSensitive(features,"audioChannelCount")->valueint==static_cast<int>(channels));
    const auto* format=cJSON_GetObjectItemCaseSensitive(request,"requestedAudioFormat");
    assert(channels==2?!format:format->valueint==(channels==8?3:2));
    bool found=false;const auto* metadata=cJSON_GetObjectItemCaseSensitive(request,"metaData");
    for(const auto* item=metadata->child;item;item=item->next){const auto* key=cJSON_GetObjectItemCaseSensitive(item,"key");if(!std::strcmp(key->valuestring,"surroundAudioInfo")){found=true;assert(std::to_string(channels)==cJSON_GetObjectItemCaseSensitive(item,"value")->valuestring);}}
    assert(found);cJSON_Delete(root);client.tick("fixture-jwt","fixture-device",4);assert(client.session().audioChannels==channels);
    assert(client.stop("fixture-jwt","fixture-device")&&client.session().audioChannels==2);
   }
  }
  const auto posts=audioMock.posts;
  for(unsigned bad:{0u,3u,8u}){client.launch("fixture-jwt","fixture-device",10,StreamSettings{},bad);assert(client.view().launchError&&audioMock.posts==posts);client.dismissLaunchError();}
 }
 assert(trustedCloudUrl("https://games.geforce.com/graphql")&&trustedCloudUrl("https://prod.str.geforcenow.nvidiagrid.net"));
 for(const char* bad:{"https://evil.test","https://geforce.com.evil.test","https://evil.test?.geforce.com/","https://evil.test#.geforce.com","https://games.geforce.com?x=1","http://games.geforce.com/graphql","https://games.geforce.com.evil.test/graphql","https://evil.test/@games.geforce.com/","https://geforce.com@evil.test/","https://games.geforce.com:443/"})assert(!trustedCloudUrl(bad));
 CloudView view;char cursor[128]{};
 assert(!parseCatalog(response(R"({"data":{"apps":{"items":[]}}})"),view,cursor,sizeof(cursor)));
 assert(!parseCatalog(response(R"({"data":{"apps":{"pageInfo":{"hasNextPage":true,"endCursor":""},"items":[]}}})"),view,cursor,sizeof(cursor)));
 Mock m;Cloud c(request,&m);c.load("fixture-jwt","fixture-device","Fixture");assert(c.view().count==2);assert(!std::strcmp(c.view().games[0].store,"XBOX"));
 // Square browses without sending an empty searchQuery, including subsequent pages.
 auto checkCatalog=[&](bool search,const char* expectedCursor){
  auto* root=cJSON_Parse(m.catalogBody.c_str());assert(root);
  const char* query=cJSON_GetObjectItemCaseSensitive(root,"query")->valuestring;
  assert((std::strstr(query,"searchQuery:")!=nullptr)==search);
  auto* vars=cJSON_GetObjectItemCaseSensitive(root,"variables");
  auto* text=cJSON_GetObjectItemCaseSensitive(vars,"searchString");
  if(search){assert(cJSON_IsString(text));assert(!std::strcmp(text->valuestring,"Fixture"));}
  else assert(!text);
  assert(!std::strcmp(cJSON_GetObjectItemCaseSensitive(vars,"cursor")->valuestring,expectedCursor));
  cJSON_Delete(root);
 };
 checkCatalog(true,"");
 m.catalog=R"({"data":{"apps":{"pageInfo":{"hasNextPage":true,"endCursor":"page-2"},"items":[]}}})";
 c.load("fixture-jwt","fixture-device","");assert(c.view().state==CloudState::catalog&&c.view().hasNext);checkCatalog(false,"");
 m.catalog=nullptr;
 c.load("fixture-jwt","fixture-device","",true);assert(c.view().count==2);checkCatalog(false,"page-2");
 m.catalog=R"({"data":{"apps":{"pageInfo":{"hasNextPage":true,"endCursor":"search-page-2"},"items":[]}}})";
 c.load("fixture-jwt","fixture-device","Fixture");checkCatalog(true,"");
 m.catalog=nullptr;
 c.load("fixture-jwt","fixture-device","",true);assert(c.view().count==2);checkCatalog(true,"search-page-2");
 c.select(1);c.launch("fixture-jwt","fixture-device",10);assert(m.posts==1&&c.view().state==CloudState::queued);assert(m.body.find("\"appId\":43")!=std::string::npos&&m.body.find("\"cmsId\"")==std::string::npos);assert(m.body.find("\"bitDepth\":0")!=std::string::npos);
 assert(m.body.find("\"userAge\":25")!=std::string::npos);assert(m.nettests==1);assert(m.body.find("\"networkTestSessionId\":\"net-fixture\"")!=std::string::npos);
 c.launch("fixture-jwt","fixture-device",11);assert(m.posts==1);
 c.tick("fixture-jwt","fixture-device",12);assert(c.view().state==CloudState::queued);c.tick("fixture-jwt","fixture-device",13);assert(c.view().state==CloudState::ready);
 assert(c.view().queuePosition==-1&&c.view().setupStep==-1);
 const unsigned pageRevision=c.view().revision;assert(pageRevision==5);
 assert(c.stop("fixture-jwt","fixture-device")&&m.deletes==1);assert(c.view().queuePosition==-1);assert(!*c.session().id);assert(c.view().state==CloudState::catalog);
 {
  Mock transition;
  transition.created=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-id","status":1,"sessionControlInfo":{"ip":"control.geforcenow.com","port":443}}})";
  transition.poll=R"({"requestStatus":{"statusCode":1},"session":{"status":2,"sessionControlInfo":{"ip":"control.geforcenow.com","port":443},"connectionInfo":[{"usage":14,"ip":"stream.geforcenow.com","resourcePath":"/nvst/","port":48322}]}})";
  Cloud client(request,&transition);client.load("fixture-jwt","fixture-device");client.launch("fixture-jwt","fixture-device",20);
  assert(client.view().state==CloudState::queued);
  assert(client.session().signalingSource==SignalingSource::sessionControl);
  client.tick("fixture-jwt","fixture-device",23);
  assert(client.view().state==CloudState::ready);
  assert(!std::strcmp(client.session().signaling,"wss://stream.geforcenow.com:443/nvst/"));
  assert(client.session().signalingSource==SignalingSource::streamConnection);
  assert(!std::strcmp(client.session().mediaIp,"stream.geforcenow.com"));
  assert(client.session().mediaPort==48322);
  assert(client.stop("fixture-jwt","fixture-device"));
  transition.poll=R"({"requestStatus":{"statusCode":1},"session":{"status":2}})";
  client.launch("fixture-jwt","fixture-device",30);client.tick("fixture-jwt","fixture-device",33);
  assert(client.view().state==CloudState::queued);
  assert(!*client.session().signaling&&!*client.session().mediaIp&&client.session().mediaPort==0);
  assert(client.session().signalingSource==SignalingSource::none);
  assert(client.stop("fixture-jwt","fixture-device"));
  transition.created=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"fixture-id","status":1,"connectionInfo":[{"usage":14,"ip":"old.geforcenow.com","port":48322}]}})";
  transition.poll=R"({"requestStatus":{"statusCode":1},"session":{"status":2,"sessionControlInfo":{"ip":"new.geforcenow.com","port":443}}})";
  client.launch("fixture-jwt","fixture-device",40);client.tick("fixture-jwt","fixture-device",43);
  assert(client.view().state==CloudState::ready);
  assert(!std::strcmp(client.session().signaling,"wss://new.geforcenow.com:443/nvst/"));
  assert(client.session().signalingSource==SignalingSource::sessionControl);
  assert(!std::strcmp(client.session().mediaIp,"new.geforcenow.com")&&client.session().mediaPort==0);
  assert(client.stop("fixture-jwt","fixture-device"));
 }
 for(const char* address:{
 R"({"requestStatus":{"statusCode":1},"session":{"status":2,"connectionInfo":[{"usage":14,"resourcePath":"rtsps://stream.geforcenow.com:48322","port":48322}]}})",
 R"({"requestStatus":{"statusCode":1},"session":{"status":2,"connectionInfo":[{"usage":14,"resourcePath":"rtsp://stream.geforcenow.com:322"}]}})"}){
 m.poll=address;c.launch("fixture-jwt","fixture-device",20);c.tick("fixture-jwt","fixture-device",23);assert(c.view().state==CloudState::ready);assert(!std::strcmp(c.session().signaling,"wss://stream.geforcenow.com/nvst/"));assert(c.stop("fixture-jwt","fixture-device"));
 }
 struct NetworkCase {const char* response;const char* signaling;const char* ip;int port;};
 for(const auto& fixture:{
  NetworkCase{R"({"requestStatus":{"statusCode":1},"session":{"status":2,"connectionInfo":[{"usage":16,"ip":"control.geforcenow.com","resourcePath":"/control/","port":443},{"usage":14,"ip":"stream.geforcenow.com","resourcePath":"/nvst/","port":48322}]}})","wss://stream.geforcenow.com:443/nvst/","stream.geforcenow.com",48322},
  NetworkCase{R"({"requestStatus":{"statusCode":1},"session":{"status":2,"connectionInfo":[{"usage":14,"ip":"203.0.113.16","resourcePath":"/nvst/","port":48010}]}})","wss://203.0.113.16:443/nvst/","203.0.113.16",48010},
  NetworkCase{R"({"requestStatus":{"statusCode":1},"session":{"status":2,"connectionInfo":[{"usage":14,"resourcePath":"wss://stream.geforcenow.com:8443/nvst/","port":48322}]}})","wss://stream.geforcenow.com:8443/nvst/","stream.geforcenow.com",48322},
  NetworkCase{R"({"requestStatus":{"statusCode":1},"session":{"status":2,"sessionControlInfo":{"ip":"control.geforcenow.com","port":443}}})","wss://control.geforcenow.com:443/nvst/","control.geforcenow.com",0},
  NetworkCase{R"({"requestStatus":{"statusCode":1},"session":{"status":2,"connectionInfo":[{"usage":14,"resourcePath":"rtsps://203.0.113.10:48322"}]}})","wss://203.0.113.10/nvst/","203.0.113.10",48322},
  NetworkCase{R"({"requestStatus":{"statusCode":1},"session":{"status":2,"connectionInfo":[{"usage":14,"ip":"203.0.113.10","port":443},{"usage":14,"ip":["203.0.113.11"],"port":48322}]}})","wss://203.0.113.10:443/nvst/","203.0.113.11",48322},
  NetworkCase{R"({"requestStatus":{"statusCode":1},"session":{"status":2,"signalingUrl":"wss://explicit.geforcenow.com/nvst/","connectionInfo":[{"usage":2,"resourcePath":"udp://203.0.113.12:48010"},{"usage":17,"ip":"203.0.113.13","port":48011},{"usage":14,"ip":"203.0.113.14","port":48322}]}})","wss://explicit.geforcenow.com/nvst/","203.0.113.12",48010},
  NetworkCase{R"({"requestStatus":{"statusCode":1},"session":{"status":2,"serverIp":"203.0.113.15","connectionInfo":[{"usage":14,"resourcePath":"/nvst/","port":48322}]}})","wss://203.0.113.15:443/nvst/","203.0.113.15",48322},
  // OpenNOW-Switch #49: string numbers, protocol-4 signaling ports, bare IPv6 hosts, https signaling URLs and placeholder hosts.
  NetworkCase{R"({"requestStatus":{"statusCode":1},"session":{"status":2,"connectionInfo":[{"usage":"14","ip":"203.0.113.20","resourcePath":"/nvst/","port":"48322"}]}})","wss://203.0.113.20:443/nvst/","203.0.113.20",48322},
  NetworkCase{R"({"requestStatus":{"statusCode":1},"session":{"status":2,"connectionInfo":[{"usage":14,"appLevelProtocol":4,"ip":"203.0.113.21","resourcePath":"/nvst/","port":8443}]}})","wss://203.0.113.21:8443/nvst/","203.0.113.21",8443},
  NetworkCase{R"({"requestStatus":{"statusCode":1},"session":{"status":2,"connectionInfo":[{"usage":14,"ip":"2001:db8::10","resourcePath":"/nvst/","port":48322}]}})","wss://[2001:db8::10]:443/nvst/","2001:db8::10",48322},
  NetworkCase{R"({"requestStatus":{"statusCode":1},"session":{"status":2,"signalingUrl":"https://explicit.geforcenow.com:9443/nvst/","connectionInfo":[{"usage":2,"ip":"203.0.113.23","port":48010}]}})","wss://explicit.geforcenow.com:9443/nvst/","203.0.113.23",48010},
  NetworkCase{R"({"requestStatus":{"statusCode":1},"session":{"status":2,"signalingUrl":"wss://user@explicit.geforcenow.com/nvst/","connectionInfo":[{"usage":14,"ip":".cloudmatchbeta.nvidiagrid.net","resourcePath":"/nvst/","port":48322},{"usage":14,"ip":"0.0.0.0","resourcePath":"/nvst/","port":48321},{"usage":14,"ip":"203.0.113.22","resourcePath":"/nvst/","port":48010}]}})","wss://203.0.113.22:443/nvst/","203.0.113.22",48010},
  NetworkCase{R"({"requestStatus":{"statusCode":1},"session":{"status":2,"signalingUrl":"wss://[not-ip]:443junk/nvst/","connectionInfo":[{"usage":14,"ip":"::","resourcePath":"/nvst/","port":48322},{"usage":14,"resourcePath":"wss://bad..host/nvst/","port":48321},{"usage":14,"ip":"203.0.113.24","resourcePath":"/nvst/","port":48010}]}})","wss://203.0.113.24:443/nvst/","203.0.113.24",48010}
 }){
  m.poll=fixture.response;c.launch("fixture-jwt","fixture-device",20);c.tick("fixture-jwt","fixture-device",23);
  assert(c.view().state==CloudState::ready);
  assert(!std::strcmp(c.session().signaling,fixture.signaling));
  assert(!std::strcmp(c.session().mediaIp,fixture.ip));
  assert(c.session().mediaPort==fixture.port);
  assert(c.stop("fixture-jwt","fixture-device"));
 }
 m.poll=R"({"requestStatus":{"statusCode":1},"session":{"status":2}})";c.launch("fixture-jwt","fixture-device",30);c.tick("fixture-jwt","fixture-device",33);assert(std::strstr(c.view().message,"no supported streaming address"));c.stop("fixture-jwt","fixture-device");
 // A ready seat that never gets a usable address is retained but no longer polled forever.
 c.launch("fixture-jwt","fixture-device",50);
 for(unsigned poll=1;poll<=12;++poll){assert(c.view().state==CloudState::queued);c.tick("fixture-jwt","fixture-device",50+3*poll);}
 assert(c.view().state==CloudState::failed&&std::strstr(c.view().message,"usable streaming address")&&*c.session().id);
 assert(c.stop("fixture-jwt","fixture-device"));
 m.poll=R"({"requestStatus":{"statusCode":1},"session":{"status":1,"seatSetupInfo":{"seatSetupStep":3}}})";c.launch("fixture-jwt","fixture-device",40);c.tick("fixture-jwt","fixture-device",43);assert(std::strstr(c.view().message,"Configuring"));assert(c.view().setupStep==3&&c.view().queuePosition==-1);c.stop("fixture-jwt","fixture-device");
 m.poll=R"({"requestStatus":{"statusCode":1},"session":{"status":6}})";
 c.launch("fixture-jwt","fixture-device",40);c.tick("fixture-jwt","fixture-device",43);
 assert(c.view().state==CloudState::queued);assert(std::strstr(c.view().message,"resuming"));
 m.poll=nullptr;c.tick("fixture-jwt","fixture-device",46);assert(c.view().state==CloudState::ready);assert(c.stop("fixture-jwt","fixture-device"));
 m.created=R"({"requestStatus":{"statusCode":41,"statusDescription":"APP_PATCHING_STATUS"},"session":{"sessionId":"patching-fixture","status":1}})";
 c.launch("fixture-jwt","fixture-device",40);
 assert(c.view().state==CloudState::queued);assert(!std::strcmp(c.session().id,"patching-fixture"));assert(std::strstr(c.view().message,"patching"));
 m.created=nullptr;m.poll=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"patching-fixture","status":2,"signalingUrl":"wss://test.geforcenow.com/nvst/"}})";c.tick("fixture-jwt","fixture-device",43);assert(c.view().state==CloudState::ready);assert(c.stop("fixture-jwt","fixture-device"));m.poll=nullptr;
 // A patching poll may omit the session object; keep waiting on the held seat instead of failing it.
 m.created=R"({"requestStatus":{"statusCode":41,"statusDescription":"APP_PATCHING_STATUS"},"session":{"sessionId":"patching-fixture","status":1}})";
 c.launch("fixture-jwt","fixture-device",60);m.created=nullptr;
 m.poll=R"({"requestStatus":{"statusCode":41,"statusDescription":"APP_PATCHING_STATUS"}})";c.tick("fixture-jwt","fixture-device",63);
 assert(c.view().state==CloudState::queued&&std::strstr(c.view().message,"patching")&&!std::strcmp(c.session().id,"patching-fixture"));
 m.poll=R"({"requestStatus":{"statusCode":1},"session":{"sessionId":"patching-fixture","status":2,"signalingUrl":"wss://test.geforcenow.com/nvst/"}})";c.tick("fixture-jwt","fixture-device",66);
 assert(c.view().state==CloudState::ready);assert(c.stop("fixture-jwt","fixture-device"));m.poll=nullptr;
 for(long status:{404L,410L}){
  c.launch("fixture-jwt","fixture-device",40);m.stopStatus=status;
  assert(c.stop("fixture-jwt","fixture-device"));assert(!*c.session().id);assert(c.view().state==CloudState::catalog);
 }
 for(bool networkError:{false,true}){
  m.stopStatus=200;c.launch("fixture-jwt","fixture-device",40);m.stopStatus=networkError?200:503;m.stopError=networkError;
  assert(!c.stop("fixture-jwt","fixture-device"));assert(!std::strcmp(c.session().id,"fixture-id"));
  const auto posts=m.posts;c.launch("fixture-jwt","fixture-device",41);assert(m.posts==posts);
  m.stopStatus=200;m.stopError=false;assert(c.stop("fixture-jwt","fixture-device"));assert(c.view().state==CloudState::catalog);
 }
 // The allocation request and net-test must match every negotiated profile.
 for(auto profile:{StreamProfile::quality,StreamProfile::smooth,StreamProfile::experimental,StreamProfile::compatibility,StreamProfile::native_hdr120,StreamProfile::native_hdr60,StreamProfile::native_4k120,StreamProfile::native_1080,StreamProfile::native_hdr90,StreamProfile::native_4k90}){
  c.launch("fixture-jwt","fixture-device",50,settingsFor(profile));
  const auto settings=settingsFor(profile);
  auto* root=cJSON_Parse(m.body.c_str());assert(root);
  auto* request=cJSON_GetObjectItemCaseSensitive(root,"sessionRequestData");
  auto* controllers=cJSON_GetObjectItemCaseSensitive(request,"availableSupportedControllers");
  assert(cJSON_IsArray(controllers)&&cJSON_GetArraySize(controllers)==1&&cJSON_GetArrayItem(controllers,0)->valueint==2);
  assert(cJSON_GetObjectItemCaseSensitive(request,"remoteControllersBitmap")->valueint==1);
  assert(cJSON_GetObjectItemCaseSensitive(request,"appLaunchMode")->valueint==2);
  auto* features=cJSON_GetObjectItemCaseSensitive(request,"requestedStreamingFeatures");
  auto* monitor=cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(request,"clientRequestMonitorSettings"),0);
  assert(cJSON_GetObjectItemCaseSensitive(features,"maxBitrateKbps")->valueint==settings.bitrate_kbps);
  assert(cJSON_GetObjectItemCaseSensitive(features,"codec")->valueint==(settings.codec()==VideoCodec::hevc?2:1));
  assert(cJSON_GetObjectItemCaseSensitive(features,"bitDepth")->valueint==(settings.tenBit()?1:0));
  assert(cJSON_GetObjectItemCaseSensitive(features,"audioChannelCount")->valueint==2);
  assert((cJSON_GetObjectItemCaseSensitive(features,"dynamicStreamingMode")==nullptr)==(settings.network==NetworkPolicy::fixed));
  assert(cJSON_GetObjectItemCaseSensitive(request,"sdrHdrMode")->valueint==(settings.hdr()?1:0));
  assert(cJSON_GetObjectItemCaseSensitive(monitor,"widthInPixels")->valueint==settings.width);
  assert(cJSON_GetObjectItemCaseSensitive(monitor,"heightInPixels")->valueint==settings.height);
  assert(cJSON_GetObjectItemCaseSensitive(monitor,"framesPerSecond")->valueint==settings.fps);
  const auto* display=cJSON_GetObjectItemCaseSensitive(monitor,"displayData");
  if(settings.hdr()){
   assert(cJSON_IsObject(display));
   assert(cJSON_GetObjectItemCaseSensitive(display,"desiredContentMaxLuminance")->valueint==1000);
   assert(cJSON_GetObjectItemCaseSensitive(display,"desiredContentMinLuminance")->valueint==0);
   assert(cJSON_GetObjectItemCaseSensitive(display,"desiredContentMaxFrameAverageLuminance")->valueint==400);
  }else assert(cJSON_IsNull(display));
  cJSON_Delete(root);
  root=cJSON_Parse(m.netBody.c_str());assert(root);
  auto* net=cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root,"netTestRequestData"),"netTestProfile");
  assert(cJSON_GetObjectItemCaseSensitive(net,"widthInPixels")->valueint==settings.width);
  assert(cJSON_GetObjectItemCaseSensitive(net,"heightInPixels")->valueint==settings.height);
  assert(cJSON_GetObjectItemCaseSensitive(net,"framesPerSecond")->valueint==settings.fps);
  cJSON_Delete(root);
  assert(c.session().settings==settings);c.stop("fixture-jwt","fixture-device");
 }
 {
  Mock snapshot;Cloud client(request,&snapshot);client.load("fixture-jwt","fixture-device");
  StreamSettings custom{1440,1080,47,32000,VideoMode::hevcMain10SdrHardware,QualityMode::clarity,NetworkPolicy::adaptive};
  const auto expected=custom;snapshot.mutateSettings=&custom;
  client.launch("fixture-jwt","fixture-device",50,custom);
  assert(custom==StreamSettings{}&&client.session().settings==expected);
  auto* root=cJSON_Parse(snapshot.body.c_str());assert(root);
  auto* req=cJSON_GetObjectItemCaseSensitive(root,"sessionRequestData");
  auto* controllers=cJSON_GetObjectItemCaseSensitive(req,"availableSupportedControllers");
  assert(cJSON_IsArray(controllers)&&cJSON_GetArraySize(controllers)==1&&cJSON_GetArrayItem(controllers,0)->valueint==2);
  assert(cJSON_GetObjectItemCaseSensitive(req,"remoteControllersBitmap")->valueint==1);
  assert(cJSON_GetObjectItemCaseSensitive(req,"appLaunchMode")->valueint==2);
  auto* features=cJSON_GetObjectItemCaseSensitive(req,"requestedStreamingFeatures");
  auto* monitor=cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(req,"clientRequestMonitorSettings"),0);
  assert(cJSON_GetObjectItemCaseSensitive(features,"bitDepth")->valueint==1);
  assert(cJSON_GetObjectItemCaseSensitive(features,"codec")->valueint==2);
  assert(cJSON_GetObjectItemCaseSensitive(features,"dynamicStreamingMode")->valueint==3);
  assert(cJSON_GetObjectItemCaseSensitive(features,"maxBitrateKbps")->valueint==32000);
  assert(cJSON_GetObjectItemCaseSensitive(req,"sdrHdrMode")->valueint==0);
  assert(cJSON_GetObjectItemCaseSensitive(monitor,"widthInPixels")->valueint==1440);
  assert(cJSON_GetObjectItemCaseSensitive(monitor,"heightInPixels")->valueint==1080);
  assert(cJSON_GetObjectItemCaseSensitive(monitor,"framesPerSecond")->valueint==47);cJSON_Delete(root);
  client.tick("fixture-jwt","fixture-device",53);assert(client.session().settings==expected);
  assert(client.stop("fixture-jwt","fixture-device"));
  assert(client.session().settings==StreamSettings{}&&!*client.session().id&&!*client.session().signaling&&!*client.session().mediaIp);
  custom=expected;custom.fps=240;const auto requests=snapshot.nettests;
  client.launch("fixture-jwt","fixture-device",60,custom);
  assert(client.view().launchError&&snapshot.nettests==requests&&!*client.session().id);
 }
 m.reject=true;c.launch("fixture-jwt","fixture-device",20);assert(c.view().state==CloudState::failed);assert(std::strstr(c.view().message,"INTERNAL_ERROR_STATUS"));assert(std::strstr(c.view().message,"unified 123"));
 assert(c.view().launchError&&!*c.session().id);
 c.dismissLaunchError();assert(!c.view().launchError&&c.view().state==CloudState::catalog);
 m.reject=false;
 {
  assert(artworkUrl("https://img.nvidiagrid.net/apps/101611411/ZZ/GAME_BOX_ART_01_1f4d5087.jpg"));
  for(const char* bad:{"http://img.nvidiagrid.net/apps/1/a.jpg","https://img.nvidiagrid.net.evil.test/apps/1/a.jpg","https://img.nvidiagrid.net/apps/../token",
      "https://img.nvidiagrid.net/apps/1/a.jpg?token=1","https://img.nvidiagrid.net/apps/1/a b.jpg","https://img.nvidiagrid.net/apps/","https://evil.test/apps/1.jpg",""})
   assert(!artworkUrl(bad));
  std::string longUrl="https://img.nvidiagrid.net/apps/";longUrl.append(200,'a');assert(!artworkUrl(longUrl.c_str()));
  for(const char* status:{"MANUAL","PLATFORM_SYNC","IN_LIBRARY"})assert(ownedLibraryStatus(status));
  for(const char* status:{"NOT_OWNED","","UNKNOWN","manual"})assert(!ownedLibraryStatus(status));
  assert(!ownedLibraryStatus(nullptr));
  CloudView parsed;char next[128]{};
  const char* mixed=R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[
   {"title":"Owned","images":{"GAME_BOX_ART":"https://img.nvidiagrid.net/apps/1/ZZ/GAME_BOX_ART_01_a.jpg","KEY_ART":"https://img.nvidiagrid.net/apps/1/ZZ/KEY_ART_01_b.jpg","HERO_IMAGE":"https://img.nvidiagrid.net/apps/1/ZZ/HERO_IMAGE_01_c.jpg"},
    "variants":[{"id":"11","appStore":"STEAM","gfn":{"library":{"status":"PLATFORM_SYNC"}}},{"id":"12","appStore":"EPIC","gfn":{"library":{"status":"NOT_OWNED"}}},{"id":"13","appStore":"XBOX"}]},
   {"title":"Fallback art","images":{"GAME_BOX_ART":"https://evil.test/a.jpg","KEY_ART":"https://img.nvidiagrid.net/apps/2/ZZ/KEY_ART_01_d.jpg","TV_BANNER":"https://img.nvidiagrid.net/apps/2/ZZ/TV_BANNER_01_e.jpg"},
    "variants":[{"id":"21","appStore":"GOG","gfn":{"library":{"status":"MANUAL"}}}]},
   {"title":"No art","variants":[{"id":"31","appStore":"STEAM","gfn":{"library":{"status":"IN_LIBRARY"}}}]}]}}})";
  assert(parseCatalog(response(mixed),parsed,next,sizeof(next),true));
  assert(parsed.count==3);
  assert(!std::strcmp(parsed.games[0].id,"11")&&parsed.games[0].owned);
  assert(!std::strcmp(parsed.games[0].art,"https://img.nvidiagrid.net/apps/1/ZZ/GAME_BOX_ART_01_a.jpg"));
  assert(!std::strcmp(parsed.games[0].hero,"https://img.nvidiagrid.net/apps/1/ZZ/HERO_IMAGE_01_c.jpg"));
  assert(!std::strcmp(parsed.games[1].id,"21")&&!std::strcmp(parsed.games[1].art,"https://img.nvidiagrid.net/apps/2/ZZ/KEY_ART_01_d.jpg"));
  assert(!std::strcmp(parsed.games[1].hero,"https://img.nvidiagrid.net/apps/2/ZZ/TV_BANNER_01_e.jpg"));
  assert(!std::strcmp(parsed.games[2].id,"31")&&!*parsed.games[2].art&&!*parsed.games[2].hero);
  next[0]=0;
  assert(parseCatalog(response(mixed),parsed,next,sizeof(next),false));
  assert(parsed.count==5&&parsed.games[0].owned&&!parsed.games[1].owned&&!parsed.games[2].owned&&parsed.games[3].owned);
  const char* empty=R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[{"title":"Unowned","variants":[{"id":"41","appStore":"STEAM","gfn":{"library":{"status":"NOT_OWNED"}}}]}]}}})";
  next[0]=0;assert(parseCatalog(response(empty),parsed,next,sizeof(next),true));assert(parsed.count==0&&std::strstr(parsed.message,"library"));
 }
 {
  Mock pages;Cloud client(request,&pages);
  pages.catalog=R"({"data":{"apps":{"pageInfo":{"hasNextPage":true,"endCursor":"lib-2"},"items":[{"title":"Library One","variants":[{"id":"51","appStore":"STEAM","gfn":{"library":{"status":"MANUAL"}}},{"id":"52","appStore":"EPIC","gfn":{"library":{"status":"NOT_OWNED"}}}]}]}}})";
  client.loadPage(CatalogSource::library,0,"fixture-jwt","fixture-device");
  assert(client.library().state==CloudState::catalog&&client.library().count==1&&client.library().hasNext&&client.library().page==0);
  assert(client.view().state==CloudState::idle&&client.view().count==0);
  auto* root=cJSON_Parse(pages.catalogBody.c_str());assert(root);
  assert(std::strstr(cJSON_GetObjectItemCaseSensitive(root,"query")->valuestring,"variants.gfn.library.lastPlayedDate:DESC,computedValues.libraryAddedDate:DESC,sortName:ASC"));
  assert(std::strstr(cJSON_GetObjectItemCaseSensitive(root,"query")->valuestring,"images{GAME_BOX_ART KEY_ART HERO_IMAGE TV_BANNER}"));
  auto* vars=cJSON_GetObjectItemCaseSensitive(root,"variables");
  auto* status=cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(vars,"filters"),"variants"),"gfn"),"library"),"status");
  assert(!std::strcmp(cJSON_GetObjectItemCaseSensitive(status,"notEquals")->valuestring,"NOT_OWNED"));
  assert(cJSON_GetObjectItemCaseSensitive(vars,"fetchCount")->valueint==static_cast<int>(catalogPageSize));
  assert(!cJSON_GetObjectItemCaseSensitive(vars,"searchString"));
  cJSON_Delete(root);
  const unsigned firstRevision=client.library().revision;
  pages.catalog=R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[{"title":"Library Two","variants":[{"id":"61","appStore":"XBOX","gfn":{"library":{"status":"IN_LIBRARY"}}}]}]}}})";
  client.loadPage(CatalogSource::library,1,"fixture-jwt","fixture-device");
  root=cJSON_Parse(pages.catalogBody.c_str());assert(root);
  assert(!std::strcmp(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root,"variables"),"cursor")->valuestring,"lib-2"));
  cJSON_Delete(root);
  assert(client.library().page==1&&!client.library().hasNext&&!std::strcmp(client.library().games[0].id,"61")&&client.library().revision==firstRevision+1);
  client.loadPage(CatalogSource::library,2,"fixture-jwt","fixture-device");
  assert(client.library().state==CloudState::failed&&client.library().count==1&&!std::strcmp(client.library().games[0].id,"61"));
  pages.catalog=R"({"data":{"apps":{"pageInfo":{"hasNextPage":true,"endCursor":"lib-2"},"items":[{"title":"Library One","variants":[{"id":"51","appStore":"STEAM","gfn":{"library":{"status":"MANUAL"}}}]}]}}})";
  client.loadPage(CatalogSource::library,0,"fixture-jwt","fixture-device");
  root=cJSON_Parse(pages.catalogBody.c_str());assert(root);
  assert(!std::strcmp(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root,"variables"),"cursor")->valuestring,""));
  cJSON_Delete(root);
  assert(client.library().page==0&&!std::strcmp(client.library().games[0].id,"51"));
  pages.catalog=R"({"errors":[{"message":"denied"}]})";
  client.loadPage(CatalogSource::library,1,"fixture-jwt","fixture-device");
  assert(client.library().state==CloudState::failed&&client.library().count==1&&!std::strcmp(client.library().games[0].id,"51"));
  assert(std::strstr(client.library().message,"Library request failed"));
  assert(client.view().state==CloudState::idle&&!client.view().count);
  client.launchEntry(CatalogSource::library,0,"fixture-jwt","fixture-device",50,settingsFor(StreamProfile::quality));
  assert(pages.posts==0&&!*client.session().id);
  pages.catalog=R"({"data":{"apps":{"pageInfo":{"hasNextPage":true,"endCursor":"lib-2"},"items":[{"title":"Library One","variants":[{"id":"51","appStore":"STEAM","gfn":{"library":{"status":"MANUAL"}}}]}]}}})";
  client.loadPage(CatalogSource::library,0,"fixture-jwt","fixture-device");
  pages.catalog=nullptr;
  client.load("fixture-jwt","fixture-device");
  assert(client.view().count==2&&client.library().count==1&&client.library().state==CloudState::catalog);
  client.launchEntry(CatalogSource::library,0,"fixture-jwt","fixture-device",50,settingsFor(StreamProfile::quality));
  assert(pages.body.find("\"appId\":51")!=std::string::npos);
  assert(!std::strcmp(client.view().current.id,"51")&&!std::strcmp(client.view().current.title,"Library One"));
  client.loadPage(CatalogSource::library,0,"fixture-jwt","fixture-device");
  assert(client.library().state==CloudState::catalog&&!std::strcmp(client.library().games[0].id,"51"));
  assert(client.stop("fixture-jwt","fixture-device"));
  client.launchEntry(CatalogSource::library,5,"fixture-jwt","fixture-device",60,settingsFor(StreamProfile::quality));
  assert(pages.posts==1&&!*client.session().id);
 }
 {
  Mock filtered;Cloud client(request,&filtered);
  filtered.byCursor[""]=R"({"data":{"apps":{"pageInfo":{"hasNextPage":true,"endCursor":"c1"},"items":[{"title":"Unknown","variants":[{"id":"70","appStore":"STEAM"}]},{"title":"Not owned","variants":[{"id":"71","appStore":"EPIC","gfn":{"library":{"status":"NOT_OWNED"}}}]}]}}})";
  filtered.byCursor["c1"]=R"({"data":{"apps":{"pageInfo":{"hasNextPage":true,"endCursor":"c2"},"items":[{"title":"Owned later","variants":[{"id":"72","appStore":"XBOX","gfn":{"library":{"status":"PLATFORM_SYNC"}}}]}]}}})";
  filtered.byCursor["c2"]=R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[{"title":"Last owned","variants":[{"id":"73","appStore":"GOG","gfn":{"library":{"status":"MANUAL"}}}]}]}}})";
  client.loadPage(CatalogSource::library,0,"fixture-jwt","fixture-device");
  assert(client.library().state==CloudState::catalog&&client.library().count==1&&client.library().page==1);
  assert(!std::strcmp(client.library().games[0].id,"72")&&client.library().hasNext&&filtered.graphql==2);
  client.loadPage(CatalogSource::library,2,"fixture-jwt","fixture-device");
  assert(client.library().page==2&&!std::strcmp(client.library().games[0].id,"73")&&!client.library().hasNext);
  client.loadPage(CatalogSource::library,1,"fixture-jwt","fixture-device",-1);
  assert(client.library().page==1&&!std::strcmp(client.library().games[0].id,"72"));
  filtered.graphql=0;
  client.loadPage(CatalogSource::library,0,"fixture-jwt","fixture-device",-1);
  assert(client.library().page==1&&!std::strcmp(client.library().games[0].id,"72")&&filtered.graphql==2);
  Mock barren;Cloud scanning(request,&barren);
  std::string pages[emptyPageSkips+3];
  for(unsigned i=0;i<emptyPageSkips+3;++i) {
   pages[i]=std::string(R"({"data":{"apps":{"pageInfo":{"hasNextPage":true,"endCursor":"e)")+std::to_string(i+1)+R"("},"items":[{"title":"Nope","variants":[{"id":"80","appStore":"STEAM","gfn":{"library":{"status":"NOT_OWNED"}}}]}]}}})";
   barren.byCursor[i?"e"+std::to_string(i):std::string()]=pages[i].c_str();
  }
  scanning.loadPage(CatalogSource::library,0,"fixture-jwt","fixture-device");
  assert(scanning.library().state==CloudState::catalog&&!scanning.library().count&&scanning.library().hasNext);
  assert(scanning.library().page==emptyPageSkips&&barren.graphql==emptyPageSkips+1);
  scanning.loadPage(CatalogSource::library,scanning.library().page+1,"fixture-jwt","fixture-device");
  assert(scanning.library().page>emptyPageSkips);
  Mock lonely;Cloud none(request,&lonely);
  lonely.byCursor[""]=R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[{"title":"Nope","variants":[{"id":"81","appStore":"STEAM"}]}]}}})";
  none.loadPage(CatalogSource::library,0,"fixture-jwt","fixture-device");
  assert(none.library().state==CloudState::catalog&&!none.library().count&&!none.library().hasNext&&lonely.graphql==1);
 }
 {
  Mock queries;Cloud client(request,&queries);
  queries.byCursor[""]=R"({"data":{"apps":{"pageInfo":{"hasNextPage":true,"endCursor":"a1"},"items":[{"title":"Query A","variants":[{"id":"90","appStore":"STEAM"}]}]}}})";
  queries.byCursor["a1"]=R"({"data":{"apps":{"pageInfo":{"hasNextPage":true,"endCursor":"a2"},"items":[{"title":"Query A page 2","variants":[{"id":"91","appStore":"STEAM"}]}]}}})";
  client.load("fixture-jwt","fixture-device","alpha");
  client.load("fixture-jwt","fixture-device","",true);
  assert(client.view().page==1&&client.view().hasNext);
  client.loadPage(CatalogSource::browse,0,"fixture-jwt","fixture-device");
  assert(client.view().page==0&&client.view().hasNext);
  queries.graphql=0;
  client.loadPage(CatalogSource::browse,2,"fixture-jwt","fixture-device");
  assert(client.view().state==CloudState::failed&&queries.graphql==0);
  queries.byCursor.erase("");
  client.load("fixture-jwt","fixture-device","beta");
  assert(client.view().state==CloudState::failed&&client.view().count==0&&!client.view().hasNext&&client.view().page==0&&queries.graphql==1);
  client.load("fixture-jwt","fixture-device","",true);
  client.loadPage(CatalogSource::browse,1,"fixture-jwt","fixture-device");
  assert(queries.graphql==1&&client.view().count==0);
  auto* root=cJSON_Parse(queries.catalogBody.c_str());assert(root);
  assert(!std::strcmp(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root,"variables"),"searchString")->valuestring,"beta"));
  assert(!std::strcmp(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root,"variables"),"cursor")->valuestring,""));
  cJSON_Delete(root);
 }
 {
  // Game language validation (matching OpenNOW language.rs) and anonymous overallGfnSupportedLanguages fetch.
  for(const char* valid:{"en_US","ru_RU","es_419","zh_Hant_TW","sr-Latn-RS","future_001","EN-us"})
   assert(validGameLanguage(valid));
  for(const char* invalid:{"","auto","AUTO","system","SYSTEM","en US","en\nUS","en__US","en/US","1en","en_","_en"})
   assert(!validGameLanguage(invalid));
  // 63 bytes fit char[64]; a valid 64-byte code would be stored and sent truncated.
  const std::string longest="aaaaaaa_bbbbbbb_ccccccc_ddddddd_eeeeeee_fffffff_ggggggg_hhhhhhh";
  char stored[gameLanguageSize];setGameLanguage(stored,longest.c_str());
  assert(longest.size()==63&&validGameLanguage(longest.c_str())&&longest==stored);
  assert(!validGameLanguage(("a"+longest).c_str()));
  struct LangMock {
   std::string url,body;bool sawAuth=false,sawDevice=false;long status=200;
   const char* reply=R"({"data":{"overallGfnSupportedLanguages":[{"language":"en_US"},{"language":"ru_RU"},{"language":"zh_TW"},{"language":"en_US"}]}})";
   const char* error=nullptr;
  } lm;
  const auto langReq=[](void* p,const char* method,const char* url,const char* body,const char* bearer,const char* device)->Response {
   auto& m=*static_cast<LangMock*>(p);
   assert(!std::strcmp(method,"POST"));
   m.url=url;m.body=body?body:"";m.sawAuth=bearer!=nullptr;m.sawDevice=device!=nullptr;
   return {m.status,const_cast<char*>(m.reply),std::strlen(m.reply),m.error};
  };
  Cloud langClient(langReq,&lm);
  GameLanguageView view;
  assert(langClient.fetchGameLanguages(view));
  assert(lm.url==publicGraphqlUrl&&!lm.sawAuth&&!lm.sawDevice);
  assert(lm.body==R"({"query":"{ overallGfnSupportedLanguages { language } }"})");
  assert(view.loaded&&!view.loading&&!*view.error&&view.count==3);
  assert(!std::strcmp(view.items[0],"en_US")&&!std::strcmp(view.items[1],"ru_RU")&&!std::strcmp(view.items[2],"zh_TW"));
  // Failure preserves the previous list and records an error.
  lm.status=500;lm.reply=R"({"data":{"overallGfnSupportedLanguages":[]},"errors":[{"message":"fail"}]})";
  assert(!langClient.fetchGameLanguages(view));
  assert(view.count==3&&view.loaded&&*view.error);
  // Invalid payloads are rejected.
  GameLanguageView empty;
  for(const char* bad:{R"({"data":{"overallGfnSupportedLanguages":[]}})",R"({"data":{"overallGfnSupportedLanguages":[{"language":"auto"}]}})",R"({"data":{"overallGfnSupportedLanguages":[{"language":"en/US"}]}})",R"({"errors":[{"message":"Forbidden"}],"data":{"overallGfnSupportedLanguages":null}})"}) {
   assert(!parseGameLanguages(response(bad),empty));
   assert(!empty.count&&!empty.loaded);
  }
  assert(!std::strcmp(stepGameLanguage(view,"en_US",1),"ru_RU"));
  assert(!std::strcmp(stepGameLanguage(view,"en_US",-1),"zh_TW"));
  assert(!std::strcmp(stepGameLanguage(view,"de_DE",1),"en_US")); // unlisted saved code kept at index 0
  char label[96];
  assert(!std::strcmp(gameLanguageLabel("ru_RU",label,sizeof(label)),"Russian (ru_RU)"));
  assert(!std::strcmp(gameLanguageLabel("xx_YY",label,sizeof(label)),"xx_YY"));
  // WebRTC create and resume URLs carry languageCode from StreamSettings / Cloud::gameLanguage.
  Mock mock;Cloud client(request,&mock);client.load("fixture-jwt","fixture-device");
  StreamSettings ru;setGameLanguage(ru.game_language,"ru_RU");
  client.launch("fixture-jwt","fixture-device",1,ru);
  bool sawCreateRu=false;for(const auto& u:mock.urls)if(u.find("/v2/session?")!=std::string::npos&&u.find("languageCode=ru_RU")!=std::string::npos)sawCreateRu=true;
  assert(sawCreateRu);
  assert(client.stop("fixture-jwt","fixture-device"));
  mock.urls.clear();
  client.setGameLanguage("ru_RU");
  auto seat=existingSeat();auto listed=remoteList(seat),lookup=envelope(seat);
  mock.remote=listed.c_str();mock.lookup=lookup.c_str();
  assert(client.recover("fixture-jwt","fixture-device",2,ru)==RecoveryResult::pending);
  bool sawResumeRu=false;for(const auto& u:mock.urls)if(u.find("/v2/session/fixture-id?")!=std::string::npos&&u.find("languageCode=ru_RU")!=std::string::npos)sawResumeRu=true;
  assert(sawResumeRu);
 }
 {
  struct SyncMock {
   std::string userAccount;
   long userAccountStatus=200;
   const char* userAccountError=nullptr;
   std::vector<std::string> alsUrls,alsBodies;
   std::map<std::string,long> alsStatuses;
   const char* alsError=nullptr;
   unsigned accountQueries=0,libraryQueries=0,sessionCalls=0;
   long libraryStatus=200;
   std::string lastCatalogBody;
   static Response req(void* p,const char*,const char* url,const char* body,const char*,const char*) {
    auto& m=*static_cast<SyncMock*>(p);
    if(std::strstr(url,"serviceUrls"))return response(R"({"gfnServiceInfo":{"gfnServiceEndpoints":[{"idpId":"PDiAhv2kJTFeQ7WOPqiQ2tRZ7lGhR2X11dXvM4TZSxg","streamingServiceUrl":"https://test.geforcenow.com/"}]}})");
    if(std::strstr(url,"serverInfo"))return response(R"({"requestStatus":{"statusCode":1,"serverId":"GFN-PC"},"metaData":[]})");
    if(std::strstr(url,"als.geforcenow.com/v1/sync/")) {
     m.alsUrls.emplace_back(url);m.alsBodies.emplace_back(body?body:"");
     long status=202;if(auto it=m.alsStatuses.find(url);it!=m.alsStatuses.end())status=it->second;
     auto r=response("{}");r.status=status;r.error=m.alsError;return r;
    }
    if(std::strstr(url,"graphql")) {
     if(body&&std::strstr(body,"userAccount")) {
      ++m.accountQueries;
      auto r=response(m.userAccount.c_str());r.status=m.userAccountStatus;r.error=m.userAccountError;return r;
     }
     ++m.libraryQueries;m.lastCatalogBody=body?body:"";
     if(m.libraryStatus!=200){auto r=response("{}");r.status=m.libraryStatus;return r;}
     return response(R"({"data":{"apps":{"pageInfo":{"hasNextPage":false,"endCursor":""},"items":[{"title":"Synced Game","variants":[{"id":"101","appStore":"STEAM","gfn":{"library":{"status":"PLATFORM_SYNC"}}}]}]}}})");
    }
    if(std::strstr(url,"/v2/"))++m.sessionCalls;
    return response("{}");
   }
  };
  // Multi-store sync: STEAM + XBOX accepted, EPIC (no sync) & expired GOG skipped.
  SyncMock sm;
  sm.userAccount=R"({"data":{"userAccount":{"storesData":[
   {"store":"STEAM","accountLinkingData":{"expiresIn":"-1","accountSyncingData":{"syncState":"SYNC_SUCCESS","syncDate":"2026-12-20T10:00:00.000Z"}}},
   {"store":"EPIC","accountLinkingData":{"expiresIn":"-1","accountSyncingData":{"syncState":"SYNC_SUCCESS","syncDate":"2026-12-20T10:00:00.000Z"}}},
   {"store":"XBOX","accountLinkingData":{"expiresIn":"3600","accountSyncingData":{"syncState":"SYNC_SUCCESS","syncDate":"2026-12-20T10:00:00.000Z"}}},
   {"store":"GOG","accountLinkingData":{"expiresIn":"-120","accountSyncingData":{"syncState":"SYNC_SUCCESS","syncDate":"2026-12-20T10:00:00.000Z"}}}
  ]}}})";
  Cloud client(SyncMock::req,&sm);
  // One store request per tick, then the tick that starts the polling window.
  const auto sync=[&](std::uint64_t now){client.syncLibrary("fixture-jwt","fixture-device",now);for(int i=0;i<3;++i)client.tickLibrarySync("fixture-jwt","fixture-device",now);};
  sync(100);
  assert(sm.accountQueries==1&&sm.libraryQueries==0);
  assert(sm.alsUrls.size()==2&&sm.alsUrls[0]=="https://als.geforcenow.com/v1/sync/STEAM"&&sm.alsUrls[1]=="https://als.geforcenow.com/v1/sync/XBOX");
  assert(sm.alsBodies[0]=="{}"&&sm.alsBodies[1]=="{}");
  assert(client.librarySync().active&&client.librarySync().stage==LibrarySyncStage::syncing);
  assert(client.librarySync().total==2&&client.librarySync().completed==0&&client.librarySync().failed==0);
  assert(!std::strcmp(client.librarySync().message,"Syncing Steam & Xbox\xE2\x80\xA6"));
  // Pressing again while active is a no-op.
  client.syncLibrary("fixture-jwt","fixture-device",101);
  assert(sm.accountQueries==1&&sm.alsUrls.size()==2);
  // Poll before 2 s does nothing.
  client.tickLibrarySync("fixture-jwt","fixture-device",101);
  assert(sm.accountQueries==1);
  // Poll at 102 s: Steam finishes, Xbox still pending.
  sm.userAccount=R"({"data":{"userAccount":{"storesData":[
   {"store":"STEAM","accountLinkingData":{"expiresIn":"-1","accountSyncingData":{"syncState":"SYNC_SUCCESS","syncDate":"2026-12-20T10:00:01.000Z"}}},
   {"store":"XBOX","accountLinkingData":{"expiresIn":"3600","accountSyncingData":{"syncState":"SYNC_SUCCESS","syncDate":"2026-12-20T10:00:00.000Z"}}}
  ]}}})";
  client.tickLibrarySync("fixture-jwt","fixture-device",102);
  assert(sm.accountQueries==2&&client.librarySync().active&&client.librarySync().stage==LibrarySyncStage::syncing);
  assert(client.librarySync().completed==1&&client.librarySync().failed==0);
  assert(!std::strcmp(client.librarySync().message,"Syncing Steam & Xbox (1/2)\xE2\x80\xA6"));
  // Poll at 104 s: Xbox finishes -> transitions to refreshing.
  sm.userAccount=R"({"data":{"userAccount":{"storesData":[
   {"store":"STEAM","accountLinkingData":{"expiresIn":"-1","accountSyncingData":{"syncState":"SYNC_SUCCESS","syncDate":"2026-12-20T10:00:01.000Z"}}},
   {"store":"XBOX","accountLinkingData":{"expiresIn":"3600","accountSyncingData":{"syncState":"SYNC_SUCCESS","syncDate":"2026-12-20T10:00:02.000Z"}}}
  ]}}})";
  client.tickLibrarySync("fixture-jwt","fixture-device",104);
  assert(client.librarySync().active&&client.librarySync().stage==LibrarySyncStage::refreshing&&sm.libraryQueries==0);
  // Next tick reloads Library page 0 and finishes done.
  client.tickLibrarySync("fixture-jwt","fixture-device",105);
  assert(sm.libraryQueries==1&&!client.librarySync().active&&client.librarySync().stage==LibrarySyncStage::done);
  assert(!std::strcmp(client.librarySync().message,"Synced Steam & Xbox \xC2\xB7 Library updated"));
  // Cooldown within 60 s skips ALS/account discovery, still refreshes library, shows remaining sec.
  sync(125);
  assert(sm.accountQueries==3&&sm.alsUrls.size()==2&&sm.libraryQueries==2);
  assert(!client.librarySync().active&&client.librarySync().stage==LibrarySyncStage::cooldown);
  assert(!std::strcmp(client.librarySync().message,"Library refreshed \xC2\xB7 Store sync on cooldown (35 sec)"));
  // Banner clears after 6 s.
  client.tickLibrarySync("fixture-jwt","fixture-device",130);
  assert(client.librarySync().stage==LibrarySyncStage::cooldown);
  client.tickLibrarySync("fixture-jwt","fixture-device",131);
  assert(client.librarySync().stage==LibrarySyncStage::idle&&!*client.librarySync().message);
  // Timeout after 30 s still refreshes library and reports partial.
  sm.userAccount=R"({"data":{"userAccount":{"storesData":[
   {"store":"STEAM","accountLinkingData":{"expiresIn":"-1","accountSyncingData":{"syncState":"SYNC_SUCCESS","syncDate":"2026-12-20T10:00:01.000Z"}}}
  ]}}})";
  sm.alsUrls.clear();
  sync(200);
  assert(sm.alsUrls.size()==1&&client.librarySync().stage==LibrarySyncStage::syncing);
  client.tickLibrarySync("fixture-jwt","fixture-device",230);
  assert(client.librarySync().stage==LibrarySyncStage::refreshing);
  client.tickLibrarySync("fixture-jwt","fixture-device",231);
  assert(client.librarySync().stage==LibrarySyncStage::partial&&!client.librarySync().active);
  assert(!std::strcmp(client.librarySync().message,"Store sync not confirmed \xC2\xB7 Library refreshed"));
  // HTTP 429 rate-limit stops further POSTs, sets cooldown, refreshes library.
  sm.userAccount=R"({"data":{"userAccount":{"storesData":[
   {"store":"STEAM","accountLinkingData":{"expiresIn":"-1","accountSyncingData":{"syncState":"SYNC_SUCCESS","syncDate":"2026-12-20T10:00:01.000Z"}}},
   {"store":"UBISOFT","accountLinkingData":{"expiresIn":"3600","accountSyncingData":{"syncState":"SYNC_SUCCESS","syncDate":"2026-12-20T10:00:01.000Z"}}}
  ]}}})";
  sm.alsUrls.clear();sm.alsStatuses.clear();
  sm.alsStatuses["https://als.geforcenow.com/v1/sync/STEAM"]=429;
  const unsigned before429=sm.libraryQueries;
  sync(300);
  assert(sm.alsUrls.size()==1&&sm.libraryQueries==before429+1);
  assert(client.librarySync().stage==LibrarySyncStage::failed&&!client.librarySync().active);
  assert(!std::strcmp(client.librarySync().message,"Store sync rate-limited \xC2\xB7 Library refreshed"));
  sync(310);
  assert(client.librarySync().stage==LibrarySyncStage::cooldown);
  // No syncable stores & discovery error both refresh library.
  sm.userAccount=R"({"data":{"userAccount":{"storesData":[{"store":"EPIC","accountLinkingData":{"expiresIn":"-1"}}]}}})";
  const unsigned beforeEmpty=sm.libraryQueries;
  sync(400);
  assert(sm.libraryQueries==beforeEmpty+1&&client.librarySync().stage==LibrarySyncStage::done);
  sm.userAccountStatus=500;
  sync(500);
  assert(sm.libraryQueries==beforeEmpty+2&&client.librarySync().stage==LibrarySyncStage::failed);
  // reset() clears sync state and cooldown.
  sm.userAccountStatus=200;
  sm.userAccount=R"({"data":{"userAccount":{"storesData":[{"store":"STEAM","accountLinkingData":{"expiresIn":"-1","accountSyncingData":{"syncState":"SYNC_SUCCESS","syncDate":"2026-12-20T10:00:01.000Z"}}}]}}})";
  sm.alsStatuses.clear();sm.alsUrls.clear();
  sync(600);
  assert(client.librarySync().active);
  client.reset();
  assert(!client.librarySync().active&&client.librarySync().stage==LibrarySyncStage::idle);
  sync(601);
  assert(client.librarySync().active&&sm.alsUrls.size()==2);

  const auto tick=[&](std::uint64_t now){client.tickLibrarySync("fixture-jwt","fixture-device",now);};
  const auto fresh=[&](const char* stores){client.reset();sm.alsUrls.clear();sm.alsStatuses.clear();sm.userAccount=std::string(R"({"data":{"userAccount":{"storesData":[)")+stores+"]}}}";};
  const auto linked=[](const char* store,const char* state,const char* date){return std::string(R"({"store":")")+store+R"(","accountLinkingData":{"expiresIn":"-1","accountSyncingData":{"syncState":")"+state+R"(","syncDate":")"+date+R"("}}})";};
  const std::string steam=linked("STEAM","SYNC_SUCCESS","2026-12-20T10:00:00Z"),xbox=linked("XBOX","SYNC_SUCCESS","2026-12-20T10:00:00Z");
  // Requests that take 36 s leave the whole polling window.
  fresh((steam+","+xbox).c_str());
  client.syncLibrary("fixture-jwt","fixture-device",700);
  tick(700);assert(sm.alsUrls.size()==1);
  tick(718);assert(sm.alsUrls.size()==2);
  const unsigned polled=sm.accountQueries;
  tick(736);assert(client.librarySync().stage==LibrarySyncStage::syncing&&sm.accountQueries==polled);
  tick(738);assert(client.librarySync().stage==LibrarySyncStage::syncing&&sm.accountQueries==polled+1);
  tick(765);assert(client.librarySync().stage==LibrarySyncStage::syncing);
  tick(766);assert(client.librarySync().stage==LibrarySyncStage::refreshing);
  // The refresh fails: the result says so, and stays 6 s from the first tick after that slow request.
  sm.libraryStatus=503;tick(767);
  assert(client.librarySync().stage==LibrarySyncStage::failed&&!client.librarySync().active&&client.librarySync().total==2);
  assert(!std::strcmp(client.librarySync().message,"Store sync not confirmed \xC2\xB7 Library refresh failed"));
  tick(787);tick(792);assert(client.librarySync().stage==LibrarySyncStage::failed);
  tick(793);assert(client.librarySync().stage==LibrarySyncStage::idle);
  // The same when nothing can be synced, or during the cooldown.
  fresh(R"({"store":"EPIC"})");sync(800);
  assert(client.librarySync().stage==LibrarySyncStage::failed&&!std::strcmp(client.librarySync().message,"Library refresh failed"));
  sm.libraryStatus=200;
  // A launch between two store requests drops the remaining ones.
  fresh((steam+","+xbox).c_str());
  client.loadPage(CatalogSource::library,0,"fixture-jwt","fixture-device");
  client.syncLibrary("fixture-jwt","fixture-device",900);tick(900);
  assert(sm.alsUrls.size()==1&&client.librarySync().active);
  const unsigned sessionCalls=sm.sessionCalls;
  client.launchEntry(CatalogSource::library,0,"fixture-jwt","fixture-device",901,settingsFor(StreamProfile::compatibility),2);
  assert(sm.sessionCalls>sessionCalls&&!client.librarySync().active);
  tick(902);assert(sm.alsUrls.size()==1&&client.librarySync().stage==LibrarySyncStage::idle);
  // A state OpenNOW does not know, without a new date, is not a failure yet; an explicit one is.
  fresh(steam.c_str());sync(1000);
  sm.userAccount=std::string(R"({"data":{"userAccount":{"storesData":[)")+linked("STEAM","SYNC_IN_PROGRESS","2026-12-20T10:00:00Z")+"]}}}";
  tick(1002);assert(client.librarySync().stage==LibrarySyncStage::syncing&&!client.librarySync().failed);
  sm.userAccount=std::string(R"({"data":{"userAccount":{"storesData":[)")+linked("STEAM","SYNC_FAILED","2026-12-20T10:00:00Z")+"]}}}";
  tick(1004);assert(client.librarySync().stage==LibrarySyncStage::refreshing&&client.librarySync().failed==1);
  // The entry is the link: missing link data or expiry does not exclude a store, an expired link does, except on Steam.
  fresh(R"({"store":"STEAM","accountLinkingData":{"expiresIn":"-120"}},{"store":"XBOX","accountLinkingData":null},{"store":"GOG","accountLinkingData":{"expiresIn":null}},{"store":"UPLAY","accountLinkingData":{"expiresIn":"-2"}})");
  sync(1100);
  assert(sm.alsUrls.size()==3&&sm.alsUrls[0].ends_with("/STEAM")&&sm.alsUrls[1].ends_with("/XBOX")&&sm.alsUrls[2].ends_with("/GOG"));
  // Lost answers: polling still finds a sync that ran, and the cooldown stops a second request.
  fresh(steam.c_str());sm.alsError="Timeout was reached";sync(1200);
  assert(client.librarySync().active&&!client.librarySync().failed);
  sm.userAccount=std::string(R"({"data":{"userAccount":{"storesData":[)")+linked("STEAM","SYNC_SUCCESS","2026-12-20T10:00:05Z")+"]}}}";
  tick(1202);tick(1203);
  assert(client.librarySync().stage==LibrarySyncStage::done);
  sync(1210);assert(sm.alsUrls.size()==1&&client.librarySync().stage==LibrarySyncStage::cooldown);
  // An accepted sync that no poll could observe is not called running, done or failed.
  fresh(steam.c_str());sm.alsError=nullptr;sync(1300);
  sm.userAccountStatus=500;tick(1302);tick(1330);tick(1331);sm.userAccountStatus=200;
  assert(client.librarySync().stage==LibrarySyncStage::partial&&!std::strcmp(client.librarySync().message,"Store sync not confirmed \xC2\xB7 Library refreshed"));
  // A refusal is an answer: failed at once, and another press may try again.
  fresh(steam.c_str());sm.alsStatuses["https://als.geforcenow.com/v1/sync/STEAM"]=503;sync(1400);
  assert(client.librarySync().stage==LibrarySyncStage::failed&&!std::strcmp(client.librarySync().message,"Store sync unavailable \xC2\xB7 Library refreshed"));
  sm.alsStatuses.clear();sync(1401);assert(sm.alsUrls.size()==2&&client.librarySync().active);
 }
 puts("Catalog and cloud lifecycle regressions passed");
}
