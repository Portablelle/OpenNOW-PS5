// SPDX-License-Identifier: GPL-3.0-or-later
#include "ad_player.hpp"
#include "mp4.hpp"
#include "media.hpp"
#include "../app_storage.h"
#include "../demo_renderer.hpp"
#include "../stream/video_geometry.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <curl/curl.h>
#include <mbedtls/aes.h>
#ifdef OPENNOW_PS5
#include "../platform/console_curl.h"
#endif
extern "C" {
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
// FFmpeg 7.0 FFCodec starts with its public AVCodec, pinned by PacBrew (as in Media).
extern const AVCodec ff_h264_decoder;
extern const AVCodec ff_hevc_decoder;
extern const AVCodec ff_vp8_decoder;
extern const AVCodec ff_vp9_decoder;
extern const AVCodec ff_aac_decoder;
extern const AVCodec ff_opus_decoder;
extern const AVCodec ff_vorbis_decoder;
int scePthreadCreate(void**,const void*,void*(*)(void*),void*,const char*);
int scePthreadAttrInit(void**);
int scePthreadAttrSetstacksize(void**,std::size_t);
int scePthreadAttrDestroy(void**);
int scePthreadJoin(void*,void**);
int sceKernelUsleep(unsigned);
unsigned long long sceKernelGetProcessTime();
}
extern "C" void opennow_media_note(const char*);

namespace opennow::ad {
namespace {
constexpr std::size_t maxFile=32u*1024*1024;
constexpr unsigned outputRate=48000,block=256;
constexpr std::size_t maxPlaylist=1u*1024*1024;
struct Download {
    std::vector<std::uint8_t>* out=nullptr;
    std::size_t limit=0,received=0;
    const std::atomic_bool* running=nullptr;
};
std::size_t write(char* bytes,std::size_t size,std::size_t count,void* context) noexcept {
    auto& d=*static_cast<Download*>(context);
    const std::size_t n=size*count;
    if(!d.running->load()||(size&&count>maxFile/size)||n>d.limit-d.received)return 0;
    if(d.out->capacity()<d.out->size()+n)d.out->reserve(std::max(d.out->size()+n,std::min(d.out->size()*2+(1u<<20),d.out->size()+d.limit)));
    d.out->insert(d.out->end(),reinterpret_cast<const std::uint8_t*>(bytes),reinterpret_cast<const std::uint8_t*>(bytes)+n);d.received+=n;
    return n;
}
int progress(void* context,curl_off_t,curl_off_t,curl_off_t,curl_off_t) noexcept {
    return static_cast<Download*>(context)->running->load()?0:1;
}
std::uint64_t nowUs() noexcept {return sceKernelGetProcessTime();}
// HLS AES-128: CBC with PKCS#7 padding over the whole part, decrypted in place.
bool decryptPart(std::vector<std::uint8_t>& data,std::size_t from,const std::uint8_t (&key)[16],const std::uint8_t (&iv)[16]) noexcept {
    const std::size_t length=data.size()-from;
    if(!length||length%16)return false;
    mbedtls_aes_context aes;mbedtls_aes_init(&aes);
    std::uint8_t chain[16];std::memcpy(chain,iv,16);
    const bool ok=!mbedtls_aes_setkey_dec(&aes,key,128)&&
        !mbedtls_aes_crypt_cbc(&aes,MBEDTLS_AES_DECRYPT,length,chain,data.data()+from,data.data()+from);
    mbedtls_aes_free(&aes);
    if(!ok)return false;
    const unsigned pad=data.back();
    if(!pad||pad>16||pad>length)return false;
    for(std::size_t i=data.size()-pad;i<data.size();++i)if(data[i]!=pad)return false;
    data.resize(data.size()-pad);
    return true;
}
void waitBriefly(pthread_cond_t& cond,pthread_mutex_t& lock) noexcept {
    timespec until{};
    if(clock_gettime(CLOCK_REALTIME,&until)){pthread_mutex_unlock(&lock);sceKernelUsleep(5000);pthread_mutex_lock(&lock);return;}
    until.tv_nsec+=5000000;
    if(until.tv_nsec>=1000000000){++until.tv_sec;until.tv_nsec-=1000000000;}
    pthread_cond_timedwait(&cond,&lock,&until);
}
std::int16_t pcm(float v) noexcept {
    v=std::clamp(v,-1.0f,1.0f);
    return static_cast<std::int16_t>(v*32767.0f);
}
}

bool Player::start(const QueueAd& ad) noexcept {
    stop();
    if(!*ad.id)return false;
    std::snprintf(adId_,sizeof(adId_),"%s",ad.id);
    ad_=ad;
    pthread_mutex_lock(&lock_);
    eventCount_=0;startSent_=endSent_=false;current_=-1;queueCount_=0;
    trackStart_.clear();trackComplete_.clear();
    for(auto& busy:slotBusy_)busy=false;
    ringRead_=ringWrite_=0;audioDecoded_=true;
    pthread_mutex_unlock(&lock_);
    playing_=false;audioDone_=true;done_=false;loading_=true;hasAudio_=false;
    durationUs_=static_cast<std::int64_t>(ad.lengthMs)*1000;startedAt_=audioDoneAt_=playedFrames_=0;
    running_=true;
    void* attributes=nullptr;
    int result=scePthreadAttrInit(&attributes);
    if(result==0){
        result=scePthreadAttrSetstacksize(&attributes,1024*1024);
        if(result==0)result=scePthreadCreate(&thread_,&attributes,run,this,"opennow-ad");
        scePthreadAttrDestroy(&attributes);
    }
    if(result){
        thread_=nullptr;running_=false;loading_=false;done_=true;
        // The ad cannot be played: say so instead of leaving NVIDIA waiting for it.
        event(AdAction::cancel,0,"error");
        return false;
    }
    return true;
}
void Player::stop() noexcept {
    running_=false;
    pthread_mutex_lock(&lock_);pthread_cond_broadcast(&wake_);pthread_mutex_unlock(&lock_);
    if(thread_){scePthreadJoin(thread_,nullptr);thread_=nullptr;}
    pthread_mutex_lock(&lock_);
    for(auto*& pixels:pixels_){std::free(pixels);pixels=nullptr;}
    for(auto& busy:slotBusy_)busy=false;
    current_=-1;queueCount_=0;++serial_;
    pthread_mutex_unlock(&lock_);
    if(scaler_){sws_freeContext(scaler_);scaler_=nullptr;}
    playing_=false;loading_=false;adId_[0]=0;
}
namespace {
std::size_t discard(char*,std::size_t size,std::size_t count,void*) noexcept {return size*count;}
}
void Player::fireTrackers(AdAction action) noexcept {
    std::vector<std::string> urls;
    pthread_mutex_lock(&lock_);
    if(action==AdAction::start)urls.swap(trackStart_);
    else if(action==AdAction::finish)urls.swap(trackComplete_);
    pthread_mutex_unlock(&lock_);
    if(urls.empty())return;
    CURLM* multi=curl_multi_init();
    if(!multi)return;
    std::vector<CURL*> handles;
    const auto random=static_cast<unsigned>(nowUs()*2654435761u);
    for(std::size_t i=0;i<urls.size();++i) {
        const std::string target=vastTrackerUrl(urls[i],random+static_cast<unsigned>(i),static_cast<long long>(std::time(nullptr)));
        CURL* easy=curl_easy_init();
        if(!easy)continue;
        curl_easy_setopt(easy,CURLOPT_URL,target.c_str()); // copied by curl
        curl_easy_setopt(easy,CURLOPT_PROTOCOLS_STR,"https");
        curl_easy_setopt(easy,CURLOPT_REDIR_PROTOCOLS_STR,"https");
        curl_easy_setopt(easy,CURLOPT_FOLLOWLOCATION,1L);
        curl_easy_setopt(easy,CURLOPT_MAXREDIRS,5L);
        curl_easy_setopt(easy,CURLOPT_PROXY,"");
        curl_easy_setopt(easy,CURLOPT_USERAGENT,"Mozilla/5.0 (PlayStation; PlayStation 5) OpenNOW-PS5");
        curl_easy_setopt(easy,CURLOPT_CONNECTTIMEOUT,3L);
        curl_easy_setopt(easy,CURLOPT_TIMEOUT,4L);
        curl_easy_setopt(easy,CURLOPT_NOSIGNAL,1L);
        curl_easy_setopt(easy,CURLOPT_WRITEFUNCTION,&discard);
        curl_easy_setopt(easy,CURLOPT_SSL_VERIFYPEER,1L);
        curl_easy_setopt(easy,CURLOPT_SSL_VERIFYHOST,2L);
#ifdef OPENNOW_PS5
        console_curl_setup(easy);
        curl_easy_setopt(easy,CURLOPT_CAINFO,OPENNOW_CACERT_PATH);
#endif
        if(curl_multi_add_handle(multi,easy)!=CURLM_OK){curl_easy_cleanup(easy);continue;}
        handles.push_back(easy);
    }
    const std::uint64_t until=nowUs()+5000000;
    int active=1;
    while(active&&nowUs()<until) {
        if(curl_multi_perform(multi,&active)!=CURLM_OK)break;
        if(active)curl_multi_wait(multi,nullptr,0,100,nullptr);
    }
    unsigned sent=0;
    CURLMsg* message;int queued;
    while((message=curl_multi_info_read(multi,&queued)))if(message->msg==CURLMSG_DONE&&message->data.result==CURLE_OK)++sent;
    for(CURL* easy:handles){curl_multi_remove_handle(multi,easy);curl_easy_cleanup(easy);}
    curl_multi_cleanup(multi);
    char note[80];std::snprintf(note,sizeof(note),"AD VAST %s trackers: %u/%zu sent",action==AdAction::start?"start":"complete",sent,urls.size());
    opennow_media_note(note);
}
bool Player::takeEvent(PlayerEvent& out) noexcept {
    pthread_mutex_lock(&lock_);
    const bool any=eventCount_>0;
    if(any){out=events_[0];std::memmove(events_,events_+1,sizeof(PlayerEvent)*(--eventCount_));}
    pthread_mutex_unlock(&lock_);
    return any;
}
void Player::event(AdAction action,unsigned watchedMs,const char* reason) noexcept {
    pthread_mutex_lock(&lock_);
    const bool terminal=action==AdAction::finish||action==AdAction::cancel;
    if((action==AdAction::start&&startSent_)||(terminal&&endSent_)||eventCount_>=4){pthread_mutex_unlock(&lock_);return;}
    if(action==AdAction::start)startSent_=true;
    if(terminal)endSent_=true;
    auto& e=events_[eventCount_++];
    e.action=action;std::memcpy(e.adId,adId_,sizeof(e.adId));e.watchedMs=watchedMs;e.reason=reason?reason:"";
    pthread_mutex_unlock(&lock_);
}
void Player::fail(const char* note) noexcept {
    opennow_media_note(note);
    loading_=false;
    if(running_)event(AdAction::cancel,static_cast<unsigned>(std::max<std::int64_t>(0,clockUs())/1000),"error");
    done_=true;
}
std::int64_t Player::clockUs() const noexcept {
    if(!playing_)return 0;
    const auto played=static_cast<std::int64_t>(playedFrames_.load()*1000000/outputRate);
    if(!audioDone_)return played;
    return played+static_cast<std::int64_t>(nowUs()-audioDoneAt_.load());
}
void Player::begin() noexcept {
    if(playing_)return;
    const auto now=nowUs();
    startedAt_=now;
    if(!hasAudio_){audioDone_=true;audioDoneAt_=now;}
    playing_=true;loading_=false;
    pthread_mutex_lock(&lock_);pthread_cond_broadcast(&wake_);pthread_mutex_unlock(&lock_);
    event(AdAction::start,0);
}
// Under lock_: shows every queued picture that is due, the latest last.
void Player::advance() noexcept {
    const auto clock=clockUs();
    bool moved=false;
    while(queueCount_&&playing_&&queue_[0].ptsUs<=clock) {
        if(current_>=0)slotBusy_[current_]=false;
        current_=static_cast<int>(queue_[0].slot);
        --queueCount_;std::memmove(queue_,queue_+1,sizeof(Pending)*queueCount_);
        moved=true;
    }
    if(moved){++serial_;pthread_cond_broadcast(&wake_);}
}
Player::Status Player::status() noexcept {
    Status s;
    pthread_mutex_lock(&lock_);
    advance();
    s.shown=current_>=0&&pixels_[current_];s.serial=serial_;
    pthread_mutex_unlock(&lock_);
    s.loading=loading_.load();
    s.positionMs=static_cast<unsigned>(std::clamp<std::int64_t>(clockUs(),0,durationUs_.load())/1000);
    s.durationMs=static_cast<unsigned>(durationUs_.load()/1000);
    return s;
}
bool Player::draw(ps5::demo::Canvas& c,int x,int y,float radius) noexcept {
    pthread_mutex_lock(&lock_);
    const bool shown=current_>=0&&pixels_[current_];
    if(shown)c.imageRounded(x,y,frameWidth,frameHeight,pixels_[current_],radius);
    pthread_mutex_unlock(&lock_);
    return shown;
}
void* Player::run(void* context) {
    static_cast<Player*>(context)->play();
    return nullptr;
}
bool Player::fetch(const char* url,std::vector<std::uint8_t>& out,const HlsRange* range,std::size_t limit,std::string* effective) noexcept {
    CURL* easy=curl_easy_init();
    if(!easy)return false;
    const std::size_t before=out.size();
    Download d;d.out=&out;d.limit=limit;d.running=&running_;
    char span[48]{};
    if(range&&range->set&&range->length) {
        std::snprintf(span,sizeof(span),"%llu-%llu",static_cast<unsigned long long>(range->offset),static_cast<unsigned long long>(range->offset+range->length-1));
        curl_easy_setopt(easy,CURLOPT_RANGE,span);
    }
    curl_easy_setopt(easy,CURLOPT_URL,url);
    curl_easy_setopt(easy,CURLOPT_PROTOCOLS_STR,"https");
    curl_easy_setopt(easy,CURLOPT_REDIR_PROTOCOLS_STR,"https");
    curl_easy_setopt(easy,CURLOPT_FOLLOWLOCATION,1L);
    curl_easy_setopt(easy,CURLOPT_MAXREDIRS,5L);
    curl_easy_setopt(easy,CURLOPT_PROXY,"");
    curl_easy_setopt(easy,CURLOPT_USERAGENT,"Mozilla/5.0 (PlayStation; PlayStation 5) OpenNOW-PS5");
    curl_easy_setopt(easy,CURLOPT_ACCEPT_ENCODING,"");
    curl_easy_setopt(easy,CURLOPT_CONNECTTIMEOUT,10L);
    curl_easy_setopt(easy,CURLOPT_TIMEOUT,90L);
    curl_easy_setopt(easy,CURLOPT_NOSIGNAL,1L);
    curl_easy_setopt(easy,CURLOPT_WRITEFUNCTION,&write);
    curl_easy_setopt(easy,CURLOPT_WRITEDATA,&d);
    curl_easy_setopt(easy,CURLOPT_NOPROGRESS,0L);
    curl_easy_setopt(easy,CURLOPT_XFERINFOFUNCTION,&progress);
    curl_easy_setopt(easy,CURLOPT_XFERINFODATA,&d);
    curl_easy_setopt(easy,CURLOPT_SSL_VERIFYPEER,1L);
    curl_easy_setopt(easy,CURLOPT_SSL_VERIFYHOST,2L);
#ifdef OPENNOW_PS5
    console_curl_setup(easy);
    curl_easy_setopt(easy,CURLOPT_CAINFO,OPENNOW_CACERT_PATH);
#endif
    const CURLcode result=curl_easy_perform(easy);
    long status=0;curl_easy_getinfo(easy,CURLINFO_RESPONSE_CODE,&status);
    // After redirects, relative references resolve against where the file really came from.
    if(effective) {
        const char* final=nullptr;
        *effective=curl_easy_getinfo(easy,CURLINFO_EFFECTIVE_URL,&final)==CURLE_OK&&final&&!std::strncmp(final,"https://",8)?final:url;
    }
    curl_easy_cleanup(easy);
    const std::size_t size=out.size()-before;
    if(result!=CURLE_OK||(status!=200&&status!=206)||!size) {
        if(running_) {
            char note[96];std::snprintf(note,sizeof(note),"AD download failed: curl=%d HTTP %ld bytes=%zu",static_cast<int>(result),status,size);
            opennow_media_note(note);
        }
        out.resize(before);
        return false;
    }
    // A server that ignores the range sends the whole file: keep the part asked for.
    if(*span&&status==200) {
        if(range->offset>=size||range->length>size-range->offset){out.resize(before);return false;}
        std::memmove(out.data()+before,out.data()+before+range->offset,range->length);
        out.resize(before+range->length);
    }
    return true;
}
const char* Player::load(const char* url,std::vector<std::uint8_t>& file,Mp4& mp4,unsigned depth) noexcept {
    std::vector<std::uint8_t> raw;std::string from;
    if(!fetch(url,raw,nullptr,maxFile,&from))return running_?"download failed":"stopped";
    const Container kind=sniff(raw.data(),raw.size());
    char note[96];std::snprintf(note,sizeof(note),"AD file: %s %zuKB",containerName(kind),raw.size()/1024);opennow_media_note(note);
    switch(kind) {
    case Container::mp4:file.swap(raw);return parseMp4(file.data(),file.size(),mp4);
    case Container::ts:return demuxTs(raw.data(),raw.size(),file,mp4);
    case Container::hls:return loadHls(std::string(raw.begin(),raw.end()),from.c_str(),file,mp4);
    case Container::webm:file.swap(raw);return demuxWebm(file.data(),file.size(),mp4);
    case Container::vast:return loadVast(std::string(raw.begin(),raw.end()),from.c_str(),file,mp4,depth);
    default:return "not a video file";
    }
}
// A VAST document: its trackers are kept, a wrapper is followed (five deep at most), then the
// first of the ad's video files that loads.
const char* Player::loadVast(const std::string& xml,const char* url,std::vector<std::uint8_t>& file,Mp4& mp4,unsigned depth) noexcept {
    VastAd ad;
    if(const char* error=parseVast(xml,url,ad))return error;
    pthread_mutex_lock(&lock_);
    for(auto& t:ad.start)if(trackStart_.size()<32)trackStart_.push_back(t);
    for(auto& t:ad.complete)if(trackComplete_.size()<32)trackComplete_.push_back(t);
    pthread_mutex_unlock(&lock_);
    if(!ad.wrapper.empty()) {
        if(depth>=5)return "VAST wrappers nest too deep";
        std::vector<std::uint8_t> body;std::string from;
        if(!fetch(ad.wrapper.c_str(),body,nullptr,maxPlaylist,&from))return running_?"VAST wrapper download failed":"stopped";
        if(sniff(body.data(),body.size())!=Container::vast)return "VAST wrapper did not return a VAST document";
        return loadVast(std::string(body.begin(),body.end()),from.c_str(),file,mp4,depth+1);
    }
    const char* last="VAST ad has no file";
    for(std::size_t i=0;i<ad.media.size()&&running_;++i) {
        file.clear();mp4=Mp4{};
        last=depth<5?load(ad.media[i].c_str(),file,mp4,depth+1):"VAST nests too deep";
        if(!last)return nullptr;
        char note[160];std::snprintf(note,sizeof(note),"AD VAST file %zu skipped: %s",i+1,last);opennow_media_note(note);
    }
    return last;
}
// The init segment and every media segment of one playlist, then their samples.
const char* Player::segments(const HlsPlaylist& list,std::vector<std::uint8_t>& file,Mp4& mp4,std::size_t limit) noexcept {
    std::vector<std::uint8_t> joined;
    // AES-128 keys, fetched once each (a playlist names at most 16).
    std::uint8_t keys[16][16]{};bool loaded[16]{};
    const auto part=[&](const HlsPart& p,const char* what)->const char* {
        if(joined.size()>=limit)return "HLS ad is too large";
        const std::size_t from=joined.size();
        if(!fetch(p.url.c_str(),joined,&p.range,limit-joined.size()))return running_?what:"stopped";
        if(p.key<0)return nullptr;
        const auto k=static_cast<std::size_t>(p.key);
        if(k>=list.keys.size()||k>=16)return "HLS key missing";
        if(!loaded[k]) {
            std::vector<std::uint8_t> body;
            if(!fetch(list.keys[k].c_str(),body,nullptr,64)||body.size()!=16)return running_?"HLS key download failed":"stopped";
            std::memcpy(keys[k],body.data(),16);loaded[k]=true;
        }
        if(!decryptPart(joined,from,keys[k],p.iv))return "HLS segment could not be decrypted";
        return nullptr;
    };
    if(list.hasInit)if(const char* error=part(list.init,"HLS init segment download failed"))return error;
    for(const auto& p:list.segments)if(const char* error=part(p,"HLS segment download failed"))return error;
    switch(sniff(joined.data(),joined.size())) {
    case Container::mp4:file.swap(joined);return parseMp4(file.data(),file.size(),mp4);
    case Container::ts:return demuxTs(joined.data(),joined.size(),file,mp4);
    default:return "HLS segments are neither MPEG-TS nor MP4";
    }
}
const char* Player::loadHls(const std::string& text,const char* url,std::vector<std::uint8_t>& file,Mp4& mp4) noexcept {
    HlsPlaylist list;std::string mediaUrl=url,audioUrl;
    if(const char* error=parseHls(text,mediaUrl,list))return error;
    if(list.master) {
        audioUrl=list.audio;
        std::vector<std::uint8_t> body;
        if(!fetch(list.variant.c_str(),body,nullptr,maxPlaylist,&mediaUrl))return running_?"HLS variant download failed":"stopped";
        if(const char* error=parseHls(std::string(body.begin(),body.end()),mediaUrl,list))return error;
        if(list.master)return "HLS variant is another master playlist";
    }
    if(const char* error=segments(list,file,mp4,maxFile))return error;
    // Sound in its own rendition: its samples are appended after the picture's.
    if(!mp4.audio.present&&!audioUrl.empty()&&file.size()<maxFile) {
        std::vector<std::uint8_t> body,sound;Mp4 audio;HlsPlaylist audioList;
        std::string audioFrom;
        const bool fetched=fetch(audioUrl.c_str(),body,nullptr,maxPlaylist,&audioFrom);
        if(fetched)audioUrl=audioFrom;
        const char* error=!fetched?"download failed":parseHls(std::string(body.begin(),body.end()),audioUrl,audioList);
        if(!error&&audioList.master)error="nested master playlist";
        if(!error)error=segments(audioList,sound,audio,maxFile-file.size());
        if(!error&&!audio.audio.present)error="no sound track";
        if(error) {
            // The ad's own sound failed: this file would play silent. Another file may not.
            char note[128];std::snprintf(note,sizeof(note),"AD HLS sound not loaded: %s",error);
            if(running_)opennow_media_note(note);
            return "HLS sound rendition could not be loaded";
        }
        const std::size_t shift=file.size();
        file.insert(file.end(),sound.begin(),sound.end());
        for(auto& sample:audio.audio.samples)sample.offset+=shift;
        mp4.audio=audio.audio;
    }
    return nullptr;
}
// Waits for room for one more picture (video) or frames of sound. Drops pictures already late,
// and starts playback if it has not started (the buffers are as full as they will get).
bool Player::waitRoom(bool video,unsigned frames) noexcept {
    pthread_mutex_lock(&lock_);
    while(running_) {
        if(video) {
            advance();
            unsigned free=0;for(unsigned i=0;i<slots;++i)if(!slotBusy_[i]&&static_cast<int>(i)!=current_)++free;
            if(queueCount_<queued&&free)break;
        } else if(ringFrames-ringFill()>=frames)break;
        if(!playing_){pthread_mutex_unlock(&lock_);begin();pthread_mutex_lock(&lock_);continue;}
        waitBriefly(wake_,lock_);
    }
    pthread_mutex_unlock(&lock_);
    return running_;
}
bool Player::publishVideo(AVFrame* frame,std::int64_t ptsUs) noexcept {
    if(frame->width<=0||frame->height<=0||frame->width>4096||frame->height>4096)return true;
    if(!waitRoom(true,0))return false;
    pthread_mutex_lock(&lock_);
    unsigned slot=slots;
    for(unsigned i=0;i<slots;++i)if(!slotBusy_[i]&&static_cast<int>(i)!=current_){slot=i;break;}
    if(slot<slots)slotBusy_[slot]=true;
    std::uint32_t* pixels=slot<slots?pixels_[slot]:nullptr;
    pthread_mutex_unlock(&lock_);
    if(!pixels)return false;
    // Only this thread writes a busy slot that is not queued yet: no lock while scaling.
    const auto rect=video::fitVideoRect(frame->width,frame->height,frameWidth,frameHeight);
    scaler_=sws_getCachedContext(scaler_,frame->width,frame->height,static_cast<AVPixelFormat>(frame->format),
                                 rect.width,rect.height,AV_PIX_FMT_RGBA,SWS_BILINEAR,nullptr,nullptr,nullptr);
    if(!scaler_||!rect.width||!rect.height){pthread_mutex_lock(&lock_);slotBusy_[slot]=false;pthread_mutex_unlock(&lock_);return true;}
    int matrix=SWS_CS_ITU709;
    if(frame->colorspace==AVCOL_SPC_BT470BG||frame->colorspace==AVCOL_SPC_SMPTE170M||(frame->colorspace==AVCOL_SPC_UNSPECIFIED&&frame->height<720))matrix=SWS_CS_ITU601;
    const auto* coefficients=sws_getCoefficients(matrix);
    sws_setColorspaceDetails(scaler_,coefficients,frame->color_range==AVCOL_RANGE_JPEG,coefficients,1,0,1<<16,1<<16);
    std::fill_n(pixels,std::size_t(frameWidth)*frameHeight,video::packedVideoBlack(false));
    std::uint8_t* dst[]={reinterpret_cast<std::uint8_t*>(pixels+std::size_t(rect.y)*frameWidth+rect.x)};
    const int stride[]={static_cast<int>(frameWidth*4)};
    sws_scale(scaler_,frame->data,frame->linesize,0,frame->height,dst,stride);
    pthread_mutex_lock(&lock_);
    if(!running_||queueCount_>=queued)slotBusy_[slot]=false;
    else {
        // Keep the queue in presentation order (B-frames arrive in display order from the decoder).
        unsigned at=queueCount_;
        while(at>0&&queue_[at-1].ptsUs>ptsUs){queue_[at]=queue_[at-1];--at;}
        queue_[at]={slot,ptsUs};++queueCount_;++picturesQueued_;
    }
    pthread_mutex_unlock(&lock_);
    return running_;
}
bool Player::decodeVideo(const Mp4& mp4,const unsigned char* file,AVCodecContext* codec,AVFrame* frame,std::size_t& next) noexcept {
    const auto& track=mp4.video;
    AVPacket* packet=nullptr;
    int sent;
    if(next<track.samples.size()) {
        packet=av_packet_alloc();
        const auto& sample=track.samples[next++];
        if(!packet||av_new_packet(packet,static_cast<int>(sample.size))<0){av_packet_free(&packet);return false;}
        std::memcpy(packet->data,file+sample.offset,sample.size);
        packet->pts=sample.pts;packet->dts=sample.dts;
        if(sample.key)packet->flags|=AV_PKT_FLAG_KEY;
        sent=avcodec_send_packet(codec,packet);
        av_packet_free(&packet);
        if(sent<0&&sent!=AVERROR(EAGAIN))return true; // a damaged sample: skip it
    } else {
        if(next==track.samples.size()){avcodec_send_packet(codec,nullptr);++next;}
    }
    for(;;) {
        const int got=avcodec_receive_frame(codec,frame);
        if(got==AVERROR_EOF)return false;
        if(got<0)return next<=track.samples.size();
        const std::int64_t pts=frame->best_effort_timestamp!=AV_NOPTS_VALUE?frame->best_effort_timestamp:frame->pts;
        const bool keep=publishVideo(frame,track.microseconds(pts==AV_NOPTS_VALUE?track.firstPts:pts));
        av_frame_unref(frame);
        if(!keep)return false;
    }
}
bool Player::resample(AVFrame* frame) noexcept {
    const int channels=frame->ch_layout.nb_channels;
    const unsigned frames=static_cast<unsigned>(frame->nb_samples);
    if(channels<=0||!frames||frame->sample_rate<8000||frame->sample_rate>192000)return true;
    resampleStep_=static_cast<double>(frame->sample_rate)/outputRate;
    if(scratchFrames_<frames+1) {
        auto* grown=static_cast<float*>(std::realloc(scratch_,sizeof(float)*2*(frames+1)));
        if(!grown)return false;
        scratch_=grown;scratchFrames_=frames+1;
    }
    // Input with the previous frame's last sample first, for interpolation across frames.
    float* in=scratch_;in[0]=lastLeft_;in[1]=lastRight_;
    const auto format=static_cast<AVSampleFormat>(frame->format);
    for(unsigned i=0;i<frames;++i) {
        float l=0,r=0;
        const int right=channels>1?1:0;
        switch(format) {
        case AV_SAMPLE_FMT_FLTP:l=reinterpret_cast<const float*>(frame->extended_data[0])[i];r=reinterpret_cast<const float*>(frame->extended_data[right])[i];break;
        case AV_SAMPLE_FMT_FLT:l=reinterpret_cast<const float*>(frame->extended_data[0])[i*channels];r=reinterpret_cast<const float*>(frame->extended_data[0])[i*channels+right];break;
        case AV_SAMPLE_FMT_S16P:l=reinterpret_cast<const std::int16_t*>(frame->extended_data[0])[i]/32768.0f;r=reinterpret_cast<const std::int16_t*>(frame->extended_data[right])[i]/32768.0f;break;
        case AV_SAMPLE_FMT_S16:l=reinterpret_cast<const std::int16_t*>(frame->extended_data[0])[i*channels]/32768.0f;r=reinterpret_cast<const std::int16_t*>(frame->extended_data[0])[i*channels+right]/32768.0f;break;
        case AV_SAMPLE_FMT_S32P:l=reinterpret_cast<const std::int32_t*>(frame->extended_data[0])[i]/2147483648.0f;r=reinterpret_cast<const std::int32_t*>(frame->extended_data[right])[i]/2147483648.0f;break;
        default:return true;
        }
        in[2*(i+1)]=l;in[2*(i+1)+1]=r;
    }
    lastLeft_=in[2*frames];lastRight_=in[2*frames+1];
    // Linear interpolation to 48 kHz, written to the ring in pieces as room appears.
    std::int16_t out[2*block];unsigned count=0;
    const auto flush=[&]() noexcept {
        if(!count)return true;
        if(!waitRoom(false,count))return false;
        pthread_mutex_lock(&lock_);
        for(unsigned i=0;i<count;++i) {
            const unsigned at=(ringWrite_+i)%ringFrames;
            ring_[2*at]=out[2*i];ring_[2*at+1]=out[2*i+1];
        }
        ringWrite_+=count;soundFrames_+=count;
        pthread_mutex_unlock(&lock_);
        count=0;return true;
    };
    double pos=resamplePos_;
    while(pos<frames) {
        const unsigned i=static_cast<unsigned>(pos);const float f=static_cast<float>(pos-i);
        out[2*count]=pcm(in[2*i]*(1-f)+in[2*(i+1)]*f);
        out[2*count+1]=pcm(in[2*i+1]*(1-f)+in[2*(i+1)+1]*f);
        if(++count==block&&!flush())return false;
        pos+=resampleStep_;
    }
    resamplePos_=pos-frames;
    return flush();
}
bool Player::decodeAudio(const Mp4& mp4,const unsigned char* file,AVCodecContext* codec,AVFrame* frame,std::size_t& next) noexcept {
    const auto& track=mp4.audio;
    if(next<track.samples.size()) {
        AVPacket* packet=av_packet_alloc();
        const auto& sample=track.samples[next++];
        if(!packet||av_new_packet(packet,static_cast<int>(sample.size))<0){av_packet_free(&packet);return false;}
        std::memcpy(packet->data,file+sample.offset,sample.size);
        packet->pts=packet->dts=sample.dts;
        const int sent=avcodec_send_packet(codec,packet);
        av_packet_free(&packet);
        if(sent<0&&sent!=AVERROR(EAGAIN))return true;
    } else if(next==track.samples.size()){avcodec_send_packet(codec,nullptr);++next;}
    for(;;) {
        const int got=avcodec_receive_frame(codec,frame);
        if(got==AVERROR_EOF)return false;
        if(got<0)return next<=track.samples.size();
        const bool keep=resample(frame);
        av_frame_unref(frame);
        if(!keep)return false;
    }
}
void* Player::audio(void* context) {
    auto& self=*static_cast<Player*>(context);
    alignas(64) std::int16_t samples[block*2];
    pthread_mutex_lock(&self.lock_);
    while(self.running_&&!self.audioStop_&&!self.playing_)pthread_cond_wait(&self.wake_,&self.lock_);
    pthread_mutex_unlock(&self.lock_);
    while(self.running_&&!self.audioStop_) {
        pthread_mutex_lock(&self.lock_);
        const unsigned take=std::min(self.ringFill(),block);
        for(unsigned i=0;i<take;++i) {
            const unsigned at=(self.ringRead_+i)%ringFrames;
            samples[2*i]=self.ring_[2*at];samples[2*i+1]=self.ring_[2*at+1];
        }
        self.ringRead_+=take;
        const bool decoded=self.audioDecoded_;
        pthread_cond_broadcast(&self.wake_);
        pthread_mutex_unlock(&self.lock_);
        if(!take&&decoded){self.audioDoneAt_=nowUs();self.audioDone_=true;break;}
        std::fill(samples+2*take,samples+2*block,std::int16_t(0));
        if(self.output_.write(samples)<0){sceKernelUsleep(5000);continue;}
        // The clock counts sound really played: an underrun (silence) holds it, and the picture with it.
        self.playedFrames_+=take;
    }
    return nullptr;
}
void Player::play() noexcept {
    {
        char note[300];std::snprintf(note,sizeof(note),"AD offered: %s",ad_.offered);opennow_media_note(note);
    }
    if(!ad_.urlCount){fail("AD not played: no file the PS5 can decode (WebM only, or no HTTPS URL)");return;}
    // Each file in turn until one really plays. Once something was shown or heard, the ad's
    // outcome is final: it is never restarted from another file.
    char reason[128]="no file played";
    for(unsigned i=0;i<ad_.urlCount&&running_;++i) {
        std::vector<std::uint8_t> file;Mp4 mp4;
        // Only the trackers of the file that plays are ever sent.
        pthread_mutex_lock(&lock_);trackStart_.clear();trackComplete_.clear();pthread_mutex_unlock(&lock_);
        {char note[64];std::snprintf(note,sizeof(note),"AD try %u/%u",i+1,ad_.urlCount);opennow_media_note(note);}
        if(const char* error=load(ad_.urls[i],file,mp4)) {
            std::snprintf(reason,sizeof(reason),"%s",error);
            if(running_){char note[160];std::snprintf(note,sizeof(note),"AD file %u skipped: %s",i+1,error);opennow_media_note(note);}
            continue;
        }
        const Outcome outcome=playMedia(mp4,file.data(),file.size());
        if(outcome!=Outcome::retry)return;
        std::snprintf(reason,sizeof(reason),"file %u could not be decoded",i+1);
    }
    if(running_){char note[160];std::snprintf(note,sizeof(note),"AD not played: %s",reason);fail(note);}
}
Player::Outcome Player::playMedia(const Mp4& mp4,const unsigned char* file,std::size_t size) noexcept {
    Outcome outcome=Outcome::failed;
    AVCodecContext* video=nullptr;AVCodecContext* sound=nullptr;
    AVFrame* frame=av_frame_alloc();
    const auto open=[](const AVCodec* decoder,AVCodecID id,const std::vector<std::uint8_t>& config,int threads)->AVCodecContext* {
        if(LIBAVCODEC_VERSION_INT!=AV_VERSION_INT(61,3,100)||decoder->id!=id)return nullptr;
        AVCodecContext* codec=avcodec_alloc_context3(decoder);
        if(!codec)return nullptr;
        codec->extradata=static_cast<std::uint8_t*>(av_mallocz(config.size()+AV_INPUT_BUFFER_PADDING_SIZE));
        if(!codec->extradata){avcodec_free_context(&codec);return nullptr;}
        std::memcpy(codec->extradata,config.data(),config.size());codec->extradata_size=static_cast<int>(config.size());
        codec->thread_count=threads;
        if(avcodec_open2(codec,decoder,nullptr)<0)avcodec_free_context(&codec);
        return codec;
    };
    if(mp4.video.present)switch(mp4.video.codec) {
    case Codec::h264:video=open(&ff_h264_decoder,AV_CODEC_ID_H264,mp4.video.config,2);break;
    case Codec::hevc:video=open(&ff_hevc_decoder,AV_CODEC_ID_HEVC,mp4.video.config,2);break;
    case Codec::vp8:video=open(&ff_vp8_decoder,AV_CODEC_ID_VP8,mp4.video.config,2);break;
    case Codec::vp9:video=open(&ff_vp9_decoder,AV_CODEC_ID_VP9,mp4.video.config,2);break;
    default:break;
    }
    if(mp4.audio.present)switch(mp4.audio.codec) {
    case Codec::aac:sound=open(&ff_aac_decoder,AV_CODEC_ID_AAC,mp4.audio.config,1);break;
    case Codec::opus:sound=open(&ff_opus_decoder,AV_CODEC_ID_OPUS,mp4.audio.config,1);break;
    case Codec::vorbis:sound=open(&ff_vorbis_decoder,AV_CODEC_ID_VORBIS,mp4.audio.config,1);break;
    default:break;
    }
    bool pictures=video!=nullptr;
    if(pictures) {
        pthread_mutex_lock(&lock_);
        for(auto*& pixels:pixels_){if(!pixels)pixels=static_cast<std::uint32_t*>(std::malloc(std::size_t(frameWidth)*frameHeight*4));pictures=pictures&&pixels;}
        pthread_mutex_unlock(&lock_);
    }
    ring_=sound?static_cast<std::int16_t*>(std::malloc(sizeof(std::int16_t)*2*ringFrames)):nullptr;
    hasAudio_=ring_&&output_.open(2);
    const bool usable=frame&&(pictures||hasAudio_)&&(!mp4.video.present||pictures)&&(!mp4.audio.present||hasAudio_);
    {
        char note[160];
        std::snprintf(note,sizeof(note),"AD file=%zuKB video=%ux%u/%zu audio=%uHz/%uch/%zu length=%lldms usable=%d",size/1024,
                      mp4.video.width,mp4.video.height,mp4.video.samples.size(),mp4.audio.sampleRate,mp4.audio.channels,mp4.audio.samples.size(),
                      static_cast<long long>(std::max(mp4.video.durationUs(),mp4.audio.durationUs())/1000),usable?1:0);
        opennow_media_note(note);
    }
    if(usable) {
        durationUs_=static_cast<std::int64_t>(ad_.lengthMs)*1000;
        const auto duration=std::max(mp4.video.present?mp4.video.durationUs():0,mp4.audio.present?mp4.audio.durationUs():0);
        if(duration>0)durationUs_=duration;
        resamplePos_=0;lastLeft_=lastRight_=0;picturesQueued_=0;soundFrames_=0;
        pthread_mutex_lock(&lock_);ringRead_=ringWrite_=0;audioDecoded_=!hasAudio_;pthread_mutex_unlock(&lock_);
        audioDone_=!hasAudio_;playedFrames_=0;audioStop_=false;
        if(hasAudio_&&scePthreadCreate(&audioThread_,nullptr,audio,this,"opennow-ad-audio")){audioThread_=nullptr;hasAudio_=false;audioDone_=true;}
        std::size_t videoNext=0,audioNext=0;
        bool videoMore=pictures,audioMore=hasAudio_,finished=false;
        while(running_) {
            bool worked=false;
            // The clock moves the pictures on, whether or not the queue screen is drawing them.
            pthread_mutex_lock(&lock_);advance();const unsigned fill=ringFill();pthread_mutex_unlock(&lock_);
            if(audioMore&&fill<outputRate/2) {
                audioMore=decodeAudio(mp4,file,sound,frame,audioNext);worked=true;
                if(!audioMore){pthread_mutex_lock(&lock_);audioDecoded_=true;pthread_cond_broadcast(&wake_);pthread_mutex_unlock(&lock_);}
            }
            if(videoMore&&running_) {
                pthread_mutex_lock(&lock_);
                unsigned free=0;for(unsigned i=0;i<slots;++i)if(!slotBusy_[i]&&static_cast<int>(i)!=current_)++free;
                const bool room=queueCount_<queued&&free;
                pthread_mutex_unlock(&lock_);
                if(room){videoMore=decodeVideo(mp4,file,video,frame,videoNext);worked=true;}
            }
            if(!playing_) {
                pthread_mutex_lock(&lock_);
                // Never start on a track that ended without producing anything: that file did not
                // play, and the check below hands the ad to the next one.
                const bool videoReady=!pictures||queueCount_>0||(!videoMore&&picturesQueued_>0);
                const bool soundReady=!hasAudio_||ringFill()>=outputRate/4||(audioDecoded_&&soundFrames_>0);
                const bool primed=videoReady&&soundReady;
                pthread_mutex_unlock(&lock_);
                if(primed)begin();
            }
            // A track that ended without producing anything will not play: stop now (reported below).
            if((pictures&&!videoMore&&!picturesQueued_)||(hasAudio_&&!audioMore&&!soundFrames_)){finished=true;break;}
            if(playing_&&!videoMore&&!audioMore&&audioDone_) {
                pthread_mutex_lock(&lock_);const bool shown=queueCount_==0;pthread_mutex_unlock(&lock_);
                if(shown&&clockUs()>=durationUs_.load()){finished=true;break;}
            }
            if(!worked) {
                // Nothing to decode: wait for the picture or the sound to make room.
                pthread_mutex_lock(&lock_);if(running_)waitBriefly(wake_,lock_);pthread_mutex_unlock(&lock_);
            }
        }
        // Reaching the end of the file is not playing the ad: every track it has must really have
        // been decoded (at least half its pictures, half its sound), or it is reported as failed.
        if(finished) {
            pthread_mutex_lock(&lock_);const auto pictures=picturesQueued_;const auto sound=soundFrames_;pthread_mutex_unlock(&lock_);
            const std::uint64_t expectedSound=static_cast<std::uint64_t>(std::max<std::int64_t>(0,mp4.audio.durationUs()))*outputRate/1000000;
            const bool picturesOk=!mp4.video.present||pictures*2>=mp4.video.samples.size();
            const bool soundOk=!mp4.audio.present||(sound*2>=expectedSound&&playedFrames_.load()*2>=expectedSound);
            if(!picturesOk||!soundOk) {
                char note[128];std::snprintf(note,sizeof(note),"AD not played: decoded %zu/%zu pictures, %llu/%llu sound frames",
                                             pictures,mp4.video.samples.size(),static_cast<unsigned long long>(sound),static_cast<unsigned long long>(expectedSound));
                // Nothing started yet: another file may still play. Started: the outcome is final.
                if(playing_)fail(note);else{opennow_media_note(note);outcome=Outcome::retry;}
                finished=false;
            }
        }
        if(finished) {
            const auto watched=static_cast<unsigned>(clockUs()/1000);
            char note[80];std::snprintf(note,sizeof(note),"AD played to the end: %ums",watched);opennow_media_note(note);
            event(AdAction::finish,watched);
            done_=true;outcome=Outcome::played;
        }
    } else {
        char note[128];std::snprintf(note,sizeof(note),"AD file not decodable: video=%d audio=%d",video?1:0,hasAudio_?1:0);opennow_media_note(note);
        outcome=Outcome::retry;
    }
    // Wake and join the sound thread before releasing what it reads.
    if(audioThread_) {
        audioStop_=true;
        pthread_mutex_lock(&lock_);pthread_cond_broadcast(&wake_);pthread_mutex_unlock(&lock_);
        scePthreadJoin(audioThread_,nullptr);audioThread_=nullptr;
    }
    output_.close();
    std::free(ring_);ring_=nullptr;std::free(scratch_);scratch_=nullptr;scratchFrames_=0;
    avcodec_free_context(&video);avcodec_free_context(&sound);av_frame_free(&frame);
    if(outcome==Outcome::retry) {
        // Back to a clean player for the next file: no picture queued, nothing played.
        pthread_mutex_lock(&lock_);
        for(auto& busy:slotBusy_)busy=false;
        current_=-1;queueCount_=0;++serial_;ringRead_=ringWrite_=0;audioDecoded_=true;
        pthread_mutex_unlock(&lock_);
        playing_=false;audioDone_=true;hasAudio_=false;playedFrames_=0;
        if(scaler_){sws_freeContext(scaler_);scaler_=nullptr;}
        return outcome;
    }
    loading_=false;
    return outcome;
}
}
