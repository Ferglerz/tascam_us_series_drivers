obj-m += snd-usb-us144mkii.o
snd-usb-us144mkii-y := us144mkii.o us144mkii_pcm.o us144mkii_playback.o \
	us144mkii_capture.o us144mkii_midi.o \
	core_capture_decode.o core_feedback_pll.o core_sample_rate.o \
	core_midi_framing.o core_ghost_stream.o
ccflags-y += -I$(src)/../../core/include
all:
	$(MAKE) -C /lib/modules/$(shell uname -r)/build M=$(CURDIR) modules
clean:
	$(MAKE) -C /lib/modules/$(shell uname -r)/build M=$(CURDIR) clean || true
	rm -f *.o *.ko *.mod *.mod.c Module.symvers modules.order .*.cmd
