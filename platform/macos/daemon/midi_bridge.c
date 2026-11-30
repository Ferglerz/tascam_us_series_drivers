// SPDX-License-Identifier: GPL-2.0-only
/* Per-login CoreMIDI endpoints; the system daemon exclusively owns USB. */
#include <CoreMIDI/CoreMIDI.h>
#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/file.h>
#include "us144_shm_client.h"
#include "us144_ring.h"
#include "us144/midi_stream.h"

static volatile sig_atomic_t stop;
static us144_shm_mapping map;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static MIDIEndpointRef source;
static void signal_stop(int sig) { (void)sig; stop = 1; }
static void receive(const MIDIPacketList *list, void *ctx, void *connection)
{
    (void)ctx; (void)connection;
    pthread_mutex_lock(&lock);
    const MIDIPacket *p = &list->packet[0];
    for (UInt32 i = 0; i < list->numPackets; i++, p = MIDIPacketNext(p)) {
        if (map.hdr && us144_shm_header_ok(map.hdr) && us144_shm_load_u32(&map.hdr->midi_ready))
            us144_midi_queue_write(&map.hdr->midi_output, p->data, p->length);
    }
    pthread_mutex_unlock(&lock);
}
static void emit(void *ctx, const uint8_t *data, size_t n)
{
    (void)ctx;
    union { MIDIPacketList list; uint8_t bytes[1024]; } storage;
    MIDIPacket *p = MIDIPacketListInit(&storage.list);
    if (MIDIPacketListAdd(&storage.list, sizeof(storage), p, mach_absolute_time(), n, data))
        MIDIReceived(source, &storage.list);
}
int main(void)
{
    char lock_path[128];
    snprintf(lock_path, sizeof(lock_path), "/tmp/org.us144mkii.midi.%u.lock", getuid());
    int fd = open(lock_path, O_CREAT | O_RDONLY | O_NOFOLLOW, 0600);
    if (fd < 0 || flock(fd, LOCK_EX | LOCK_NB)) { fprintf(stderr, "MIDI bridge already running\n"); return 1; }
    signal(SIGINT, signal_stop); signal(SIGTERM, signal_stop);
    MIDIClientRef client = 0; MIDIEndpointRef destination = 0;
    OSStatus err = MIDIClientCreate(CFSTR("Tascam US Series Bridge"), NULL, NULL, &client);
    if (!err) err = MIDISourceCreate(client, CFSTR("Tascam US Series MIDI"), &source);
    if (!err) err = MIDIDestinationCreate(client, CFSTR("Tascam US Series MIDI"), receive, NULL, &destination);
    if (err) { fprintf(stderr, "CoreMIDI setup failed: %d\n", (int)err); if (client) MIDIClientDispose(client); return 1; }
    MIDIObjectSetIntegerProperty(source, kMIDIPropertyUniqueID, 0x55313249);
    MIDIObjectSetIntegerProperty(destination, kMIDIPropertyUniqueID, 0x5531324f);
    MIDIObjectSetStringProperty(source, kMIDIPropertyManufacturer, CFSTR("TASCAM"));
    MIDIObjectSetStringProperty(destination, kMIDIPropertyManufacturer, CFSTR("TASCAM"));
    fprintf(stderr, "CoreMIDI: Tascam US Series MIDI input/output available\n");
    us144_midi_parser parser = {0}; uint32_t generation = 0;
    uint64_t dropped = 0; unsigned retry = 0;
    while (!stop) {
        uint8_t bytes[256]; size_t n = 0;
        pthread_mutex_lock(&lock);
        if (!map.hdr && retry++ % 1000 == 0) (void)us144_shm_map_existing(&map, 1);
        if (map.hdr) {
            if (!us144_shm_header_ok(map.hdr)) { us144_shm_unmap(&map); memset(&parser, 0, sizeof(parser)); }
            else {
                uint32_t gen = us144_shm_load_u32(&map.hdr->generation);
                uint64_t lost = us144_shm_load_u64(&map.hdr->midi_input.dropped);
                if (gen != generation || lost != dropped || !us144_shm_load_u32(&map.hdr->midi_ready)) {
                    memset(&parser, 0, sizeof(parser)); generation = gen; dropped = lost;
                }
                n = us144_midi_queue_read(&map.hdr->midi_input, bytes, sizeof(bytes));
            }
        }
        pthread_mutex_unlock(&lock);
        if (n) us144_midi_parse(&parser, bytes, n, emit, NULL);
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.001, false);
    }
    MIDIEndpointDispose(destination);
    pthread_mutex_lock(&lock); us144_shm_unmap(&map); pthread_mutex_unlock(&lock);
    MIDIClientDispose(client); close(fd); return 0;
}
