// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#include "compat.h"
#include "play.h"
#include "hosts.h"
#include "pad.h"
#include "psn.h"

#include <chiaki/discovery.h>
#include <chiaki/log.h>
#include <chiaki/opusdecoder.h>
#include <chiaki/session.h>
#include <chiaki/thread.h>

#include <SDL.h>

#include <getopt.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

extern ChiakiLog *ctl_log;

#define HAPTIC_MIN_STRENGTH 100
#define FEEDBACK_TICK_MS 30
#define CONNECT_RETRIES 3

typedef struct play_t
{
	ChiakiSession session;
	HostInfo host;
	Pad pad;

	// set from session threads, consumed on the main thread
	ChiakiMutex mutex;
	bool connected;
	bool quit;
	ChiakiQuitReason quit_reason;
	char quit_reason_str[256];
	bool pin_requested;
	bool pin_incorrect;
	bool pin_auto_sent;
	bool motion_reset;
	bool led_dirty;
	uint8_t led[3];
	uint8_t rumble_left, rumble_right;
	uint64_t haptic_sum_left, haptic_sum_right;
	uint32_t haptic_count;
	double haptic_multiplier;

	// audio: the device is touched from the session thread (frames) and the main thread (reopen)
	bool audio_enabled;
	int volume; // 0..SDL_MIX_MAXVOLUME
	unsigned int latency_ms;
	unsigned int prefill_ms;
	unsigned int buffer_samples;
	char audio_device[256]; // resolved full device name, empty = system default
	ChiakiOpusDecoder opus;
	ChiakiMutex audio_mutex;
	SDL_AudioDeviceID audio_dev;
	uint32_t audio_channels, audio_rate;
	uint32_t audio_bytes_per_ms;
	bool audio_playing;
	bool audio_catching_up;
	bool audio_lost;
	uint32_t audio_retry_at;
	int16_t *mix_buf;
	size_t mix_buf_size;
} Play;

/* ---------- audio ---------- */

static bool contains_ci(const char *hay, const char *needle)
{
	size_t n = strlen(needle);
	for(; *hay; hay++)
		if(strncasecmp(hay, needle, n) == 0)
			return true;
	return false;
}

/**
 * Resolves a configured output device (exact or partial name, e.g. "Focusrite") to SDL's full name.
 * Needs the SDL audio subsystem. Empty input means the system default.
 */
static bool audio_resolve_device(const char *want, char *out, size_t out_size)
{
	out[0] = '\0';
	if(!want || !*want || !strcasecmp(want, "default"))
		return true;
	int n = SDL_GetNumAudioDevices(0);
	for(int i = 0; i < n; i++)
	{
		const char *name = SDL_GetAudioDeviceName(i, 0);
		if(name && !strcmp(name, want))
		{
			snprintf(out, out_size, "%s", name);
			return true;
		}
	}
	for(int i = 0; i < n; i++)
	{
		const char *name = SDL_GetAudioDeviceName(i, 0);
		if(name && contains_ci(name, want))
		{
			snprintf(out, out_size, "%s", name);
			return true;
		}
	}
	return false;
}

static void audio_list_devices(void)
{
	int n = SDL_GetNumAudioDevices(0);
	printf("Audio driver: %s\n", SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "none");
	char *def_name = NULL;
	SDL_AudioSpec def_spec;
	if(SDL_GetDefaultAudioInfo(&def_name, &def_spec, 0) == 0 && def_name)
		printf("System default: %s (%d Hz, %d ch)\n", def_name, def_spec.freq, def_spec.channels);
	for(int i = 0; i < n; i++)
	{
		SDL_AudioSpec spec;
		const char *name = SDL_GetAudioDeviceName(i, 0);
		if(SDL_GetAudioDeviceSpec(i, 0, &spec) == 0)
			printf("  %-50s %6d Hz  %d ch\n", name ? name : "?", spec.freq, spec.channels);
		else
			printf("  %s\n", name ? name : "?");
	}
	if(!n)
		printf("  (no output devices)\n");
	SDL_free(def_name);
}

// call with audio_mutex held
static bool audio_open_locked(Play *p)
{
	if(p->audio_dev)
	{
		SDL_CloseAudioDevice(p->audio_dev);
		p->audio_dev = 0;
	}
	if(!p->audio_rate || !p->audio_channels)
		return false;
	SDL_AudioSpec want = { 0 }, have;
	want.freq = (int)p->audio_rate;
	want.format = AUDIO_S16SYS;
	want.channels = (Uint8)p->audio_channels;
	want.samples = (Uint16)p->buffer_samples;
	want.callback = NULL;
	// no allowed changes: SDL resamples/converts to whatever the interface runs at (e.g. a Focusrite at 44.1 kHz)
	p->audio_dev = SDL_OpenAudioDevice(*p->audio_device ? p->audio_device : NULL, 0, &want, &have, 0);
	if(!p->audio_dev)
	{
		CHIAKI_LOGE(ctl_log, "Can't open audio output %s: %s", *p->audio_device ? p->audio_device : "(default)", SDL_GetError());
		return false;
	}
	p->audio_bytes_per_ms = p->audio_rate * p->audio_channels * sizeof(int16_t) / 1000;
	p->audio_playing = false;
	p->audio_catching_up = false;
	p->audio_lost = false;
	return true;
}

static void audio_settings_cb(uint32_t channels, uint32_t rate, void *user)
{
	Play *p = user;
	chiaki_mutex_lock(&p->audio_mutex);
	p->audio_channels = channels;
	p->audio_rate = rate;
	if(audio_open_locked(p))
		CHIAKI_LOGI(ctl_log, "Audio: %u ch @ %u Hz -> %s (%s)", channels, rate,
			*p->audio_device ? p->audio_device : "system default", SDL_GetCurrentAudioDriver());
	else
		p->audio_lost = true;
	chiaki_mutex_unlock(&p->audio_mutex);
}

static void audio_frame_cb(int16_t *buf, size_t samples_count, void *user)
{
	Play *p = user;
	if(!p->volume)
		return;
	chiaki_mutex_lock(&p->audio_mutex);
	if(!p->audio_dev)
		goto out;
	size_t bytes = samples_count * p->audio_channels * sizeof(int16_t);
	uint32_t queued_ms = SDL_GetQueuedAudioSize(p->audio_dev) / (p->audio_bytes_per_ms ? p->audio_bytes_per_ms : 1);

	// The console's clock and the interface's clock drift apart; when the queue grows past the
	// latency cap, drop whole frames until it is back near the prefill level instead of
	// flushing everything (which is an audible gap).
	if(queued_ms > p->latency_ms)
		p->audio_catching_up = true;
	if(p->audio_catching_up)
	{
		if(queued_ms > p->prefill_ms * 2)
			goto out;
		p->audio_catching_up = false;
	}

	const void *src = buf;
	if(p->volume < SDL_MIX_MAXVOLUME)
	{
		if(p->mix_buf_size < bytes)
		{
			int16_t *n = realloc(p->mix_buf, bytes);
			if(!n)
				goto out;
			p->mix_buf = n;
			p->mix_buf_size = bytes;
		}
		memset(p->mix_buf, 0, bytes);
		SDL_MixAudioFormat((Uint8 *)p->mix_buf, (const Uint8 *)buf, AUDIO_S16SYS, (Uint32)bytes, p->volume);
		src = p->mix_buf;
	}
	SDL_QueueAudio(p->audio_dev, src, (Uint32)bytes);

	// start (or restart after an underrun) only once a small cushion is queued, so jitter doesn't crackle
	if(!p->audio_playing && queued_ms + samples_count * 1000 / (p->audio_rate ? p->audio_rate : 48000) >= p->prefill_ms)
	{
		SDL_PauseAudioDevice(p->audio_dev, 0);
		p->audio_playing = true;
	}
out:
	chiaki_mutex_unlock(&p->audio_mutex);
}

// main thread, every few ms
static void audio_tick(Play *p, uint32_t now)
{
	chiaki_mutex_lock(&p->audio_mutex);
	if(p->audio_dev && p->audio_playing && SDL_GetQueuedAudioSize(p->audio_dev) == 0)
	{
		// underrun: pause so the next frames build the cushion again
		SDL_PauseAudioDevice(p->audio_dev, 1);
		p->audio_playing = false;
	}
	if(p->audio_lost && p->audio_rate && (int32_t)(now - p->audio_retry_at) >= 0)
	{
		p->audio_retry_at = now + 2000;
		if(audio_open_locked(p))
			printf("Audio output back: %s\n", *p->audio_device ? p->audio_device : "system default");
	}
	chiaki_mutex_unlock(&p->audio_mutex);
}

static void audio_device_removed(Play *p, SDL_AudioDeviceID dev)
{
	chiaki_mutex_lock(&p->audio_mutex);
	if(p->audio_dev && dev == p->audio_dev)
	{
		SDL_CloseAudioDevice(p->audio_dev);
		p->audio_dev = 0;
		p->audio_lost = true;
		p->audio_retry_at = SDL_GetTicks() + 1000;
		printf("Audio output disconnected; retrying every 2 s...\n");
	}
	chiaki_mutex_unlock(&p->audio_mutex);
}

/* ---------- haptics -> rumble ---------- */

static void haptics_frame_cb(uint8_t *buf, size_t buf_size, void *user)
{
	Play *p = user;
	const size_t sample_size = 2 * sizeof(int16_t);
	if(p->pad.settings.haptics_rumble == HAPTICS_RUMBLE_OFF || buf_size == 0 || buf_size % sample_size)
		return;
	size_t n = buf_size / sample_size;
	uint32_t suml = 0, sumr = 0;
	for(size_t i = 0; i < n; i++)
	{
		int16_t l, r;
		memcpy(&l, buf + i * sample_size, sizeof(int16_t));
		memcpy(&r, buf + i * sample_size + sizeof(int16_t), sizeof(int16_t));
		suml += (uint32_t)abs(l) * 2;
		sumr += (uint32_t)abs(r) * 2;
	}
	uint32_t left = suml / n, right = sumr / n;
	left = left > HAPTIC_MIN_STRENGTH ? left : 0;
	right = right > HAPTIC_MIN_STRENGTH ? right : 0;
	switch(p->pad.settings.haptics_rumble)
	{
		case HAPTICS_RUMBLE_WEAK: left /= 2; right /= 2; break;
		case HAPTICS_RUMBLE_STRONG: left *= 2; right *= 2; break;
		default: break;
	}
	chiaki_mutex_lock(&p->mutex);
	p->haptic_sum_left += left > UINT16_MAX ? UINT16_MAX : left;
	p->haptic_sum_right += right > UINT16_MAX ? UINT16_MAX : right;
	p->haptic_count++;
	chiaki_mutex_unlock(&p->mutex);
}

/* ---------- session events ---------- */

static void event_cb(ChiakiEvent *event, void *user)
{
	Play *p = user;
	chiaki_mutex_lock(&p->mutex);
	switch(event->type)
	{
		case CHIAKI_EVENT_CONNECTED:
			p->connected = true;
			break;
		case CHIAKI_EVENT_QUIT:
			p->quit = true;
			p->quit_reason = event->quit.reason;
			snprintf(p->quit_reason_str, sizeof(p->quit_reason_str), "%s", event->quit.reason_str ? event->quit.reason_str : "");
			break;
		case CHIAKI_EVENT_LOGIN_PIN_REQUEST:
			if(*p->host.login_pin && !event->login_pin_request.pin_incorrect && !p->pin_auto_sent)
			{
				p->pin_auto_sent = true;
				chiaki_mutex_unlock(&p->mutex);
				chiaki_session_set_login_pin(&p->session, (const uint8_t *)p->host.login_pin, strlen(p->host.login_pin));
				return;
			}
			p->pin_requested = true;
			p->pin_incorrect = event->login_pin_request.pin_incorrect;
			break;
		case CHIAKI_EVENT_RUMBLE:
			p->rumble_left = event->rumble.left;
			p->rumble_right = event->rumble.right;
			break;
		case CHIAKI_EVENT_LED_COLOR:
			memcpy(p->led, event->led_state, 3);
			p->led_dirty = true;
			break;
		case CHIAKI_EVENT_MOTION_RESET:
			p->motion_reset = true;
			break;
		case CHIAKI_EVENT_HAPTIC_INTENSITY:
			switch(event->intensity)
			{
				case Off: p->haptic_multiplier = 0; break;
				case Weak: p->haptic_multiplier = 0.33; break;
				case Medium: p->haptic_multiplier = 0.66; break;
				default: p->haptic_multiplier = 1.0; break;
			}
			break;
		case CHIAKI_EVENT_NICKNAME_RECEIVED:
			CHIAKI_LOGI(ctl_log, "Console: %s", event->server_nickname);
			break;
		default:
			break;
	}
	chiaki_mutex_unlock(&p->mutex);
}

/* ---------- wake + wait ---------- */

typedef struct wait_ready_t
{
	atomic_int state;
} WaitReady;

static void wait_ready_cb(ChiakiDiscoveryHost *host, void *user)
{
	WaitReady *w = user;
	atomic_store(&w->state, host->state);
}

static ChiakiDiscoveryHostState probe(const HostInfo *host)
{
	WaitReady w;
	atomic_init(&w.state, CHIAKI_DISCOVERY_HOST_STATE_UNKNOWN);
	struct addrinfo hints = { 0 }, *res;
	hints.ai_socktype = SOCK_DGRAM;
	hints.ai_family = AF_INET;
	if(getaddrinfo(host->address, NULL, &hints, &res) != 0)
		return CHIAKI_DISCOVERY_HOST_STATE_UNKNOWN;
	struct sockaddr_in addr;
	memcpy(&addr, res->ai_addr, sizeof(addr));
	freeaddrinfo(res);
	addr.sin_port = htons(host->ps5 ? CHIAKI_DISCOVERY_PORT_PS5 : CHIAKI_DISCOVERY_PORT_PS4);

	ChiakiDiscovery discovery;
	if(chiaki_discovery_init(&discovery, ctl_log, AF_INET) != CHIAKI_ERR_SUCCESS)
		return CHIAKI_DISCOVERY_HOST_STATE_UNKNOWN;
	ChiakiDiscoveryThread thread;
	if(chiaki_discovery_thread_start(&thread, &discovery, wait_ready_cb, &w) != CHIAKI_ERR_SUCCESS)
	{
		chiaki_discovery_fini(&discovery);
		return CHIAKI_DISCOVERY_HOST_STATE_UNKNOWN;
	}
	ChiakiDiscoveryPacket packet = { 0 };
	packet.cmd = CHIAKI_DISCOVERY_CMD_SRCH;
	packet.protocol_version = host->ps5 ? CHIAKI_DISCOVERY_PROTOCOL_VERSION_PS5 : CHIAKI_DISCOVERY_PROTOCOL_VERSION_PS4;
	chiaki_discovery_send(&discovery, &packet, (struct sockaddr *)&addr, sizeof(addr));
	for(int i = 0; i < 30 && atomic_load(&w.state) == CHIAKI_DISCOVERY_HOST_STATE_UNKNOWN; i++)
		compat_sleep_ms(50);
	chiaki_discovery_thread_stop(&thread);
	chiaki_discovery_fini(&discovery);
	return (ChiakiDiscoveryHostState)atomic_load(&w.state);
}

static bool wake_and_wait(const HostInfo *host)
{
	ChiakiDiscoveryHostState st = probe(host);
	if(st == CHIAKI_DISCOVERY_HOST_STATE_READY)
		return true;
	printf("Waking %s...\n", host->name);
	fflush(stdout);
	if(chiaki_discovery_wakeup(ctl_log, NULL, host->address, host_wakeup_credential(host), host->ps5) != CHIAKI_ERR_SUCCESS)
		return false;
	for(int i = 0; i < 40; i++)
	{
		compat_sleep_ms(1000);
		if(probe(host) == CHIAKI_DISCOVERY_HOST_STATE_READY)
		{
			compat_sleep_ms(2000);
			return true;
		}
	}
	fprintf(stderr, "Console did not come out of rest mode within 40 s.\n");
	return false;
}

/* ---------- session lifecycle ---------- */

static bool session_start(Play *p, Cfg *state, bool dualsense)
{
	ChiakiConnectInfo ci;
	memset(&ci, 0, sizeof(ci));
	ci.ps5 = p->host.ps5;
	ci.host = p->host.address;
	memcpy(ci.regist_key, p->host.regist_key, sizeof(ci.regist_key));
	memcpy(ci.morning, p->host.rp_key, sizeof(ci.morning));
	chiaki_connect_video_profile_preset(&ci.video_profile, CHIAKI_VIDEO_RESOLUTION_PRESET_360p, CHIAKI_VIDEO_FPS_PRESET_30);
	ci.video_profile_auto_downgrade = true;
	ci.audio_video_disabled = p->audio_enabled ? CHIAKI_VIDEO_DISABLED : CHIAKI_AUDIO_VIDEO_DISABLED;
	ci.enable_keyboard = false;
	ci.enable_dualsense = dualsense;
	ci.auto_regist = false;
	ci.packet_loss_max = 0.05;
	ci.enable_idr_on_fec_failure = false;
	psn_account_id_resolve(state, NULL, ci.psn_account_id);

	ChiakiErrorCode err = chiaki_session_init(&p->session, &ci, ctl_log);
	if(err != CHIAKI_ERR_SUCCESS)
	{
		fprintf(stderr, "Session init failed: %s\n", chiaki_error_string(err));
		return false;
	}
	chiaki_session_set_event_cb(&p->session, event_cb, p);

	if(p->audio_enabled)
	{
		ChiakiAudioSink sink;
		chiaki_opus_decoder_get_sink(&p->opus, &sink);
		chiaki_session_set_audio_sink(&p->session, &sink);
	}
	ChiakiAudioSink haptics = { 0 };
	haptics.user = p;
	haptics.frame_cb = haptics_frame_cb;
	chiaki_session_set_haptics_sink(&p->session, &haptics);

	chiaki_mutex_lock(&p->mutex);
	p->connected = p->quit = p->pin_requested = p->pin_auto_sent = false;
	p->quit_reason = CHIAKI_QUIT_REASON_NONE;
	chiaki_mutex_unlock(&p->mutex);

	err = chiaki_session_start(&p->session);
	if(err != CHIAKI_ERR_SUCCESS)
	{
		fprintf(stderr, "Session start failed: %s\n", chiaki_error_string(err));
		chiaki_session_fini(&p->session);
		return false;
	}
	return true;
}

static void session_end(Play *p)
{
	chiaki_session_stop(&p->session);
	chiaki_session_join(&p->session);
	chiaki_session_fini(&p->session);
}

static void prompt_login_pin(Play *p, bool incorrect)
{
	printf("%sConsole asks for its Remote Play login PIN: ", incorrect ? "Wrong PIN. " : "");
	fflush(stdout);
	char line[32];
	if(!fgets(line, sizeof(line), stdin))
		return;
	line[strcspn(line, "\r\n")] = '\0';
	chiaki_session_set_login_pin(&p->session, (const uint8_t *)line, strlen(line));
}

static void play_usage(void)
{
	printf(
		"Usage: chiaki-ctl play [--host NAME|IP] [options]\n"
		"\n"
		"Connects to a registered console and forwards the controller as a DualSense.\n"
		"Video is never streamed. Game audio plays on this computer unless --no-audio.\n"
		"\n"
		"  --host NAME|IP     Registered console (default: the only one)\n"
		"  --wake             Wake the console from rest mode first\n"
		"  --no-audio         Controller only, no game audio\n"
		"  --volume N         Audio volume 0-100 (default 100)\n"
		"  --audio-device S   Output device, full or partial name, e.g. Focusrite\n"
		"                     (default: system default; see: chiaki-ctl audio-devices)\n"
		"  --controller S     Controller index or name (see: chiaki-ctl controllers)\n"
		"  --no-dualsense     Present as a DualShock 4 instead of a DualSense\n"
		"  --verbose          Protocol logging\n"
		"\n"
		"Every [controls]/[remap] setting can be changed in the config; see: chiaki-ctl config\n"
		"End the session with Ctrl+C (or the quit_combo from the config).\n");
}

int cmd_play(Cfg *cfg, Cfg *state, int argc, char *argv[])
{
	static struct option opts[] = {
		{ "host", required_argument, NULL, 'H' },
		{ "wake", no_argument, NULL, 'w' },
		{ "no-audio", no_argument, NULL, 'A' },
		{ "volume", required_argument, NULL, 'V' },
		{ "audio-device", required_argument, NULL, 'D' },
		{ "controller", required_argument, NULL, 'c' },
		{ "no-dualsense", no_argument, NULL, 'S' },
		{ "verbose", no_argument, NULL, 'v' },
		{ "help", no_argument, NULL, 'h' },
		{ 0 }
	};
	const char *sel = NULL, *controller = NULL, *audio_device = NULL;
	bool wake = cfg_get_bool(cfg, "session", "wake", false);
	bool audio = cfg_get_bool(cfg, "audio", "enabled", true);
	bool dualsense = cfg_get_bool(cfg, "session", "dualsense", true);
	double volume = cfg_get_double(cfg, "audio", "volume", 100);
	int c;
	optind = 1;
	while((c = getopt_long(argc, argv, "H:wAV:D:c:Svh", opts, NULL)) != -1)
	{
		switch(c)
		{
			case 'H': sel = optarg; break;
			case 'w': wake = true; break;
			case 'A': audio = false; break;
			case 'V': volume = atof(optarg); break;
			case 'D': audio_device = optarg; break;
			case 'c': controller = optarg; break;
			case 'S': dualsense = false; break;
			case 'v': ctl_log->level_mask = CHIAKI_LOG_ALL; break;
			case 'h': play_usage(); return 0;
			default: play_usage(); return 1;
		}
	}

	Play *p = calloc(1, sizeof(Play));
	if(!p)
		return 1;
	int ret = 1;
	bool opus_ready = false;
	chiaki_mutex_init(&p->mutex, false);
	chiaki_mutex_init(&p->audio_mutex, false);
	p->haptic_multiplier = 1.0;
	if(!host_resolve(state, sel, &p->host))
		goto out;

	PadSettings ps;
	pad_settings_defaults(&ps);
	if(!pad_settings_load(&ps, cfg))
		goto out;
	if(controller)
		snprintf(ps.controller, sizeof(ps.controller), "%s", controller);
	pad_init(&p->pad, &ps);

	p->audio_enabled = audio;
	p->volume = (int)lround(fmax(0, fmin(100, volume)) / 100.0 * SDL_MIX_MAXVOLUME);
	p->latency_ms = (unsigned int)fmax(20, cfg_get_double(cfg, "audio", "latency_ms", 100));
	p->prefill_ms = (unsigned int)fmax(0, fmin(p->latency_ms / 2, cfg_get_double(cfg, "audio", "prefill_ms", 30)));
	p->buffer_samples = (unsigned int)fmax(64, fmin(4096, cfg_get_double(cfg, "audio", "buffer_samples", 480)));
	const char *driver = cfg_get(cfg, "audio", "driver", "");
	if(audio && *driver)
		SDL_SetHint(SDL_HINT_AUDIODRIVER, driver);

	if(SDL_Init(SDL_INIT_GAMECONTROLLER | (audio ? SDL_INIT_AUDIO : 0)) < 0)
	{
		fprintf(stderr, "SDL init failed: %s\n", SDL_GetError());
		goto out;
	}
	if(audio)
	{
		const char *want = audio_device ? audio_device : cfg_get(cfg, "audio", "device", "");
		if(!audio_resolve_device(want, p->audio_device, sizeof(p->audio_device)))
		{
			fprintf(stderr, "No audio output matches \"%s\". Available:\n", want);
			audio_list_devices();
			goto out_sdl;
		}
		printf("Audio output: %s via %s\n", *p->audio_device ? p->audio_device : "system default", SDL_GetCurrentAudioDriver());
		chiaki_opus_decoder_init(&p->opus, ctl_log);
		opus_ready = true;
		chiaki_opus_decoder_set_cb(&p->opus, audio_settings_cb, audio_frame_cb, p);
	}

	if(!pad_try_open(&p->pad, true))
		printf("Waiting for a controller (pair the DualShock 4 or plug it in)...\n");

	if(wake && !wake_and_wait(&p->host))
		goto out_sdl;

	int attempts = 0;
	bool running = true;
	bool user_quit = false;
	while(running)
	{
		printf("Connecting to %s (%s)...\n", p->host.name, p->host.address);
		fflush(stdout);
		if(!session_start(p, state, dualsense))
			goto out_sdl;

		ChiakiControllerState last;
		chiaki_controller_state_set_idle(&last);
		bool announced = false;
		bool feedback_active = false;
		uint32_t next_tick = SDL_GetTicks();
		bool session_over = false;
		while(!session_over)
		{
			SDL_Event ev;
			bool changed = false;
			if(SDL_WaitEventTimeout(&ev, 4))
			{
				do
				{
					switch(ev.type)
					{
						case SDL_QUIT:
							user_quit = true;
							break;
						case SDL_CONTROLLERDEVICEADDED:
							if(!p->pad.gc && pad_try_open(&p->pad, true))
								changed = true;
							break;
						case SDL_AUDIODEVICEREMOVED:
							if(!ev.adevice.iscapture)
								audio_device_removed(p, ev.adevice.which);
							break;
						case SDL_CONTROLLERDEVICEREMOVED:
							if(ev.cdevice.which == p->pad.instance_id)
							{
								pad_close(&p->pad);
								printf("Controller disconnected; waiting for it to come back...\n");
								fflush(stdout);
								pad_try_open(&p->pad, true);
								changed = true;
							}
							break;
						default:
							if(pad_handle_event(&p->pad, &ev))
								changed = true;
							break;
					}
				} while(SDL_PollEvent(&ev));
			}

			if(user_quit || pad_quit_combo_held(&p->pad))
			{
				user_quit = true;
				break;
			}

			chiaki_mutex_lock(&p->mutex);
			bool connected = p->connected, quit = p->quit, pin_req = p->pin_requested, pin_bad = p->pin_incorrect;
			bool motion_reset = p->motion_reset, led_dirty = p->led_dirty;
			uint8_t led[3];
			memcpy(led, p->led, 3);
			p->pin_requested = p->motion_reset = p->led_dirty = false;
			chiaki_mutex_unlock(&p->mutex);

			if(quit)
			{
				session_over = true;
				break;
			}
			if(pin_req)
				prompt_login_pin(p, pin_bad);
			if(connected && !announced)
			{
				announced = true;
				attempts = 0;
				printf("Connected. %s is now a %s on %s%s. Ctrl+C to quit.\n",
					p->pad.gc ? SDL_GameControllerName(p->pad.gc) : "The controller",
					dualsense ? "DualSense" : "DualShock 4", p->host.name,
					audio ? ", game audio on" : "");
				fflush(stdout);
				changed = true;
			}
			if(motion_reset)
			{
				pad_reset_motion(&p->pad);
				changed = true;
			}
			if(led_dirty)
				pad_set_led(&p->pad, led[0], led[1], led[2]);

			if(changed && connected)
			{
				ChiakiControllerState st;
				pad_build_state(&p->pad, &st);
				if(!chiaki_controller_state_equals(&st, &last))
				{
					chiaki_session_set_controller_state(&p->session, &st);
					last = st;
				}
			}

			uint32_t now = SDL_GetTicks();
			if(audio)
				audio_tick(p, now);
			if((int32_t)(now - next_tick) >= 0)
			{
				next_tick = now + FEEDBACK_TICK_MS;
				chiaki_mutex_lock(&p->mutex);
				uint32_t hl = p->haptic_count ? (uint32_t)(p->haptic_sum_left / p->haptic_count) : 0;
				uint32_t hr = p->haptic_count ? (uint32_t)(p->haptic_sum_right / p->haptic_count) : 0;
				p->haptic_sum_left = p->haptic_sum_right = 0;
				p->haptic_count = 0;
				double mult = p->haptic_multiplier;
				uint32_t rl = (uint32_t)p->rumble_left << 8, rr = (uint32_t)p->rumble_right << 8;
				chiaki_mutex_unlock(&p->mutex);
				// haptic audio drives both motors; the heavy motor follows the stronger channel
				uint32_t low = (uint32_t)(fmax(rl, fmax(hl, hr)) * mult);
				uint32_t high = (uint32_t)(fmax(rr, fmax(hl, hr)) * mult);
				low = low > UINT16_MAX ? UINT16_MAX : low;
				high = high > UINT16_MAX ? UINT16_MAX : high;
				if(low || high)
				{
					pad_rumble(&p->pad, (uint16_t)low, (uint16_t)high, FEEDBACK_TICK_MS * 3);
					feedback_active = true;
				}
				else if(feedback_active)
				{
					pad_rumble(&p->pad, 0, 0, 0);
					feedback_active = false;
				}
			}
		}

		if(user_quit)
		{
			printf("\nDisconnecting...\n");
			session_end(p);
			ret = 0;
			break;
		}

		chiaki_mutex_lock(&p->mutex);
		bool was_connected = p->connected;
		ChiakiQuitReason reason = p->quit_reason;
		char reason_str[256];
		snprintf(reason_str, sizeof(reason_str), "%s", p->quit_reason_str);
		chiaki_mutex_unlock(&p->mutex);
		session_end(p);
		pad_rumble(&p->pad, 0, 0, 0);

		if(!chiaki_quit_reason_is_error(reason))
		{
			printf("Session ended: %s\n", chiaki_quit_reason_string(reason));
			ret = 0;
			running = false;
		}
		else if(!was_connected && ++attempts < CONNECT_RETRIES && reason != CHIAKI_QUIT_REASON_SESSION_REQUEST_RP_IN_USE)
		{
			fprintf(stderr, "Connect failed (%s), retrying...\n", chiaki_quit_reason_string(reason));
			compat_sleep_ms(2000);
		}
		else
		{
			fprintf(stderr, "Session ended: %s%s%s\n", chiaki_quit_reason_string(reason), *reason_str ? " - " : "", reason_str);
			if(reason == CHIAKI_QUIT_REASON_SESSION_REQUEST_RP_IN_USE)
				fprintf(stderr, "Another Remote Play client is connected to the console.\n");
			running = false;
		}
	}

out_sdl:
	pad_close(&p->pad);
	chiaki_mutex_lock(&p->audio_mutex);
	if(p->audio_dev)
		SDL_CloseAudioDevice(p->audio_dev);
	p->audio_dev = 0;
	chiaki_mutex_unlock(&p->audio_mutex);
	if(opus_ready)
		chiaki_opus_decoder_fini(&p->opus);
	SDL_Quit();
out:
	free(p->mix_buf);
	chiaki_mutex_fini(&p->audio_mutex);
	chiaki_mutex_fini(&p->mutex);
	free(p);
	return ret;
}

/* ---------- controllers: list + live input test ---------- */

int cmd_controllers(Cfg *cfg, int argc, char *argv[])
{
	bool test = argc > 1 && strcmp(argv[1], "test") == 0;
	if(SDL_Init(SDL_INIT_GAMECONTROLLER) < 0)
	{
		fprintf(stderr, "SDL init failed: %s\n", SDL_GetError());
		return 1;
	}
	// controllers show up a moment after init
	uint32_t until = SDL_GetTicks() + 500;
	SDL_Event ev;
	while(SDL_GetTicks() < until)
		SDL_WaitEventTimeout(&ev, 50);
	if(!test)
	{
		pad_list_controllers();
		printf("\nTry the mapping live with: chiaki-ctl controllers test\n");
		SDL_Quit();
		return 0;
	}

	PadSettings ps;
	pad_settings_defaults(&ps);
	if(!pad_settings_load(&ps, cfg))
	{
		SDL_Quit();
		return 1;
	}
	if(argc > 2)
		snprintf(ps.controller, sizeof(ps.controller), "%s", argv[2]);
	Pad pad;
	pad_init(&pad, &ps);
	if(!pad_try_open(&pad, true))
	{
		pad_list_controllers();
		SDL_Quit();
		return 1;
	}
	printf("Showing what the console would receive (after deadzones and remaps). Ctrl+C to stop.\n");
	bool quit = false;
	uint32_t last_print = 0;
	while(!quit)
	{
		bool changed = false;
		if(SDL_WaitEventTimeout(&ev, 20))
		{
			do
			{
				if(ev.type == SDL_QUIT)
					quit = true;
				else if(pad_handle_event(&pad, &ev))
					changed = true;
			} while(SDL_PollEvent(&ev));
		}
		uint32_t now = SDL_GetTicks();
		if(!changed || now - last_print < 50)
			continue;
		last_print = now;
		ChiakiControllerState st;
		pad_build_state(&pad, &st);
		char btns[256] = "";
		for(int i = 0; i < 16; i++)
		{
			if(st.buttons & (1u << i))
			{
				strncat(btns, pad_input_name(i), sizeof(btns) - strlen(btns) - 2);
				strncat(btns, " ", sizeof(btns) - strlen(btns) - 1);
			}
		}
		printf("\rL(%6d,%6d) R(%6d,%6d) L2 %3u R2 %3u gyro(%5.2f,%5.2f,%5.2f) touch %s  %-40s",
			st.left_x, st.left_y, st.right_x, st.right_y, st.l2_state, st.r2_state,
			st.gyro_x, st.gyro_y, st.gyro_z,
			st.touches[0].id >= 0 ? "yes" : "no ", btns);
		fflush(stdout);
		if(pad_quit_combo_held(&pad))
			quit = true;
	}
	printf("\n");
	pad_close(&pad);
	SDL_Quit();
	return 0;
}

int cmd_audio_devices(Cfg *cfg, int argc, char *argv[])
{
	const char *driver = cfg_get(cfg, "audio", "driver", "");
	if(*driver)
		SDL_SetHint(SDL_HINT_AUDIODRIVER, driver);
	if(SDL_Init(SDL_INIT_AUDIO) < 0)
	{
		fprintf(stderr, "SDL audio init failed: %s\n", SDL_GetError());
		return 1;
	}
	audio_list_devices();
	char resolved[256];
	const char *want = cfg_get(cfg, "audio", "device", "");
	if(*want)
	{
		if(audio_resolve_device(want, resolved, sizeof(resolved)))
			printf("\nconfig.ini device = %s  ->  %s\n", want, resolved);
		else
			printf("\nconfig.ini device = %s  ->  NO MATCH\n", want);
	}
	printf("\nSet [audio] device = <part of a name above> in config.ini, or pass --audio-device.\n");
	SDL_Quit();
	return 0;
}
