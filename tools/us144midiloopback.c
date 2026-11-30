// SPDX-License-Identifier: GPL-2.0-only
/* Direct USB transport test. Stop the CoreMIDI bridge before using this tool. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "us144_shm_client.h"
int main(void) {
    us144_shm_mapping m;
    int r = us144_shm_map_existing(&m, 1);
    if (r) { fprintf(stderr, "SHM open failed: %d\n", r); return 1; }
    if (!us144_shm_load_u32(&m.hdr->midi_ready)) { fprintf(stderr, "USB MIDI is not ready\n"); return 1; }
    const uint8_t sent[] = {0x90,60,100, 0x80,60,0, 0xb0,1,64, 0xc0,10, 0xe0,0,64, 0xf8, 0xf0,0x7d,1,2,3,4,5,6,7,8,9,0xf7};
    uint8_t got[sizeof(sent) + 64]; size_t n = 0;
    us144_shm_store_u64(&m.hdr->midi_input.read, us144_shm_load_u64(&m.hdr->midi_input.write));
    uint64_t tx = us144_shm_load_u64(&m.hdr->midi_tx_bytes);
    uint64_t rx = us144_shm_load_u64(&m.hdr->midi_rx_packets);
    us144_midi_queue_write(&m.hdr->midi_output, sent, sizeof(sent));
    for (unsigned i = 0; i < 5000 && n < sizeof(sent); i++) {
        n += us144_midi_queue_read(&m.hdr->midi_input, got + n, sizeof(got) - n);
        usleep(1000);
    }
    printf("sent=%zu received=%zu USB_tx=%llu USB_rx_packets=%llu\n", sizeof(sent), n,
        (unsigned long long)(us144_shm_load_u64(&m.hdr->midi_tx_bytes)-tx),
        (unsigned long long)(us144_shm_load_u64(&m.hdr->midi_rx_packets)-rx));
    for (size_t i=0;i<n;i++) printf("%02x ",got[i]); puts("");
    r = n != sizeof(sent) || memcmp(sent,got,sizeof(sent));
    printf("MIDI LOOPBACK: %s\n", r ? "FAIL" : "PASS");
    us144_shm_unmap(&m); return !!r;
}
