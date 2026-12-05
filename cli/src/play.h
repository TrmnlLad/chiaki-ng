// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#ifndef CHIAKI_CTL_PLAY_H
#define CHIAKI_CTL_PLAY_H

#include "config.h"

int cmd_play(Cfg *settings, Cfg *state, int argc, char *argv[]);
int cmd_controllers(Cfg *cfg, int argc, char *argv[]);
int cmd_audio_devices(Cfg *cfg, int argc, char *argv[]);

#endif
