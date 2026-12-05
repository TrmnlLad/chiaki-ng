// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#ifndef CHIAKI_CTL_HOSTS_H
#define CHIAKI_CTL_HOSTS_H

#include "config.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct host_info_t
{
	char section[128];
	char name[64];
	char address[256];
	bool ps5;
	char regist_key[16];
	uint8_t rp_key[16];
	char login_pin[16];
} HostInfo;

/**
 * Finds a registered host by name or address. With sel == NULL, picks the only registered host.
 * If sel is an address that is not registered, fails.
 */
bool host_resolve(Cfg *cfg, const char *sel, HostInfo *out);
uint64_t host_wakeup_credential(const HostInfo *host);

int cmd_discover(Cfg *cfg, int argc, char *argv[]);
int cmd_register(Cfg *cfg, int argc, char *argv[]);
int cmd_wake(Cfg *cfg, int argc, char *argv[]);
int cmd_hosts(Cfg *cfg, int argc, char *argv[]);
int cmd_forget(Cfg *cfg, int argc, char *argv[]);

#endif
