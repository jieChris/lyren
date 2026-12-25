#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudio/CoreAudio.h>
#import <Foundation/Foundation.h>
#include <stdlib.h>
#include <string.h>

#include "coreaudio.h"

struct lymac_audio {
    AudioUnit unit;
    AudioDeviceID device;
    lymac_render_fn render;
    void *ctx;
    int running;
};

static OSStatus on_render(void *ref, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *ts, UInt32 bus, UInt32 frames, AudioBufferList *data) {
    (void)flags, (void)ts, (void)bus;
    lymac_audio *a = ref;
    a->render(a->ctx, (float *)data->mBuffers[0].mData, frames);
    return noErr;
}

static OSStatus get(AudioObjectID obj, AudioObjectPropertySelector sel, AudioObjectPropertyScope scope, UInt32 size, void *out) {
    const AudioObjectPropertyAddress addr = {sel, scope, kAudioObjectPropertyElementMain};
    return AudioObjectGetPropertyData(obj, &addr, 0, NULL, &size, out);
}

static AudioDeviceID device_for_uid(const char *uid) {
    if (!uid || !*uid) {
        AudioDeviceID dev = kAudioObjectUnknown;
        get(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, sizeof dev, &dev);
        return dev;
    }
    CFStringRef s = CFStringCreateWithCString(NULL, uid, kCFStringEncodingUTF8);
    AudioDeviceID dev = kAudioObjectUnknown;
    const AudioObjectPropertyAddress addr = {kAudioHardwarePropertyTranslateUIDToDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    UInt32 size = sizeof dev;
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, sizeof s, &s, &size, &dev);
    CFRelease(s);
    return dev;
}

static void set_nominal_rate(AudioDeviceID dev, double rate) {
    const AudioObjectPropertyAddress ranges = {kAudioDevicePropertyAvailableNominalSampleRates, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(dev, &ranges, 0, NULL, &size) != noErr || size == 0) {
        return;
    }
    AudioValueRange *list = malloc(size);
    AudioObjectGetPropertyData(dev, &ranges, 0, NULL, &size, list);
    int ok = 0;
    for (UInt32 i = 0; i < size / sizeof *list; ++i) {
        ok |= rate >= list[i].mMinimum && rate <= list[i].mMaximum;
    }
    free(list);
    if (ok) {
        const AudioObjectPropertyAddress addr = {kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
        AudioObjectSetPropertyData(dev, &addr, 0, NULL, sizeof rate, &rate);
    }
}

static int fail(OSStatus st, const char *what, char *err, size_t err_size) {
    snprintf(err, err_size, "CoreAudio: %s failed (%d)", what, (int)st);
    return 0;
}

lymac_audio *lymac_audio_new(const char *device_uid, double rate, uint32_t channels, int match_rate, lymac_render_fn render, void *ctx, char *err,
                             size_t err_size) {
    const int follow_default = !device_uid || !*device_uid;
    AudioComponentDescription desc = {
        .componentType = kAudioUnitType_Output,
        .componentSubType = follow_default ? kAudioUnitSubType_DefaultOutput : kAudioUnitSubType_HALOutput,
        .componentManufacturer = kAudioUnitManufacturer_Apple,
    };
    AudioComponent comp = AudioComponentFindNext(NULL, &desc);
    lymac_audio *a = calloc(1, sizeof *a);
    a->render = render;
    a->ctx = ctx;
    OSStatus st = comp ? AudioComponentInstanceNew(comp, &a->unit) : kAudioUnitErr_NoConnection;
    if (st != noErr) {
        fail(st, "opening the output unit", err, err_size);
        free(a);
        return NULL;
    }
    a->device = device_for_uid(device_uid);
    if (!follow_default) {
        if (a->device == kAudioObjectUnknown) {
            snprintf(err, err_size, "Audio device not found");
            lymac_audio_free(a);
            return NULL;
        }
        AudioUnitSetProperty(a->unit, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, &a->device, sizeof a->device);
    }
    if (match_rate && a->device != kAudioObjectUnknown) {
        set_nominal_rate(a->device, rate);
    }
    AudioStreamBasicDescription fmt = {
        .mSampleRate = rate,
        .mFormatID = kAudioFormatLinearPCM,
        .mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked,
        .mBytesPerPacket = channels * 4,
        .mFramesPerPacket = 1,
        .mBytesPerFrame = channels * 4,
        .mChannelsPerFrame = channels,
        .mBitsPerChannel = 32,
    };
    if ((st = AudioUnitSetProperty(a->unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &fmt, sizeof fmt)) != noErr) {
        fail(st, "setting the stream format", err, err_size);
        lymac_audio_free(a);
        return NULL;
    }
    AURenderCallbackStruct cb = {.inputProc = on_render, .inputProcRefCon = a};
    AudioUnitSetProperty(a->unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof cb);
    if ((st = AudioUnitInitialize(a->unit)) != noErr) {
        fail(st, "starting the output unit", err, err_size);
        lymac_audio_free(a);
        return NULL;
    }
    return a;
}

int lymac_audio_start(lymac_audio *a) {
    if (!a->running) {
        a->running = AudioOutputUnitStart(a->unit) == noErr;
    }
    return a->running;
}

void lymac_audio_stop(lymac_audio *a) {
    if (a->running) {
        AudioOutputUnitStop(a->unit);
        a->running = 0;
    }
}

void lymac_audio_free(lymac_audio *a) {
    if (!a) {
        return;
    }
    lymac_audio_stop(a);
    AudioUnitUninitialize(a->unit);
    AudioComponentInstanceDispose(a->unit);
    free(a);
}

static AudioDeviceID current_device(lymac_audio *a) {
    AudioDeviceID dev = a->device;
    UInt32 size = sizeof dev;
    AudioUnitGetProperty(a->unit, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, &dev, &size);
    return dev;
}

double lymac_audio_device_rate(lymac_audio *a) {
    Float64 rate = 0;
    get(current_device(a), kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, sizeof rate, &rate);
    return rate;
}

uint32_t lymac_audio_latency_frames(lymac_audio *a) {
    const AudioDeviceID dev = current_device(a);
    UInt32 latency = 0, safety = 0, buffer = 0, stream_latency = 0;
    get(dev, kAudioDevicePropertyLatency, kAudioObjectPropertyScopeOutput, sizeof latency, &latency);
    get(dev, kAudioDevicePropertySafetyOffset, kAudioObjectPropertyScopeOutput, sizeof safety, &safety);
    get(dev, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, sizeof buffer, &buffer);
    AudioStreamID streams[8];
    const AudioObjectPropertyAddress addr = {kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain};
    UInt32 size = sizeof streams;
    if (AudioObjectGetPropertyData(dev, &addr, 0, NULL, &size, streams) == noErr && size >= sizeof streams[0]) {
        get(streams[0], kAudioStreamPropertyLatency, kAudioObjectPropertyScopeGlobal, sizeof stream_latency, &stream_latency);
    }
    return latency + safety + buffer + stream_latency;
}

int lymac_audio_devices(lymac_audio_device *out, int max) {
    const AudioObjectPropertyAddress all = {kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &all, 0, NULL, &size) != noErr) {
        return 0;
    }
    AudioDeviceID *ids = malloc(size ? size : 1);
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &all, 0, NULL, &size, ids);
    int n = 0;
    for (UInt32 i = 0; i < size / sizeof *ids && n < max; ++i) {
        const AudioObjectPropertyAddress streams = {kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain};
        UInt32 ssize = 0;
        if (AudioObjectGetPropertyDataSize(ids[i], &streams, 0, NULL, &ssize) != noErr || ssize == 0) {
            continue;
        }
        CFStringRef uid = NULL, name = NULL;
        get(ids[i], kAudioDevicePropertyDeviceUID, kAudioObjectPropertyScopeGlobal, sizeof uid, &uid);
        get(ids[i], kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, sizeof name, &name);
        if (uid) {
            out[n].id = ids[i];
            CFStringGetCString(uid, out[n].uid, sizeof out[n].uid, kCFStringEncodingUTF8);
            if (!name || !CFStringGetCString(name, out[n].name, sizeof out[n].name, kCFStringEncodingUTF8)) {
                strlcpy(out[n].name, out[n].uid, sizeof out[n].name);
            }
            ++n;
        }
        if (uid) {
            CFRelease(uid);
        }
        if (name) {
            CFRelease(name);
        }
    }
    free(ids);
    return n;
}

static void (*watch_cb)(void *);
static void *watch_ctx;

static OSStatus on_hardware(AudioObjectID obj, UInt32 n, const AudioObjectPropertyAddress *addrs, void *ref) {
    (void)obj, (void)n, (void)addrs, (void)ref;
    if (watch_cb) {
        watch_cb(watch_ctx);
    }
    return noErr;
}

static const AudioObjectPropertyAddress watched[] = {
    {kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain},
    {kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain},
};

void lymac_audio_watch(void (*cb)(void *ctx), void *ctx) {
    if (watch_cb) {
        for (size_t i = 0; i < sizeof watched / sizeof *watched; ++i) {
            AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &watched[i], on_hardware, NULL);
        }
    }
    watch_cb = cb;
    watch_ctx = ctx;
    if (cb) {
        for (size_t i = 0; i < sizeof watched / sizeof *watched; ++i) {
            AudioObjectAddPropertyListener(kAudioObjectSystemObject, &watched[i], on_hardware, NULL);
        }
    }
}
