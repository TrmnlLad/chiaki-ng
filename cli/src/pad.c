// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#include "pad.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define TOUCHPAD_MAX_X 1920
#define TOUCHPAD_MAX_Y 1079
#define ANALOG_AS_BUTTON_THRESHOLD 30

static const struct
{
	const char *name;
	int input;
} input_names[] = {
	{ "cross", 0 }, { "x", 0 },
	{ "circle", 1 }, { "moon", 1 }, { "o", 1 },
	{ "square", 2 }, { "box", 2 },
	{ "triangle", 3 }, { "pyramid", 3 },
	{ "dpad_left", 4 }, { "left", 4 },
	{ "dpad_right", 5 }, { "right", 5 },
	{ "dpad_up", 6 }, { "up", 6 },
	{ "dpad_down", 7 }, { "down", 7 },
	{ "l1", 8 },
	{ "r1", 9 },
	{ "l3", 10 },
	{ "r3", 11 },
	{ "options", 12 }, { "start", 12 },
	{ "share", 13 }, { "create", 13 },
	{ "touchpad", 14 },
	{ "ps", 15 }, { "home", 15 },
	{ "l2", PAD_INPUT_L2 },
	{ "r2", PAD_INPUT_R2 },
	{ "none", PAD_INPUT_NONE },
};

int pad_input_from_name(const char *name)
{
	for(size_t i = 0; i < sizeof(input_names) / sizeof(input_names[0]); i++)
		if(strcasecmp(input_names[i].name, name) == 0)
			return input_names[i].input;
	return -2;
}

const char *pad_input_name(int input)
{
	for(size_t i = 0; i < sizeof(input_names) / sizeof(input_names[0]); i++)
		if(input_names[i].input == input)
			return input_names[i].name;
	return "?";
}

bool pad_parse_combo(const char *str, uint32_t *mask)
{
	*mask = 0;
	if(!str || !*str || strcasecmp(str, "none") == 0 || strcasecmp(str, "off") == 0)
		return true;
	char buf[256];
	snprintf(buf, sizeof(buf), "%s", str);
	for(char *tok = strtok(buf, "+, "); tok; tok = strtok(NULL, "+, "))
	{
		int in = pad_input_from_name(tok);
		if(in < 0 || in >= 16)
			return false;
		*mask |= 1u << in;
	}
	return true;
}

void pad_settings_defaults(PadSettings *s)
{
	memset(s, 0, sizeof(*s));
	s->deadzone_left = 0.05;
	s->deadzone_right = 0.05;
	s->outer_deadzone = 1.0;
	s->sensitivity_left = 1.0;
	s->sensitivity_right = 1.0;
	s->curve_left = 1.0;
	s->curve_right = 1.0;
	s->trigger_deadzone = 0.0;
	s->gyro = true;
	s->touchpad = true;
	s->rumble = true;
	s->rumble_strength = 1.0;
	s->haptics_rumble = HAPTICS_RUMBLE_NORMAL;
	s->lightbar = true;
	for(int i = 0; i < PAD_INPUT_COUNT; i++)
		s->map[i] = i;
}

static double clampd(double v, double lo, double hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

bool pad_settings_load(PadSettings *s, Cfg *cfg)
{
	bool ok = true;
	const char *sec = "controls";
	snprintf(s->controller, sizeof(s->controller), "%s", cfg_get(cfg, sec, "controller", s->controller));
	double dz = cfg_get_double(cfg, sec, "deadzone", -1);
	if(dz >= 0)
		s->deadzone_left = s->deadzone_right = dz;
	s->deadzone_left = clampd(cfg_get_double(cfg, sec, "deadzone_left", s->deadzone_left), 0, 0.9);
	s->deadzone_right = clampd(cfg_get_double(cfg, sec, "deadzone_right", s->deadzone_right), 0, 0.9);
	s->outer_deadzone = clampd(cfg_get_double(cfg, sec, "outer_deadzone", s->outer_deadzone), 0.5, 1.0);
	s->sensitivity_left = clampd(cfg_get_double(cfg, sec, "sensitivity_left", s->sensitivity_left), 0.1, 3.0);
	s->sensitivity_right = clampd(cfg_get_double(cfg, sec, "sensitivity_right", s->sensitivity_right), 0.1, 3.0);
	s->curve_left = clampd(cfg_get_double(cfg, sec, "curve_left", s->curve_left), 0.2, 5.0);
	s->curve_right = clampd(cfg_get_double(cfg, sec, "curve_right", s->curve_right), 0.2, 5.0);
	s->invert_left_x = cfg_get_bool(cfg, sec, "invert_left_x", s->invert_left_x);
	s->invert_left_y = cfg_get_bool(cfg, sec, "invert_left_y", s->invert_left_y);
	s->invert_right_x = cfg_get_bool(cfg, sec, "invert_right_x", s->invert_right_x);
	s->invert_right_y = cfg_get_bool(cfg, sec, "invert_right_y", s->invert_right_y);
	s->swap_sticks = cfg_get_bool(cfg, sec, "swap_sticks", s->swap_sticks);
	s->trigger_deadzone = clampd(cfg_get_double(cfg, sec, "trigger_deadzone", s->trigger_deadzone), 0, 0.9);
	s->digital_triggers = cfg_get_bool(cfg, sec, "digital_triggers", s->digital_triggers);
	s->gyro = cfg_get_bool(cfg, sec, "gyro", s->gyro);
	s->touchpad = cfg_get_bool(cfg, sec, "touchpad", s->touchpad);
	s->rumble = cfg_get_bool(cfg, sec, "rumble", s->rumble);
	s->rumble_strength = clampd(cfg_get_double(cfg, sec, "rumble_strength", s->rumble_strength), 0, 3.0);
	s->lightbar = cfg_get_bool(cfg, sec, "lightbar", s->lightbar);

	const char *hr = cfg_get(cfg, sec, "haptics_rumble", NULL);
	if(hr)
	{
		if(!strcasecmp(hr, "off")) s->haptics_rumble = HAPTICS_RUMBLE_OFF;
		else if(!strcasecmp(hr, "weak")) s->haptics_rumble = HAPTICS_RUMBLE_WEAK;
		else if(!strcasecmp(hr, "normal")) s->haptics_rumble = HAPTICS_RUMBLE_NORMAL;
		else if(!strcasecmp(hr, "strong")) s->haptics_rumble = HAPTICS_RUMBLE_STRONG;
		else
		{
			fprintf(stderr, "config: haptics_rumble must be off, weak, normal or strong\n");
			ok = false;
		}
	}

	const char *combo = cfg_get(cfg, sec, "ps_combo", NULL);
	if(combo && !pad_parse_combo(combo, &s->ps_combo))
	{
		fprintf(stderr, "config: bad ps_combo \"%s\" (e.g. share+options)\n", combo);
		ok = false;
	}
	combo = cfg_get(cfg, sec, "quit_combo", NULL);
	if(combo && !pad_parse_combo(combo, &s->quit_combo))
	{
		fprintf(stderr, "config: bad quit_combo \"%s\" (e.g. ps+options)\n", combo);
		ok = false;
	}

	for(size_t i = 0; i < cfg->count; i++)
	{
		CfgEntry *e = &cfg->entries[i];
		if(strcmp(e->section, "remap") != 0)
			continue;
		int from = pad_input_from_name(e->key);
		int to = pad_input_from_name(e->value);
		if(from < 0 || to < -1)
		{
			fprintf(stderr, "config: bad remap \"%s = %s\"\n", e->key, e->value);
			ok = false;
			continue;
		}
		s->map[from] = to;
	}
	return ok;
}

void pad_init(Pad *pad, const PadSettings *settings)
{
	memset(pad, 0, sizeof(*pad));
	pad->settings = *settings;
	pad->instance_id = -1;
	chiaki_controller_state_set_idle(&pad->touch_state);
	pad_reset_motion(pad);
}

static bool matches(const PadSettings *s, int index)
{
	if(!*s->controller)
		return true;
	char *end;
	long n = strtol(s->controller, &end, 10);
	if(*end == '\0')
		return n == index;
	const char *name = SDL_GameControllerNameForIndex(index);
	if(!name)
		return false;
	size_t nl = strlen(s->controller);
	for(const char *p = name; *p; p++)
		if(strncasecmp(p, s->controller, nl) == 0)
			return true;
	return false;
}

bool pad_try_open(Pad *pad, bool announce)
{
	if(pad->gc)
		return true;
	for(int i = 0; i < SDL_NumJoysticks(); i++)
	{
		if(!SDL_IsGameController(i) || !matches(&pad->settings, i))
			continue;
		SDL_GameController *gc = SDL_GameControllerOpen(i);
		if(!gc)
			continue;
		pad->gc = gc;
		pad->instance_id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(gc));
		pad->buttons = 0;
		memset(pad->axis, 0, sizeof(pad->axis));
		memset(pad->touch, 0, sizeof(pad->touch));
		chiaki_controller_state_set_idle(&pad->touch_state);
		pad->has_motion = false;
		if(pad->settings.gyro)
		{
			if(SDL_GameControllerHasSensor(gc, SDL_SENSOR_ACCEL))
				SDL_GameControllerSetSensorEnabled(gc, SDL_SENSOR_ACCEL, SDL_TRUE);
			if(SDL_GameControllerHasSensor(gc, SDL_SENSOR_GYRO))
				SDL_GameControllerSetSensorEnabled(gc, SDL_SENSOR_GYRO, SDL_TRUE);
		}
		pad_reset_motion(pad);
		if(announce)
		{
			bool gyro = SDL_GameControllerHasSensor(gc, SDL_SENSOR_GYRO);
			printf("Controller: %s (gyro %s, touchpad %s, rumble %s)\n",
				SDL_GameControllerName(gc),
				gyro ? (pad->settings.gyro ? "on" : "off") : "n/a",
				SDL_GameControllerGetNumTouchpads(gc) > 0 ? (pad->settings.touchpad ? "on" : "off") : "n/a",
				SDL_GameControllerHasRumble(gc) ? (pad->settings.rumble ? "on" : "off") : "n/a");
			fflush(stdout);
		}
		return true;
	}
	return false;
}

void pad_close(Pad *pad)
{
	if(!pad->gc)
		return;
	SDL_GameControllerRumble(pad->gc, 0, 0, 0);
	SDL_GameControllerClose(pad->gc);
	pad->gc = NULL;
	pad->instance_id = -1;
	pad->buttons = 0;
	memset(pad->axis, 0, sizeof(pad->axis));
	memset(pad->touch, 0, sizeof(pad->touch));
	chiaki_controller_state_set_idle(&pad->touch_state);
}

static int sdl_button_to_input(int button)
{
	switch(button)
	{
		case SDL_CONTROLLER_BUTTON_A: return 0;
		case SDL_CONTROLLER_BUTTON_B: return 1;
		case SDL_CONTROLLER_BUTTON_X: return 2;
		case SDL_CONTROLLER_BUTTON_Y: return 3;
		case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return 4;
		case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return 5;
		case SDL_CONTROLLER_BUTTON_DPAD_UP: return 6;
		case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return 7;
		case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return 8;
		case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return 9;
		case SDL_CONTROLLER_BUTTON_LEFTSTICK: return 10;
		case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return 11;
		case SDL_CONTROLLER_BUTTON_START: return 12;
		case SDL_CONTROLLER_BUTTON_BACK: return 13;
		case SDL_CONTROLLER_BUTTON_TOUCHPAD: return 14;
		case SDL_CONTROLLER_BUTTON_GUIDE: return 15;
		default: return -1;
	}
}

void pad_reset_motion(Pad *pad)
{
	chiaki_orientation_tracker_init(&pad->orient);
	chiaki_accel_new_zero_set_inactive(&pad->accel_zero, false);
	chiaki_accel_new_zero_set_inactive(&pad->real_accel, true);
	if(pad->has_motion)
	{
		chiaki_accel_new_zero_set_active(&pad->accel_zero, pad->real_accel.accel_x, pad->real_accel.accel_y, pad->real_accel.accel_z, false);
		chiaki_orientation_tracker_update(&pad->orient, pad->gyro[0], pad->gyro[1], pad->gyro[2],
			pad->real_accel.accel_x, pad->real_accel.accel_y, pad->real_accel.accel_z, &pad->accel_zero, false, pad->last_motion_us);
	}
}

static bool handle_sensor(Pad *pad, const SDL_ControllerSensorEvent *e)
{
	if(!pad->settings.gyro)
		return false;
	uint32_t ts_us = e->timestamp * 1000;
	switch(e->sensor)
	{
		case SDL_SENSOR_ACCEL:
			pad->accel[0] = e->data[0] / SDL_STANDARD_GRAVITY;
			pad->accel[1] = e->data[1] / SDL_STANDARD_GRAVITY;
			pad->accel[2] = e->data[2] / SDL_STANDARD_GRAVITY;
			chiaki_accel_new_zero_set_active(&pad->real_accel, pad->accel[0], pad->accel[1], pad->accel[2], true);
			chiaki_orientation_tracker_update(&pad->orient, pad->orient.gyro_x, pad->orient.gyro_y, pad->orient.gyro_z,
				pad->accel[0], pad->accel[1], pad->accel[2], &pad->accel_zero, false, ts_us);
			break;
		case SDL_SENSOR_GYRO:
			pad->gyro[0] = e->data[0];
			pad->gyro[1] = e->data[1];
			pad->gyro[2] = e->data[2];
			chiaki_orientation_tracker_update(&pad->orient, pad->gyro[0], pad->gyro[1], pad->gyro[2],
				pad->orient.accel_x, pad->orient.accel_y, pad->orient.accel_z, &pad->accel_zero, true, ts_us);
			break;
		default:
			return false;
	}
	pad->last_motion_us = ts_us;
	pad->has_motion = true;
	return true;
}

static bool handle_touch(Pad *pad, const SDL_ControllerTouchpadEvent *e)
{
	if(!pad->settings.touchpad || e->touchpad < 0 || e->touchpad > 1 || e->finger < 0 || e->finger > 1)
		return false;
	uint16_t x = (uint16_t)clampd(e->x * TOUCHPAD_MAX_X, 0, TOUCHPAD_MAX_X - 1);
	uint16_t y = (uint16_t)clampd(e->y * TOUCHPAD_MAX_Y, 0, TOUCHPAD_MAX_Y);
	typeof(pad->touch[0][0]) *t = &pad->touch[e->touchpad][e->finger];
	switch(e->type)
	{
		case SDL_CONTROLLERTOUCHPADDOWN:
		{
			if(t->active)
				chiaki_controller_state_stop_touch(&pad->touch_state, (uint8_t)t->chiaki_id);
			int8_t id = chiaki_controller_state_start_touch(&pad->touch_state, x, y);
			t->active = id >= 0;
			t->chiaki_id = id;
			return t->active;
		}
		case SDL_CONTROLLERTOUCHPADMOTION:
			if(!t->active)
				return false;
			chiaki_controller_state_set_touch_pos(&pad->touch_state, (uint8_t)t->chiaki_id, x, y);
			return true;
		case SDL_CONTROLLERTOUCHPADUP:
			if(!t->active)
				return false;
			chiaki_controller_state_stop_touch(&pad->touch_state, (uint8_t)t->chiaki_id);
			t->active = false;
			return true;
		default:
			return false;
	}
}

bool pad_handle_event(Pad *pad, const SDL_Event *event)
{
	switch(event->type)
	{
		case SDL_CONTROLLERBUTTONDOWN:
		case SDL_CONTROLLERBUTTONUP:
		{
			if(event->cbutton.which != pad->instance_id)
				return false;
			int in = sdl_button_to_input(event->cbutton.button);
			if(in < 0)
				return false;
			if(event->type == SDL_CONTROLLERBUTTONDOWN)
				pad->buttons |= 1u << in;
			else
				pad->buttons &= ~(1u << in);
			return true;
		}
		case SDL_CONTROLLERAXISMOTION:
			if(event->caxis.which != pad->instance_id || event->caxis.axis >= SDL_CONTROLLER_AXIS_MAX)
				return false;
			pad->axis[event->caxis.axis] = event->caxis.value;
			return true;
		case SDL_CONTROLLERSENSORUPDATE:
			if(event->csensor.which != pad->instance_id)
				return false;
			return handle_sensor(pad, &event->csensor);
		case SDL_CONTROLLERTOUCHPADDOWN:
		case SDL_CONTROLLERTOUCHPADMOTION:
		case SDL_CONTROLLERTOUCHPADUP:
			if(event->ctouchpad.which != pad->instance_id)
				return false;
			return handle_touch(pad, &event->ctouchpad);
		default:
			return false;
	}
}

static void process_stick(int16_t rx, int16_t ry, double dz, double outer, double sens, double curve,
	bool inv_x, bool inv_y, int16_t *ox, int16_t *oy)
{
	double x = rx / 32767.0, y = ry / 32767.0;
	x = clampd(x, -1, 1);
	y = clampd(y, -1, 1);
	double mag = sqrt(x * x + y * y);
	if(mag <= dz || mag == 0)
	{
		*ox = *oy = 0;
		return;
	}
	double scaled = clampd((mag - dz) / (outer - dz), 0, 1);
	scaled = pow(scaled, curve) * sens;
	x = x / mag * scaled;
	y = y / mag * scaled;
	if(inv_x)
		x = -x;
	if(inv_y)
		y = -y;
	*ox = (int16_t)lround(clampd(x, -1, 1) * 32767);
	*oy = (int16_t)lround(clampd(y, -1, 1) * 32767);
}

static uint8_t process_trigger(int16_t raw, const PadSettings *s)
{
	double v = clampd(raw / 32767.0, 0, 1);
	if(v <= s->trigger_deadzone)
		return 0;
	v = (v - s->trigger_deadzone) / (1.0 - s->trigger_deadzone);
	if(s->digital_triggers)
		return v > 0.1 ? 255 : 0;
	return (uint8_t)lround(v * 255);
}

void pad_build_state(Pad *pad, ChiakiControllerState *out)
{
	const PadSettings *s = &pad->settings;
	chiaki_controller_state_set_idle(out);
	if(!pad->gc)
		return;

	uint32_t phys = pad->buttons;
	bool ps_from_combo = false;
	if(s->ps_combo && (phys & s->ps_combo) == s->ps_combo)
	{
		phys &= ~s->ps_combo;
		ps_from_combo = true;
	}

	uint8_t values[PAD_INPUT_COUNT];
	for(int i = 0; i < 16; i++)
		values[i] = (phys & (1u << i)) ? 255 : 0;
	values[PAD_INPUT_L2] = process_trigger(pad->axis[SDL_CONTROLLER_AXIS_TRIGGERLEFT], s);
	values[PAD_INPUT_R2] = process_trigger(pad->axis[SDL_CONTROLLER_AXIS_TRIGGERRIGHT], s);

	for(int i = 0; i < PAD_INPUT_COUNT; i++)
	{
		int to = s->map[i];
		uint8_t v = values[i];
		if(to < 0 || !v)
			continue;
		if(to == PAD_INPUT_L2)
			out->l2_state = v > out->l2_state ? v : out->l2_state;
		else if(to == PAD_INPUT_R2)
			out->r2_state = v > out->r2_state ? v : out->r2_state;
		else if(i < 16 || v > ANALOG_AS_BUTTON_THRESHOLD)
			out->buttons |= 1u << to;
	}
	if(ps_from_combo)
		out->buttons |= CHIAKI_CONTROLLER_BUTTON_PS;

	int lx = SDL_CONTROLLER_AXIS_LEFTX, ly = SDL_CONTROLLER_AXIS_LEFTY;
	int rx = SDL_CONTROLLER_AXIS_RIGHTX, ry = SDL_CONTROLLER_AXIS_RIGHTY;
	if(s->swap_sticks)
	{
		lx = SDL_CONTROLLER_AXIS_RIGHTX; ly = SDL_CONTROLLER_AXIS_RIGHTY;
		rx = SDL_CONTROLLER_AXIS_LEFTX; ry = SDL_CONTROLLER_AXIS_LEFTY;
	}
	process_stick(pad->axis[lx], pad->axis[ly], s->deadzone_left, s->outer_deadzone, s->sensitivity_left, s->curve_left,
		s->invert_left_x, s->invert_left_y, &out->left_x, &out->left_y);
	process_stick(pad->axis[rx], pad->axis[ry], s->deadzone_right, s->outer_deadzone, s->sensitivity_right, s->curve_right,
		s->invert_right_x, s->invert_right_y, &out->right_x, &out->right_y);

	if(s->touchpad)
	{
		memcpy(out->touches, pad->touch_state.touches, sizeof(out->touches));
		out->touch_id_next = pad->touch_state.touch_id_next;
	}
	if(s->gyro && pad->has_motion)
		chiaki_orientation_tracker_apply_to_controller_state(&pad->orient, out);
}

bool pad_quit_combo_held(Pad *pad)
{
	uint32_t q = pad->settings.quit_combo;
	return q && (pad->buttons & q) == q;
}

void pad_rumble(Pad *pad, uint16_t low, uint16_t high, uint32_t duration_ms)
{
	if(!pad->gc || !pad->settings.rumble)
		return;
	double k = pad->settings.rumble_strength;
	uint16_t l = (uint16_t)clampd(low * k, 0, 65535);
	uint16_t h = (uint16_t)clampd(high * k, 0, 65535);
	SDL_GameControllerRumble(pad->gc, l, h, duration_ms);
}

void pad_set_led(Pad *pad, uint8_t r, uint8_t g, uint8_t b)
{
	if(!pad->gc || !pad->settings.lightbar)
		return;
	SDL_GameControllerSetLED(pad->gc, r, g, b);
}

static const char *type_name(SDL_GameControllerType t)
{
	switch(t)
	{
		case SDL_CONTROLLER_TYPE_PS4: return "DualShock 4";
		case SDL_CONTROLLER_TYPE_PS5: return "DualSense";
		case SDL_CONTROLLER_TYPE_XBOX360:
		case SDL_CONTROLLER_TYPE_XBOXONE: return "Xbox";
		case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: return "Switch Pro";
		default: return "Generic";
	}
}

void pad_list_controllers(void)
{
	int n = SDL_NumJoysticks();
	int shown = 0;
	for(int i = 0; i < n; i++)
	{
		if(!SDL_IsGameController(i))
			continue;
		SDL_GameController *gc = SDL_GameControllerOpen(i);
		bool gyro = gc && SDL_GameControllerHasSensor(gc, SDL_SENSOR_GYRO);
		bool touch = gc && SDL_GameControllerGetNumTouchpads(gc) > 0;
		bool rumble = gc && SDL_GameControllerHasRumble(gc);
		printf("%d  %-32s %-12s gyro:%s touchpad:%s rumble:%s\n", i, SDL_GameControllerNameForIndex(i),
			type_name(SDL_GameControllerTypeForIndex(i)), gyro ? "yes" : "no", touch ? "yes" : "no", rumble ? "yes" : "no");
		if(gc)
			SDL_GameControllerClose(gc);
		shown++;
	}
	if(!shown)
		printf("No controllers found. Pair the DualShock 4 over Bluetooth (hold PS + Share until the light flashes) or plug it in.\n");
}
