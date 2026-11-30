// SPDX-License-Identifier: GPL-2.0-only
#include <CoreMIDI/CoreMIDI.h>
#include <CoreFoundation/CoreFoundation.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t received[4096]; static size_t count;
static void receive(const MIDIPacketList *list, void *a, void *b)
{
    (void)a; (void)b;
    pthread_mutex_lock(&lock);
    const MIDIPacket *p = &list->packet[0];
    for (UInt32 i=0; i<list->numPackets; i++, p=MIDIPacketNext(p)) {
        if (count + p->length <= sizeof(received)) { memcpy(received+count,p->data,p->length); count += p->length; }
    }
    pthread_mutex_unlock(&lock);
}
static MIDIEndpointRef find(int input)
{
    ItemCount n = input ? MIDIGetNumberOfSources() : MIDIGetNumberOfDestinations();
    for (ItemCount i=0;i<n;i++) {
        MIDIEndpointRef e = input ? MIDIGetSource(i) : MIDIGetDestination(i);
        CFStringRef name = NULL;
        if (!MIDIObjectGetStringProperty(e,kMIDIPropertyName,&name)) {
            int match = CFEqual(name,CFSTR("Tascam US Series MIDI")); CFRelease(name);
            if (match) return e;
        }
    }
    return 0;
}
static double now_seconds(void)
{
    struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t);
    return t.tv_sec + t.tv_nsec/1e9;
}
static void wait_for_bytes(size_t wanted,double seconds)
{
    double deadline=now_seconds()+seconds;
    while(now_seconds()<deadline) {
        pthread_mutex_lock(&lock); size_t n=count; pthread_mutex_unlock(&lock);
        if(n>=wanted) break;
        CFRunLoopRunInMode(kCFRunLoopDefaultMode,0.001,false);
        usleep(1000); /* A run loop with no sources can return immediately. */
    }
}
int main(int argc,char **argv)
{
    unsigned long repeats=1;
    if(argc>2 || (argc==2 && !strcmp(argv[1],"--help"))) {
        printf("Usage: %s [repeat-count: 1..1000]\n",argv[0]); return argc>2;
    }
    if(argc==2) {
        char *end; repeats=strtoul(argv[1],&end,10);
        if(!argv[1][0] || *end || repeats<1 || repeats>1000) {
            fprintf(stderr,"Repeat count must be 1..1000\n"); return 1;
        }
    }
    MIDIClientRef client=0; MIDIPortRef in=0,out=0;
    OSStatus err = MIDIClientCreate(CFSTR("Tascam MIDI loopback test"),NULL,NULL,&client);
    MIDIEndpointRef source=find(1), dest=find(0);
    if (err || !source || !dest) { fprintf(stderr,"Tascam CoreMIDI ports unavailable (%d)\n",(int)err); return 1; }
    if ((err=MIDIInputPortCreate(client,CFSTR("Test input"),receive,NULL,&in)) ||
        (err=MIDIOutputPortCreate(client,CFSTR("Test output"),&out)) ||
        (err=MIDIPortConnectSource(in,source,NULL))) { fprintf(stderr,"MIDI port setup: %d\n",(int)err); return 1; }
    wait_for_bytes(SIZE_MAX,0.1);
    const uint8_t messages[]={0x90,60,100,0x80,60,0,0xb0,1,64,0xc0,10,0xe0,0,64,0xf8,0xf0,0x7d,1,2,3,4,5,6,7,8,9,0xf7};
    int result=0;
    for(unsigned long round=0;round<repeats;round++) {
        pthread_mutex_lock(&lock); count=0; pthread_mutex_unlock(&lock);
        uint8_t sent[sizeof(messages) + 600];
        memcpy(sent,messages,sizeof(messages));
        for(size_t i=sizeof(messages);i<sizeof(sent);i++) sent[i]=(uint8_t)((i+round)%128);
        sent[sizeof(messages)]=0xf0; sent[sizeof(messages)+1]=0x7d; sent[sizeof(sent)-1]=0xf7;
        union { MIDIPacketList list; uint8_t bytes[2048]; } storage;
        MIDIPacket *p=MIDIPacketListInit(&storage.list);
        MIDIPacketListAdd(&storage.list,sizeof(storage),p,0,sizeof(sent),sent);
        err=MIDISend(out,dest,&storage.list);
        if(!err) wait_for_bytes(sizeof(sent),5.0);
        pthread_mutex_lock(&lock);
        int fail=err || count!=sizeof(sent) || memcmp(sent,received,sizeof(sent));
        printf("CoreMIDI -> USB OUT -> DIN cable -> USB IN -> CoreMIDI: round=%lu/%lu sent=%zu received=%zu\n",round+1,repeats,sizeof(sent),count);
        if (fail) {
            size_t mismatch=0;
            while(mismatch<count && mismatch<sizeof(sent) && sent[mismatch]==received[mismatch]) mismatch++;
            printf("first mismatch at byte %zu\n",mismatch);
            for (size_t i=mismatch;i<count && i<mismatch+24;i++) printf("%02x ",received[i]); puts("");
        }
        printf("RESULT: %s\n",fail?"FAIL":"PASS");
        pthread_mutex_unlock(&lock);
        if(fail) { result=1; break; }
    }
    MIDIPortDisconnectSource(in,source);
    MIDIClientDispose(client); return result;
}
