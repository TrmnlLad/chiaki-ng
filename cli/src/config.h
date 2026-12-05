// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#ifndef CHIAKI_CTL_CONFIG_H
#define CHIAKI_CTL_CONFIG_H

#include <stdbool.h>
#include <stddef.h>

typedef struct cfg_entry_t
{
	char *section;
	char *key;
	char *value;
} CfgEntry;

typedef struct cfg_t
{
	char path[1024];
	CfgEntry *entries;
	size_t count;
	size_t cap;
} Cfg;

/**
 * Path of a file in the chiaki-ctl config dir ($CHIAKI_CTL_DIR, $XDG_CONFIG_HOME/chiaki-ctl or ~/.config/chiaki-ctl).
 */
const char *cfg_path(const char *file);
bool cfg_load(Cfg *cfg, const char *path);
bool cfg_save(Cfg *cfg);
void cfg_free(Cfg *cfg);

const char *cfg_get(Cfg *cfg, const char *section, const char *key, const char *def);
double cfg_get_double(Cfg *cfg, const char *section, const char *key, double def);
bool cfg_get_bool(Cfg *cfg, const char *section, const char *key, bool def);
void cfg_set(Cfg *cfg, const char *section, const char *key, const char *value);
void cfg_remove_section(Cfg *cfg, const char *section);

/**
 * Calls cb once per distinct section starting with prefix, in file order.
 */
void cfg_foreach_section(Cfg *cfg, const char *prefix, void (*cb)(const char *section, void *user), void *user);

bool cfg_parse_bool(const char *s, bool def);
void cfg_mkdirs_for(const char *path);

#endif
