// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the real Core Audio device (not the shared-memory test model). */
#include <CoreAudio/CoreAudio.h>
#include <AudioToolbox/AudioToolbox.h>
#include <CoreFoundation/CoreFoundation.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdatomic.h>
static float *samples;
static size_t capacity;
static _Atomic size_t captured;
static _Atomic unsigned callbacks;
static OSStatus record(AudioDeviceID dev,const AudioTimeStamp *now,const AudioBufferList *input,
 const AudioTimeStamp *it,AudioBufferList *output,const AudioTimeStamp *ot,void *ctx)
{
    (void)dev;(void)now;(void)it;(void)ot;(void)ctx;
    for(UInt32 b=0;b<output->mNumberBuffers;b++) memset(output->mBuffers[b].mData,0,output->mBuffers[b].mDataByteSize);
    size_t pos=atomic_load_explicit(&captured,memory_order_relaxed);
    if(input->mNumberBuffers==1 && input->mBuffers[0].mNumberChannels==4 && input->mBuffers[0].mData) {
        size_t n=input->mBuffers[0].mDataByteSize/(4*sizeof(float));
        if(n>capacity-pos) n=capacity-pos;
        memcpy(samples+pos*4,input->mBuffers[0].mData,n*4*sizeof(float));
        atomic_store_explicit(&captured,pos+n,memory_order_release);
        atomic_fetch_add(&callbacks,1);
    }
    return noErr;
}
int main(int argc,char **argv)
{
    unsigned seconds=10;
    const char *path="hal-capture.wav";
    if(argc>1) path=argv[1];
    if(argc>2) seconds=(unsigned)atoi(argv[2]);
    if(!seconds || seconds>300) return 1;
    if(access(path,F_OK)==0) { fprintf(stderr,"Refusing to overwrite %s\n",path); return 1; }
    AudioObjectPropertyAddress a={kAudioHardwarePropertyDevices,kAudioObjectPropertyScopeGlobal,kAudioObjectPropertyElementMain};
    UInt32 bytes=0;
    OSStatus err=AudioObjectGetPropertyDataSize(kAudioObjectSystemObject,&a,0,NULL,&bytes);
    AudioDeviceID *ids=malloc(bytes),device=0;
    if(err || !ids) return 1;
    err=AudioObjectGetPropertyData(kAudioObjectSystemObject,&a,0,NULL,&bytes,ids);
    if(err) return 1;
    for(UInt32 i=0;i<bytes/sizeof(*ids);i++) {
        CFStringRef name=NULL; UInt32 size=sizeof(name);
        AudioObjectPropertyAddress n={kAudioDevicePropertyDeviceUID,kAudioObjectPropertyScopeGlobal,kAudioObjectPropertyElementMain};
        if(!AudioObjectGetPropertyData(ids[i],&n,0,NULL,&size,&name)) {
            if(CFEqual(name,CFSTR("US144MKIIDevice_UID"))) device=ids[i];
            CFRelease(name);
        }
    }
    free(ids);
    if(!device) { fprintf(stderr,"Tascam Core Audio device not found\n"); return 1; }
    Float64 wanted=argc>3?atof(argv[3]):0;
    if(argc>3) {
        if(wanted!=44100 && wanted!=48000 && wanted!=88200 && wanted!=96000) return 1;
        a=(AudioObjectPropertyAddress){kAudioDevicePropertyNominalSampleRate,kAudioObjectPropertyScopeGlobal,kAudioObjectPropertyElementMain};
        err=AudioObjectSetPropertyData(device,&a,0,NULL,sizeof(wanted),&wanted);
        if(err) { fprintf(stderr,"CoreAudio rate request failed: %d\n",(int)err); return 1; }
    }
    AudioStreamBasicDescription format={0}; bytes=sizeof(format);
    a=(AudioObjectPropertyAddress){kAudioDevicePropertyStreamFormat,kAudioObjectPropertyScopeInput,kAudioObjectPropertyElementMain};
    for(unsigned retry=0;retry<100;retry++) {
        bytes=sizeof(format);
        err=AudioObjectGetPropertyData(device,&a,0,NULL,&bytes,&format);
        if(err || !wanted || format.mSampleRate==wanted) break;
        usleep(50000);
    }
    if(wanted && format.mSampleRate!=wanted) { fprintf(stderr,"CoreAudio rate did not change\n"); return 1; }
    if(err || format.mChannelsPerFrame!=4 || !(format.mFormatFlags&kAudioFormatFlagIsFloat)) { fprintf(stderr,"Unexpected input format (%d)\n",(int)err); return 1; }
    if(wanted) usleep(500000); /* Allow the USB retune to settle before measuring. */
    printf("CoreAudio device=%u rate=%.0f channels=%u\n",device,format.mSampleRate,format.mChannelsPerFrame);
    capacity=(size_t)format.mSampleRate*(seconds+1); samples=calloc(capacity*4,sizeof(float));
    if(!samples) return 1;
    AudioDeviceIOProcID proc=NULL;
    err=AudioDeviceCreateIOProcID(device,record,NULL,&proc);
    if(!err) err=AudioDeviceStart(device,proc);
    if(err) { fprintf(stderr,"CoreAudio start failed: %d\n",(int)err); free(samples); return 1; }
    sleep(seconds);
    AudioDeviceStop(device,proc); AudioDeviceDestroyIOProcID(device,proc);
    size_t frames=atomic_load(&captured);
    printf("callbacks=%u frames=%zu duration=%.3f\n",atomic_load(&callbacks),frames,frames/format.mSampleRate);
    unsigned nonzero_channels=0;
    size_t invalid=0, zero_run=0, longest_zero=0;
    for(size_t i=0;i<frames;i++) {
        if(samples[i*4]==0 && samples[i*4+1]==0) {
            if(++zero_run>longest_zero) longest_zero=zero_run;
        } else zero_run=0;
    }
    printf("longest_digital_silence_frames=%zu duration_ms=%.3f\n",longest_zero,1000.0*longest_zero/format.mSampleRate);
    for(unsigned c=0;c<4;c++) {
        double sum=0,peak=0; size_t nonzero=0;
        for(size_t i=0;i<frames;i++) { double v=samples[i*4+c]; invalid+=!isfinite(v); sum+=v*v; if(fabs(v)>peak) peak=fabs(v); nonzero+=v!=0; }
        double rms=frames?sqrt(sum/frames):0;
        printf("channel=%u rms_dbfs=%.2f peak_dbfs=%.2f nonzero=%zu\n",c+1,rms?20*log10(rms):-INFINITY,peak?20*log10(peak):-INFINITY,nonzero);
        nonzero_channels+=nonzero>0;
    }
    CFURLRef url=CFURLCreateFromFileSystemRepresentation(NULL,(const UInt8 *)path,strlen(path),false);
    AudioFileID file=NULL;
    err=AudioFileCreateWithURL(url,kAudioFileWAVEType,&format,0,&file); CFRelease(url);
    if(!err) { bytes=(UInt32)(frames*4*sizeof(float)); err=AudioFileWriteBytes(file,false,0,&bytes,samples); AudioFileClose(file); }
    free(samples);
    int fail=err || invalid || !nonzero_channels || frames<format.mSampleRate*(seconds-0.5);
    printf("CoreAudio recording: %s (%s)\n",fail?"FAIL":"PASS",path); return fail;
}
