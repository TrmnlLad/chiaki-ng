// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#include "compat.h"
#include "config.h"
#include "hosts.h"
#include "play.h"
#include "psn.h"

#include <chiaki/common.h>
#include <chiaki/log.h>

#include <SDL.h>

#include <stdio.h>
#include <string.h>

static ChiakiLog log_storage;
ChiakiLog *ctl_log = &log_storage;

static const char config_template[] =
	"# chiaki-ctl settings. Command-line flags override these.\n"
	"\n"
	"[session]\n"
	"# Present the controller to the console as a DualSense (PS5) instead of a DualShock 4\n"
	"dualsense = true\n"
	"# Wake the console from rest mode before connecting\n"
	"wake = false\n"
	"\n"
	"[audio]\n"
	"# Play the console's game audio on this computer (video is never streamed)\n"
	"enabled = true\n"
	"volume = 100\n"
	"# Output device: full or partial name from 'chiaki-ctl audio-devices', e.g. Focusrite.\n"
	"# Empty = system default (follows Windows' default device).\n"
	"device =\n"
	"# Audio backend, empty = best available (Windows: wasapi, directsound; Linux/WSL: pulseaudio, pipewire, alsa)\n"
	"driver =\n"
	"# Cushion queued before playback starts/resumes; raise if you hear crackles\n"
	"prefill_ms = 30\n"
	"# Max queued audio; beyond this, frames are dropped to catch back up\n"
	"latency_ms = 100\n"
	"# Device buffer in samples (480 = 10 ms at 48 kHz); raise if crackling on a busy machine\n"
	"buffer_samples = 480\n"
	"\n"
	"[controls]\n"
	"# Controller index or part of its name (see: chiaki-ctl controllers); empty = first found\n"
	"controller =\n"
	"# Radial stick deadzones, 0-0.9\n"
	"deadzone_left = 0.05\n"
	"deadzone_right = 0.05\n"
	"# Stick tilt that already counts as full, 0.5-1.0\n"
	"outer_deadzone = 1.0\n"
	"# Output multiplier, 0.1-3.0\n"
	"sensitivity_left = 1.0\n"
	"sensitivity_right = 1.0\n"
	"# Response curve exponent: 1 = linear, >1 = finer aim near center\n"
	"curve_left = 1.0\n"
	"curve_right = 1.0\n"
	"invert_left_x = false\n"
	"invert_left_y = false\n"
	"invert_right_x = false\n"
	"invert_right_y = false\n"
	"swap_sticks = false\n"
	"# L2/R2: ignore presses below this, 0-0.9; digital = full press or nothing\n"
	"trigger_deadzone = 0.0\n"
	"digital_triggers = false\n"
	"# Motion controls and touchpad passthrough\n"
	"gyro = true\n"
	"touchpad = true\n"
	"# Rumble from the console, 0-3x strength\n"
	"rumble = true\n"
	"rumble_strength = 1.0\n"
	"# Turn DualSense haptics into DualShock 4 rumble: off, weak, normal, strong\n"
	"haptics_rumble = normal\n"
	"# Let games set the lightbar color\n"
	"lightbar = true\n"
	"# Buttons held together that press PS (useful if macOS grabs the PS button), e.g. l3+r3\n"
	"ps_combo = none\n"
	"# Buttons held together that end the session, e.g. ps+options\n"
	"quit_combo = none\n"
	"\n"
	"[remap]\n"
	"# physical = sent to console. Names: cross circle square triangle l1 r1 l2 r2 l3 r3\n"
	"# options share touchpad ps dpad_up dpad_down dpad_left dpad_right none\n"
	"# cross = circle\n"
	"# circle = cross\n";

static int cmd_config(Cfg *settings, Cfg *state, int argc, char *argv[])
{
	bool init = argc > 1 && strcmp(argv[1], "--init") == 0;
	bool exists = compat_file_exists(settings->path);
	if(init)
	{
		if(exists)
		{
			fprintf(stderr, "%s already exists; edit it directly.\n", settings->path);
			return 1;
		}
		cfg_mkdirs_for(settings->path);
		FILE *f = fopen(settings->path, "w");
		if(!f)
		{
			fprintf(stderr, "Can't write %s\n", settings->path);
			return 1;
		}
		fputs(config_template, f);
		fclose(f);
		printf("Wrote %s\n", settings->path);
		return 0;
	}
	printf("Settings: %s%s\n", settings->path, exists ? "" : " (not created yet; 'chiaki-ctl config --init' writes one with every setting explained)");
	printf("Consoles and keys: %s\n\n", state->path);
	if(!exists)
		fputs(config_template, stdout);
	else
		for(size_t i = 0; i < settings->count; i++)
			printf("[%s] %s = %s\n", settings->entries[i].section, settings->entries[i].key, settings->entries[i].value);
	return 0;
}

static void usage(void)
{
	printf(
		"chiaki-ctl - use a controller on this computer as a PS5/PS4 controller over Remote Play.\n"
		"No video is streamed; game audio is optional.\n"
		"\n"
		"Usage: chiaki-ctl [-v] [--config PATH] <command> [options]\n"
		"Files live in ~/.config/chiaki-ctl (config.ini = settings, hosts.ini = consoles/keys).\n"
		"\n"
		"Setup (once):\n"
		"  login          Sign in to PSN to get your account id\n"
		"  discover       Find consoles on the network\n"
		"  register       Pair with a console using its 8-digit code\n"
		"\n"
		"Use:\n"
		"  play           Connect and forward the controller (+ audio)\n"
		"  wake           Wake a console from rest mode\n"
		"  controllers    List controllers; 'controllers test' shows live mapped input\n"
		"  audio-devices  List audio outputs (pick one with [audio] device = ...)\n"
		"\n"
		"Manage:\n"
		"  hosts          List registered consoles\n"
		"  forget NAME    Remove a registered console\n"
		"  config         Show settings; 'config --init' writes an annotated config file\n"
		"\n"
		"Run 'chiaki-ctl <command> --help' for options.\n");
}

int main(int argc, char *argv[])
{
	SDL_SetMainReady();
	compat_console_init();
	chiaki_log_init(ctl_log, CHIAKI_LOG_INFO | CHIAKI_LOG_WARNING | CHIAKI_LOG_ERROR, chiaki_log_cb_print, NULL);

	const char *config_path = NULL;
	int i = 1;
	for(; i < argc; i++)
	{
		if(!strcmp(argv[i], "-v") || !strcmp(argv[i], "--verbose"))
			ctl_log->level_mask = CHIAKI_LOG_ALL;
		else if(!strcmp(argv[i], "--config") && i + 1 < argc)
			config_path = argv[++i];
		else if(!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help"))
		{
			usage();
			return 0;
		}
		else
			break;
	}
	if(i >= argc)
	{
		usage();
		return 1;
	}
	const char *cmd = argv[i];
	int sub_argc = argc - i;
	char **sub_argv = argv + i;

	ChiakiErrorCode err = chiaki_lib_init();
	if(err != CHIAKI_ERR_SUCCESS)
	{
		fprintf(stderr, "Chiaki lib init failed: %s\n", chiaki_error_string(err));
		return 1;
	}

	Cfg settings, state;
	if(!cfg_load(&settings, config_path ? config_path : cfg_path("config.ini")))
	{
		fprintf(stderr, "Can't read %s\n", settings.path);
		return 1;
	}
	if(!cfg_load(&state, cfg_path("hosts.ini")))
	{
		fprintf(stderr, "Can't read %s\n", state.path);
		return 1;
	}

	// a terminal app has no window, so controller input must not depend on focus
	SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
	// DualShock 4 over Bluetooth only reports gyro/touchpad and accepts rumble in enhanced mode
	SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS4_RUMBLE, "1");

	int r;
	if(!strcmp(cmd, "login"))
		r = cmd_login(&state, sub_argc, sub_argv);
	else if(!strcmp(cmd, "discover"))
		r = cmd_discover(&state, sub_argc, sub_argv);
	else if(!strcmp(cmd, "register"))
		r = cmd_register(&state, sub_argc, sub_argv);
	else if(!strcmp(cmd, "play"))
		r = cmd_play(&settings, &state, sub_argc, sub_argv);
	else if(!strcmp(cmd, "wake"))
		r = cmd_wake(&state, sub_argc, sub_argv);
	else if(!strcmp(cmd, "controllers"))
		r = cmd_controllers(&settings, sub_argc, sub_argv);
	else if(!strcmp(cmd, "audio-devices"))
		r = cmd_audio_devices(&settings, sub_argc, sub_argv);
	else if(!strcmp(cmd, "hosts"))
		r = cmd_hosts(&state, sub_argc, sub_argv);
	else if(!strcmp(cmd, "forget"))
		r = cmd_forget(&state, sub_argc, sub_argv);
	else if(!strcmp(cmd, "config"))
		r = cmd_config(&settings, &state, sub_argc, sub_argv);
	else
	{
		fprintf(stderr, "Unknown command \"%s\".\n\n", cmd);
		usage();
		r = 1;
	}
	cfg_free(&settings);
	cfg_free(&state);
	return r;
}
