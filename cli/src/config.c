// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#include "config.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

const char *cfg_path(const char *file)
{
	static char path[2][1024];
	static int which;
	char *out = path[which ^= 1];
	const char *dir = getenv("CHIAKI_CTL_DIR");
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	if(dir && *dir)
		snprintf(out, sizeof(path[0]), "%s/%s", dir, file);
	else if(xdg && *xdg)
		snprintf(out, sizeof(path[0]), "%s/chiaki-ctl/%s", xdg, file);
	else
		snprintf(out, sizeof(path[0]), "%s/.config/chiaki-ctl/%s", home ? home : ".", file);
	return out;
}

static char *trim(char *s)
{
	while(isspace((unsigned char)*s))
		s++;
	char *e = s + strlen(s);
	while(e > s && isspace((unsigned char)e[-1]))
		*--e = '\0';
	return s;
}

static CfgEntry *find(Cfg *cfg, const char *section, const char *key)
{
	for(size_t i = 0; i < cfg->count; i++)
		if(strcmp(cfg->entries[i].section, section) == 0 && strcmp(cfg->entries[i].key, key) == 0)
			return &cfg->entries[i];
	return NULL;
}

static void append(Cfg *cfg, const char *section, const char *key, const char *value)
{
	if(cfg->count == cfg->cap)
	{
		size_t cap = cfg->cap ? cfg->cap * 2 : 32;
		CfgEntry *n = realloc(cfg->entries, cap * sizeof(CfgEntry));
		if(!n)
			abort();
		cfg->entries = n;
		cfg->cap = cap;
	}
	CfgEntry *e = &cfg->entries[cfg->count++];
	e->section = strdup(section);
	e->key = strdup(key);
	e->value = strdup(value);
}

bool cfg_load(Cfg *cfg, const char *path)
{
	memset(cfg, 0, sizeof(*cfg));
	snprintf(cfg->path, sizeof(cfg->path), "%s", path);
	FILE *f = fopen(cfg->path, "r");
	if(!f)
		return errno == ENOENT;
	char line[2048];
	char section[256] = "";
	while(fgets(line, sizeof(line), f))
	{
		char *l = trim(line);
		if(!*l || *l == '#' || *l == ';')
			continue;
		if(*l == '[')
		{
			char *end = strchr(l, ']');
			if(end)
			{
				*end = '\0';
				snprintf(section, sizeof(section), "%s", trim(l + 1));
			}
			continue;
		}
		char *eq = strchr(l, '=');
		if(!eq)
			continue;
		*eq = '\0';
		cfg_set(cfg, section, trim(l), trim(eq + 1));
	}
	fclose(f);
	return true;
}

void cfg_mkdirs_for(const char *path)
{
	char buf[1024];
	snprintf(buf, sizeof(buf), "%s", path);
	for(char *p = buf + 1; *p; p++)
	{
		if(*p != '/')
			continue;
		*p = '\0';
		mkdir(buf, 0700);
		*p = '/';
	}
}

bool cfg_save(Cfg *cfg)
{
	cfg_mkdirs_for(cfg->path);
	char tmp[1100];
	snprintf(tmp, sizeof(tmp), "%s.tmp", cfg->path);
	// registration keys live in here, keep it private
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if(fd < 0)
		return false;
	FILE *f = fdopen(fd, "w");
	if(!f)
	{
		close(fd);
		return false;
	}
	const char **written = calloc(cfg->count + 1, sizeof(char *));
	size_t nwritten = 0;
	for(size_t i = 0; i < cfg->count; i++)
	{
		const char *sec = cfg->entries[i].section;
		bool done = false;
		for(size_t j = 0; j < nwritten; j++)
			if(strcmp(written[j], sec) == 0)
				done = true;
		if(done)
			continue;
		written[nwritten++] = sec;
		if(*sec)
			fprintf(f, "%s[%s]\n", i ? "\n" : "", sec);
		for(size_t k = i; k < cfg->count; k++)
			if(strcmp(cfg->entries[k].section, sec) == 0)
				fprintf(f, "%s = %s\n", cfg->entries[k].key, cfg->entries[k].value);
	}
	free(written);
	bool ok = fclose(f) == 0;
	if(ok)
		ok = rename(tmp, cfg->path) == 0;
	return ok;
}

void cfg_free(Cfg *cfg)
{
	for(size_t i = 0; i < cfg->count; i++)
	{
		free(cfg->entries[i].section);
		free(cfg->entries[i].key);
		free(cfg->entries[i].value);
	}
	free(cfg->entries);
	cfg->entries = NULL;
	cfg->count = cfg->cap = 0;
}

const char *cfg_get(Cfg *cfg, const char *section, const char *key, const char *def)
{
	CfgEntry *e = find(cfg, section, key);
	return e ? e->value : def;
}

double cfg_get_double(Cfg *cfg, const char *section, const char *key, double def)
{
	const char *v = cfg_get(cfg, section, key, NULL);
	if(!v || !*v)
		return def;
	char *end;
	double d = strtod(v, &end);
	return end == v ? def : d;
}

bool cfg_parse_bool(const char *s, bool def)
{
	if(!s)
		return def;
	if(!strcasecmp(s, "1") || !strcasecmp(s, "true") || !strcasecmp(s, "yes") || !strcasecmp(s, "on"))
		return true;
	if(!strcasecmp(s, "0") || !strcasecmp(s, "false") || !strcasecmp(s, "no") || !strcasecmp(s, "off"))
		return false;
	return def;
}

bool cfg_get_bool(Cfg *cfg, const char *section, const char *key, bool def)
{
	return cfg_parse_bool(cfg_get(cfg, section, key, NULL), def);
}

void cfg_set(Cfg *cfg, const char *section, const char *key, const char *value)
{
	CfgEntry *e = find(cfg, section, key);
	if(e)
	{
		free(e->value);
		e->value = strdup(value);
		return;
	}
	append(cfg, section, key, value);
}

void cfg_remove_section(Cfg *cfg, const char *section)
{
	size_t w = 0;
	for(size_t i = 0; i < cfg->count; i++)
	{
		if(strcmp(cfg->entries[i].section, section) == 0)
		{
			free(cfg->entries[i].section);
			free(cfg->entries[i].key);
			free(cfg->entries[i].value);
			continue;
		}
		cfg->entries[w++] = cfg->entries[i];
	}
	cfg->count = w;
}

void cfg_foreach_section(Cfg *cfg, const char *prefix, void (*cb)(const char *section, void *user), void *user)
{
	size_t plen = strlen(prefix);
	for(size_t i = 0; i < cfg->count; i++)
	{
		const char *sec = cfg->entries[i].section;
		if(strncmp(sec, prefix, plen) != 0)
			continue;
		bool seen = false;
		for(size_t j = 0; j < i; j++)
			if(strcmp(cfg->entries[j].section, sec) == 0)
				seen = true;
		if(!seen)
			cb(sec, user);
	}
}
