// SPDX-License-Identifier: GPL-2.0-only
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <grp.h>
#include <pwd.h>
#include <sys/file.h>
#include <time.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/mman.h>
#include <sys/stat.h>
#ifdef __APPLE__
#include <pthread.h>
#include <pthread/qos.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_info.h>
#include <mach/thread_policy.h>
#endif

#include "usb_engine.h"
#include "us144/sample_rate.h"
#include "us144_ring.h"
#include "us144_shm.h"
#include "us144_shm_client.h"

#ifdef __APPLE__
static void enable_usb_realtime(void)
{
    /* libusb dispatches Darwin USB completions through its CFRunLoop thread,
     * then the daemon services them here. Both must meet the 8 ms audio period;
     * interactive QoS alone allowed pauses long enough to exhaust queued I/O. */
    mach_timebase_info_data_t timebase;
    if (mach_timebase_info(&timebase) != KERN_SUCCESS) return;
    thread_time_constraint_policy_data_t policy = {
        .period = (uint32_t)(8000000ULL * timebase.denom / timebase.numer),
        .computation = (uint32_t)(1000000ULL * timebase.denom / timebase.numer),
        .constraint = (uint32_t)(4000000ULL * timebase.denom / timebase.numer),
        .preemptible = TRUE
    };
    thread_act_array_t threads;
    mach_msg_type_number_t count;
    kern_return_t err = task_threads(mach_task_self(), &threads, &count);
    if (err != KERN_SUCCESS) {
        fprintf(stderr, "USB realtime: cannot enumerate threads (%d)\n", err);
        return;
    }
    thread_t current = pthread_mach_thread_np(pthread_self());
    unsigned enabled = 0;
    for (mach_msg_type_number_t i = 0; i < count; i++) {
        thread_extended_info_data_t info = {0};
        mach_msg_type_number_t size = THREAD_EXTENDED_INFO_COUNT;
        (void)thread_info(threads[i], THREAD_EXTENDED_INFO, (thread_info_t)&info, &size);
        if (threads[i] == current || !strcmp(info.pth_name, "org.libusb.device-hotplug")) {
            err = thread_policy_set(threads[i], THREAD_TIME_CONSTRAINT_POLICY,
                                    (thread_policy_t)&policy, THREAD_TIME_CONSTRAINT_POLICY_COUNT);
            if (err == KERN_SUCCESS) enabled++;
            else fprintf(stderr, "USB realtime: cannot set thread policy (%d)\n", err);
        }
        mach_port_deallocate(mach_task_self(), threads[i]);
    }
    vm_deallocate(mach_task_self(), (vm_address_t)threads, count * sizeof(thread_t));
    fprintf(stderr, "USB realtime: enabled for %u threads%s\n", enabled,
            enabled < 2 ? "; USB scheduling coverage incomplete" : "");
}
#endif

static volatile sig_atomic_t g_stop = 0;
static size_t g_shm_map_bytes;
static int open_audio_shm(void)
{
    uid_t owner = geteuid();
    gid_t group = getegid();
#ifdef __APPLE__
    if (owner == 0) {
        struct passwd *audio = getpwnam("_coreaudiod");
        if (!audio) return -ENOENT;
        owner = audio->pw_uid;
        struct group *users = getgrnam("staff");
        if (!users) return -ENOENT;
        group = users->gr_gid;
    }
#endif
    /* Darwin rejects fchmod/fchown on POSIX shm. Set credentials and umask at
     * creation instead. The audio service owns it; local staff users can use
     * the MIDI bridge and tools, including after boot before anyone logs in. */
    int fd = shm_open(us144_shm_posix_name(), O_RDWR, 0);
    if (fd >= 0) {
        struct stat st;
        if (fstat(fd, &st) != 0) { int err = errno; close(fd); return -err; }
        if (st.st_uid == owner && st.st_gid == group && (st.st_mode & 0777) == 0660)
            return fd;
        close(fd);
        if (shm_unlink(us144_shm_posix_name()) != 0) return -errno;
    } else if (errno != ENOENT) return -errno;

    uid_t saved_uid = geteuid();
    gid_t saved_gid = getegid();
    if (group != saved_gid && setegid(group) != 0) return -errno;
    if (owner != saved_uid && seteuid(owner) != 0) {
        int err = errno; (void)setegid(saved_gid); return -err;
    }
    mode_t mask = umask(0007);
    fd = shm_open(us144_shm_posix_name(), O_CREAT | O_EXCL | O_RDWR, 0660);
    int err = errno;
    umask(mask);
    if (owner != saved_uid && seteuid(saved_uid) != 0) { perror("restore daemon uid"); exit(1); }
    if (group != saved_gid && setegid(saved_gid) != 0) { perror("restore daemon gid"); exit(1); }
    return fd < 0 ? -err : fd;
}


static void on_signal(int sig)
{
	(void)sig;
	g_stop = 1;
}

static int create_shm(us144_shm_header **hdr_out)
{
	int fd;
	void *map;
	size_t map_bytes;
	int err;

	fd = open_audio_shm();
	if (fd < 0)
		return fd;

	err = us144_shm_ensure_size(fd);
	if (err < 0) {
		close(fd);
		return err;
	}

	err = us144_shm_query_map_size(fd, &map_bytes);
	if (err < 0) {
		close(fd);
		return err;
	}

	map = mmap(NULL, map_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (map == MAP_FAILED) { int saved = errno; close(fd); return -saved; }
	close(fd);

	{
		us144_shm_header *hdr = (us144_shm_header *)map;
		uint32_t generation = hdr->generation + 1;
		memset(map, 0, map_bytes);
		hdr->generation = generation;
		hdr->magic = US144_SHM_MAGIC;
		hdr->version = US144_SHM_VERSION;
		strncpy(hdr->device_name, "US Series", sizeof(hdr->device_name) - 1);
		*hdr_out = hdr;
	}
	g_shm_map_bytes = map_bytes;
	return 0;
}

static void apply_rate_to_shm(us144_shm_header *shm, unsigned int rate_hz, unsigned int latency_ms)
{
	us144_shm_store_u32(&shm->sample_rate, rate_hz);
	shm->channels_in = US144_SHM_CHANNELS;
	shm->channels_out = US144_SHM_CHANNELS;
	shm->latency_frames = (rate_hz * latency_ms) / 1000U;
	if (shm->latency_frames == 0)
		shm->latency_frames = 1;
	us144_shm_store_u32(&shm->requested_sample_rate, 0);
}

static int parse_pid(const char *s, uint16_t *pid_out)
{
	char *end = NULL;
	unsigned long v;

	if (!s || !pid_out)
		return -1;
	v = strtoul(s, &end, 0);
	if (!end || *end || v == 0 || v > 0xffffUL)
		return -1;
	*pid_out = (uint16_t)v;
	return 0;
}

static int parse_bus_addr(const char *s, int *bus_out, int *addr_out)
{
	unsigned int bus = 0, addr = 0;
	char sep = 0;

	if (!s || !bus_out || !addr_out)
		return -1;
	if (sscanf(s, "%u%c%u", &bus, &sep, &addr) != 3)
		return -1;
	if (sep != ':' && sep != '/')
		return -1;
	if (bus > 255 || addr > 255)
		return -1;
	*bus_out = (int)bus;
	*addr_out = (int)addr;
	return 0;
}

static int list_devices(void)
{
	us144_usb_device_info infos[16];
	size_t count = 0;
	size_t i;
	int err;

	err = us144_usb_engine_list(infos, 16, &count);
	if (err < 0) {
		fprintf(stderr, "list devices failed: %s\n", us144_usb_engine_open_strerror(err));
		return 1;
	}
	if (count == 0) {
		printf("No supported TASCAM devices found.\n");
		return 0;
	}
	printf("Supported TASCAM devices (%zu):\n", count);
	for (i = 0; i < count && i < 16; i++) {
		printf("  [%zu] %s pid=0x%04x bus:addr=%u:%u serial=%s\n", i, infos[i].product_name,
		       infos[i].product_id, infos[i].bus, infos[i].address,
		       infos[i].serial[0] ? infos[i].serial : "(none)");
	}
	if (count > 16)
		printf("  … %zu more not shown\n", count - 16);
	return 0;
}

int main(int argc, char **argv)
{
#ifdef __APPLE__
    /* USB isochronous deadlines also apply while launched as a system service.
     * Set this before libusb creates its event thread so it inherits the QoS. */
    int qos_err = pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    if (qos_err) fprintf(stderr, "USB thread QoS: %s\n", strerror(qos_err));
#endif
	unsigned int rate_hz = 48000;
	unsigned int latency_ms = 50;
	int exit_when_absent = 0;
	int dry_run = 0;
	int list_only = 0;
	us144_shm_header *shm = NULL;
	us144_usb_engine *eng = NULL;
	us144_usb_open_opts open_opts;
	int err;
	long rate_arg;
	long latency_arg;

	memset(&open_opts, 0, sizeof(open_opts));
	open_opts.bus = -1;
	open_opts.address = -1;

	static struct option long_opts[] = {
		{ "latency-ms", required_argument, NULL, 'l' },
		{ "rate", required_argument, NULL, 'r' },
		{ "exit-when-absent", no_argument, NULL, 'e' },
		{ "dry-run", no_argument, NULL, 'd' },
		{ "list", no_argument, NULL, 'L' },
		{ "pid", required_argument, NULL, 'p' },
		{ "serial", required_argument, NULL, 'S' },
		{ "bus-addr", required_argument, NULL, 'b' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 },
	};

	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);

	for (;;) {
		int c = getopt_long(argc, argv, "l:r:edLp:S:b:h", long_opts, NULL);
		if (c == -1)
			break;
		switch (c) {
		case 'l':
			latency_arg = strtol(optarg, NULL, 10);
			if (latency_arg <= 0 || latency_arg > 5000) {
				fprintf(stderr, "invalid --latency-ms\n");
				return 1;
			}
			latency_ms = (unsigned int)latency_arg;
			break;
		case 'r':
			rate_arg = strtol(optarg, NULL, 10);
			if (rate_arg <= 0 || !us144_rate_is_supported((unsigned int)rate_arg)) {
				fprintf(stderr, "unsupported --rate\n");
				return 1;
			}
			rate_hz = (unsigned int)rate_arg;
			break;
		case 'e':
			exit_when_absent = 1;
			break;
		case 'd':
			dry_run = 1;
			break;
		case 'L':
			list_only = 1;
			break;
		case 'p':
			if (parse_pid(optarg, &open_opts.product_id) < 0) {
				fprintf(stderr, "invalid --pid (use e.g. 0x8021 or 32801)\n");
				return 1;
			}
			break;
		case 'S':
			open_opts.serial = optarg;
			break;
		case 'b':
			if (parse_bus_addr(optarg, &open_opts.bus, &open_opts.address) < 0) {
				fprintf(stderr, "invalid --bus-addr (use BUS:ADDR)\n");
				return 1;
			}
			break;
		case 'h':
			fprintf(stderr,
				"Usage: %s [options]\n"
				"  --rate HZ --latency-ms MS --exit-when-absent --dry-run\n"
				"  --list                 list supported TASCAM USB devices\n"
				"  --pid 0x8021           select by USB product id\n"
				"  --serial STR           select by USB serial\n"
				"  --bus-addr BUS:ADDR    select by topology\n",
				argv[0]);
			return 0;
		default:
			return 1;
		}
	}

	if (list_only)
		return list_devices();

    /* Lock before touching shared memory: a second daemon must not erase live audio. */
    int lock_fd = open("/tmp/org.us144mkii.daemon.lock", O_CREAT | O_RDONLY | O_NOFOLLOW, 0644);
    if (lock_fd < 0 || flock(lock_fd, LOCK_EX | LOCK_NB)) {
        fprintf(stderr, "Another us144 daemon is running, or its lock is inaccessible.\n");
        if (lock_fd >= 0) close(lock_fd);
        return 1;
    }
	open_opts.rate_hz = rate_hz;

	err = create_shm(&shm);
	if (err < 0) {
		fprintf(stderr, "shared memory setup failed (%s, size %zu): %s\n",
			us144_shm_posix_name(), US144_SHM_TOTAL_SIZE, strerror(-err));
		return 1;
	}

	apply_rate_to_shm(shm, rate_hz, latency_ms);

	if (dry_run) {
		us144_shm_or_flags(&shm->flags, US144_SHM_FLAG_PRESENT);
		fprintf(stdout, "dry-run: shm ready rate=%u latency_frames=%u\n", rate_hz,
			shm->latency_frames);
		while (!g_stop)
			usleep(100000);
		munmap(shm, g_shm_map_bytes ? g_shm_map_bytes : US144_SHM_TOTAL_SIZE);
		return 0;
	}

	while (!g_stop) {
		while (!g_stop) {
			open_opts.rate_hz = rate_hz;
			err = us144_usb_engine_open_ex(&eng, &open_opts);
			if (err == 0)
				break;
			fprintf(stderr, "usb_engine_open failed: %d (%s), retry in 2s\n", err,
				us144_usb_engine_open_strerror(err));
			sleep(2);
		}
		if (g_stop || !eng)
			break;

		err = us144_usb_engine_bind_shm(eng, shm);
		if (err < 0) {
			fprintf(stderr, "bind_shm failed: %d\n", err);
			us144_usb_engine_close(eng);
			eng = NULL;
			sleep(2);
			continue;
		}

		fprintf(stderr, "us144mkii: daemon ready (USB + shm, %u Hz, PID 0x%04x %u:%u%s%s)\n",
			rate_hz, us144_usb_engine_product_id(eng), us144_usb_engine_bus(eng),
			us144_usb_engine_address(eng),
			us144_usb_engine_serial(eng)[0] ? " serial=" : "",
			us144_usb_engine_serial(eng));

#ifdef __APPLE__
        enable_usb_realtime();
#endif
		us144_usb_engine_streams_acquire(eng);

		while (!g_stop) {
			uint32_t req;

			us144_usb_engine_service(eng);

			req = us144_shm_load_u32(&shm->requested_sample_rate);
			if (req != 0 && us144_rate_is_supported(req) && req != rate_hz) {
				fprintf(stderr, "us144mkii: in-place rate change %u -> %u Hz\n",
					rate_hz, req);
				err = us144_usb_engine_set_rate(eng, req);
				if (err < 0) {
					fprintf(stderr,
						"us144mkii: in-place retune failed (%s); reopen\n",
						us144_usb_engine_open_strerror(err));
					rate_hz = req;
					apply_rate_to_shm(shm, rate_hz, latency_ms);
					break;
				}
				rate_hz = req;
				apply_rate_to_shm(shm, rate_hz, latency_ms);
				fprintf(stderr, "us144mkii: daemon ready at %u Hz (retuned)\n",
					rate_hz);
				continue;
			}

			if (us144_usb_engine_stalled(eng)) {
				/* The handle is dead (typically after system sleep) but libusb has not
				 * said so, and its transfers may never complete, so closing it in-process
				 * is unsafe. Exit instead: launchd (KeepAlive) starts a fresh daemon,
				 * which waits for the device and reattaches to shared memory. */
				fprintf(stderr, "us144mkii: no audio from device for %d s (USB connection lost, "
					"e.g. after sleep); exiting so launchd restarts the daemon\n",
					US144_USB_STALL_SECONDS);
				if (us144_shm_header_ok(shm))
					us144_shm_and_flags(&shm->flags,
						~(US144_SHM_FLAG_PRESENT | US144_SHM_FLAG_RUNNING |
						  US144_SHM_FLAG_PLL_LOCKED));
				fflush(stderr);
				_exit(75); /* EX_TEMPFAIL */
			}

			if (!us144_usb_engine_device_present(eng)) {
				if (exit_when_absent) {
					fprintf(stderr, "device absent, exiting\n");
					g_stop = 1;
				} else {
					fprintf(stderr, "device absent, will reconnect\n");
				}
				break;
			}
		}

		if (shm && us144_shm_header_ok(shm)) {
			us144_shm_and_flags(&shm->flags,
					   ~(US144_SHM_FLAG_PRESENT | US144_SHM_FLAG_RUNNING |
					     US144_SHM_FLAG_PLL_LOCKED));
		}

		us144_usb_engine_streams_release(eng);
		us144_usb_engine_close(eng);
		eng = NULL;

		if (exit_when_absent)
			break;
	}

	if (shm && us144_shm_header_ok(shm)) {
		us144_shm_and_flags(&shm->flags,
				   ~(US144_SHM_FLAG_PRESENT | US144_SHM_FLAG_RUNNING |
				     US144_SHM_FLAG_PLL_LOCKED));
	}
	munmap(shm, g_shm_map_bytes ? g_shm_map_bytes : US144_SHM_TOTAL_SIZE);
	return 0;
}
