// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#ifndef CHIAKI_CTL_PAD_H
#define CHIAKI_CTL_PAD_H

#include "config.h"

#include <chiaki/controller.h>
#include <chiaki/orientation.h>

#include <SDL.h>

#include <stdbool.h>
#include <stdint.h>

// Inputs 0..15 are the ChiakiControllerButton bits in order, then the two analog triggers.
#define PAD_INPUT_L2 16
#define PAD_INPUT_R2 17
#define PAD_INPUT_COUNT 18
#define PAD_INPUT_NONE -1

typedef enum {
	HAPTICS_RUMBLE_OFF,
	HAPTICS_RUMBLE_WEAK,
	HAPTICS_RUMBLE_NORMAL,
	HAPTICS_RUMBLE_STRONG
} HapticsRumble;

typedef struct pad_settings_t
{
	char controller[128]; // index or name substring, empty = first
	double deadzone_left, deadzone_right;
	double outer_deadzone; // stick magnitude treated as full tilt
	double sensitivity_left, sensitivity_right;
	double curve_left, curve_right; // response exponent, 1 = linear
	bool invert_left_x, invert_left_y, invert_right_x, invert_right_y;
	bool swap_sticks;
	double trigger_deadzone;
	bool digital_triggers;
	bool gyro;
	bool touchpad;
	bool rumble;
	double rumble_strength;
	HapticsRumble haptics_rumble;
	bool lightbar;
	int map[PAD_INPUT_COUNT]; // physical input -> console input
	uint32_t ps_combo; // physical button mask that also presses PS
	uint32_t quit_combo; // physical button mask that ends the session
} PadSettings;

void pad_settings_defaults(PadSettings *s);
/**
 * Loads [controls] and [remap] from the config. Prints problems to stderr.
 * @return false if something in the config is invalid
 */
bool pad_settings_load(PadSettings *s, Cfg *cfg);
bool pad_parse_combo(const char *str, uint32_t *mask);
int pad_input_from_name(const char *name);
const char *pad_input_name(int input);

typedef struct pad_touch_t
{
	bool active;
	int8_t chiaki_id;
} PadTouch;

typedef struct pad_t
{
	PadSettings settings;
	SDL_GameController *gc;
	SDL_JoystickID instance_id;

	uint32_t buttons; // physical, ChiakiControllerButton bits
	int16_t axis[SDL_CONTROLLER_AXIS_MAX];

	PadTouch touch[2][2]; // [touchpad][finger]
	ChiakiControllerState touch_state; // only touches are used

	ChiakiOrientationTracker orient;
	ChiakiAccelNewZero accel_zero;
	ChiakiAccelNewZero real_accel;
	float gyro[3], accel[3];
	uint32_t last_motion_us;
	bool has_motion;
} Pad;

void pad_init(Pad *pad, const PadSettings *settings);
/**
 * Opens the configured controller if none is open.
 * @return true if a controller is open afterwards
 */
bool pad_try_open(Pad *pad, bool announce);
void pad_close(Pad *pad);

/**
 * @return true if the event changed the pad state
 */
bool pad_handle_event(Pad *pad, const SDL_Event *event);

void pad_build_state(Pad *pad, ChiakiControllerState *out);
bool pad_quit_combo_held(Pad *pad);
void pad_reset_motion(Pad *pad);

void pad_rumble(Pad *pad, uint16_t low, uint16_t high, uint32_t duration_ms);
void pad_set_led(Pad *pad, uint8_t r, uint8_t g, uint8_t b);

void pad_list_controllers(void);

#endif
