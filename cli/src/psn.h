// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#ifndef CHIAKI_CTL_PSN_H
#define CHIAKI_CTL_PSN_H

#include "config.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

int cmd_login(Cfg *cfg, int argc, char *argv[]);

/**
 * Account id from --account-id or the saved login, as 8 raw bytes.
 */
bool psn_account_id_resolve(Cfg *cfg, const char *override_b64, uint8_t out[8]);

#endif
