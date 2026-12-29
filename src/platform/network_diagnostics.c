// SPDX-License-Identifier: GPL-3.0-or-later
// Fixed diagnostics and libcurl errors only. Never headers or bodies.
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../app_storage.h"
extern int sceKernelOpen(const char*,int,unsigned);
extern int64_t sceKernelWrite(int,const void*,size_t);
extern int sceKernelClose(int);
extern int sceKernelRename(const char*,const char*);
static void network_write(const char* message) {
    int fd=sceKernelOpen(opennow_storage_file("network.log"),O_WRONLY|O_CREAT|O_APPEND,0644);
    if (fd<0) return;
    size_t size=strnlen(message,384);
    sceKernelWrite(fd,message,size);sceKernelWrite(fd,"\n",1);sceKernelClose(fd);
}
void opennow_network_note(const char* message) {
    static unsigned entries;
    if (__atomic_fetch_add(&entries,1,__ATOMIC_RELAXED)>=64) return;
    network_write(message);
}
void opennow_refresh_start_failed(void) {
    // Socket diagnostics can exhaust their budget long before the first renewal.
    static unsigned failures;
    if (__atomic_fetch_add(&failures,1,__ATOMIC_RELAXED)>=4) return;
    network_write("Login refresh thread failed to start, retrying in 30 s");
}
void opennow_network_result(const char* operation,int result,int error) {
    char line[128];snprintf(line,sizeof(line),"%s result=%d errno=%d",operation,result,error);
    opennow_network_note(line);
}

void opennow_classic_note(const char* message);
// Classic stream: decoder notes are mirrored into classic-stream.log ("MEDIA ..."), with their
// own budget, so the stream log alone explains a decoder failure.
static int media_mirror;
static unsigned media_mirrored;
void opennow_media_mirror_classic(int enabled) {__atomic_store_n(&media_mirror,enabled,__ATOMIC_RELAXED);}

// Whitelisted media counters/SDP codec lines only, never ICE credentials or payloads.
// Connection state changes, signaling and failure summaries have their own budget: a long first stream
// spends the general one (2 s stats), and a later stream that fails must still say where it stopped.
static int media_connection_line(const char* m) {
    return m&&(!strncmp(m,"ICE state=",10)||!strncmp(m,"ICE at failure",14)||!strncmp(m,"WEBRTC state=",13)||!strncmp(m,"SIGNALING ",10));
}
void opennow_media_note(const char* message) {
    static unsigned count,connection;
    if (message&&__atomic_load_n(&media_mirror,__ATOMIC_RELAXED)&&__atomic_fetch_add(&media_mirrored,1,__ATOMIC_RELAXED)<40) {
        char line[400];snprintf(line,sizeof(line),"MEDIA %.390s",message);opennow_classic_note(line);
    }
    if (media_connection_line(message)){if(__atomic_fetch_add(&connection,1,__ATOMIC_RELAXED)>=64)return;}
    else if (__atomic_fetch_add(&count,1,__ATOMIC_RELAXED)>=160) return;
    int fd=sceKernelOpen(opennow_storage_file("media.log"),O_WRONLY|O_CREAT|O_APPEND,0644);
    if(fd<0)return;
    sceKernelWrite(fd,message,strnlen(message,384));sceKernelWrite(fd,"\n",1);sceKernelClose(fd);
}

// Classic stream log (classic-stream.log, one session per file): granted profile, status codes,
// server connection descriptors, 5 s statistics and key events. Never session IDs, tokens,
// keys, ICE credentials, request bodies or query strings (classic_probe.cpp filters them).
// Detail lines share a 400-line budget and "CLASSIC-PROBE" stage lines a 200-line one; the end
// lines (stream end, result, release, quit, fallback) have their own budget, so a long session
// can never hide how it ended (the rumble total shares that budget).
static unsigned classic_count,classic_priority,classic_final;
static int classic_final_line(const char* m) {
    static const char* const prefixes[]={"CLASSIC-PROBE result","CLASSIC-PROBE release","CLASSIC-PROBE stream end","CLASSIC-PROBE stream result",
        "CLASSIC-PROBE stream stop","CLASSIC-PROBE stream user quit","CLASSIC-PROBE stream server ended","CLASSIC-PROBE stream input released",
        "CLASSIC-PROBE stream frames=","CLASSIC-PROBE stream fec","CLASSIC-PROBE stream recovery gaps","CLASSIC-PROBE stream audio packets=",
        "CLASSIC-PROBE stream input ready=","CLASSIC-PROBE stream control sctp","CLASSIC-STREAM session","CLASSIC-STREAM fallback",
        "CLASSIC-STREAM udp closed","CLASSIC-PROBE cancelled","CLASSIC-HDR result","CLASSIC-HDR on screen","CLASSIC-HDR attempt",
        "CLASSIC-STREAM rumble total"};
    for(unsigned i=0;i<sizeof(prefixes)/sizeof(prefixes[0]);++i)if(!strncmp(m,prefixes[i],strlen(prefixes[i])))return 1;
    return 0;
}
// A new classic launch starts a fresh log with fresh budgets. The previous one is kept as
// classic-stream.prev.log, so a session that was killed (and then resumed) keeps its log.
void opennow_classic_log_begin(void) {
    __atomic_store_n(&classic_count,0,__ATOMIC_RELAXED);__atomic_store_n(&classic_priority,0,__ATOMIC_RELAXED);
    __atomic_store_n(&classic_final,0,__ATOMIC_RELAXED);__atomic_store_n(&media_mirrored,0,__ATOMIC_RELAXED);
    sceKernelRename(opennow_storage_file("classic-stream.log"),opennow_storage_file("classic-stream.prev.log"));
    int fd=sceKernelOpen(opennow_storage_file("classic-stream.log"),O_WRONLY|O_CREAT|O_TRUNC,0644);
    if(fd>=0)sceKernelClose(fd);
}
void opennow_classic_note(const char* message) {
    if(!message)return;
    if(classic_final_line(message)){if(__atomic_fetch_add(&classic_final,1,__ATOMIC_RELAXED)>=64)return;}
    else if(!strncmp(message,"CLASSIC-PROBE",13)){if(__atomic_fetch_add(&classic_priority,1,__ATOMIC_RELAXED)>=200)return;}
    else if(__atomic_fetch_add(&classic_count,1,__ATOMIC_RELAXED)>=400) return;
    int fd=sceKernelOpen(opennow_storage_file("classic-stream.log"),O_WRONLY|O_CREAT|O_APPEND,0644);
    if(fd<0)return;
    sceKernelWrite(fd,message,strnlen(message,512));sceKernelWrite(fd,"\n",1);sceKernelClose(fd);
}

// SPS contains codec configuration, dimensions and color metadata only.
// Store the first bounded HEVC SPS, never VCL/game pictures or audio.
void opennow_hevc_sps_note(const uint8_t* nal,size_t size) {
 if(!nal||size<5||size>2048||((nal[0]>>1)&63)!=33)return;
 int fd=sceKernelOpen(opennow_storage_file("video-sps.bin"),O_WRONLY|O_CREAT|O_TRUNC,0644);
 if(fd<0)return;sceKernelWrite(fd,nal,size);sceKernelClose(fd);
}
