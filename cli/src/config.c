// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#include "config.h"
#include "compat.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

const char *cfg_path(const char *file)
{
	static char path[2][1024];
	static int which;
	char *out = path[which ^= 1];
#ifdef _WIN32
	snprintf(out, sizeof(path[0]), "%s\\%s", compat_config_dir(), file);
#else
	snprintf(out, sizeof(path[0]), "%s/%s", compat_config_dir(), file);
#endif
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
	bool first = true;
	while(fgets(line, sizeof(line), f))
	{
		char *l = line;
		// Notepad saves UTF-8 with a BOM
		if(first && (unsigned char)l[0] == 0xef && (unsigned char)l[1] == 0xbb && (unsigned char)l[2] == 0xbf)
			l += 3;
		first = false;
		l = trim(l);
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
	char dir[1024];
	snprintf(dir, sizeof(dir), "%s", path);
	char *sep = strrchr(dir, '/');
#ifdef _WIN32
	char *bs = strrchr(dir, '\\');
	if(!sep || (bs && bs > sep))
		sep = bs;
#endif
	if(!sep)
		return;
	*sep = '\0';
	compat_mkdirs(dir);
}

typedef struct strbuf_t
{
	char *data;
	size_t size, cap;
} StrBuf;

static void sb_printf(StrBuf *b, const char *fmt, const char *a, const char *c)
{
	int n = snprintf(NULL, 0, fmt, a, c);
	if(n < 0)
		return;
	if(b->size + (size_t)n + 1 > b->cap)
	{
		size_t cap = (b->cap + (size_t)n + 1) * 2;
		char *d = realloc(b->data, cap);
		if(!d)
			abort();
		b->data = d;
		b->cap = cap;
	}
	snprintf(b->data + b->size, b->cap - b->size, fmt, a, c);
	b->size += (size_t)n;
}

bool cfg_save(Cfg *cfg)
{
	cfg_mkdirs_for(cfg->path);
	StrBuf b = { 0 };
	sb_printf(&b, "%s%s", "", "");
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
			sb_printf(&b, "%s[%s]\n", i ? "\n" : "", sec);
		for(size_t k = i; k < cfg->count; k++)
			if(strcmp(cfg->entries[k].section, sec) == 0)
				sb_printf(&b, "%s = %s\n", cfg->entries[k].key, cfg->entries[k].value);
	}
	free(written);
	// registration keys live in here, keep it private
	bool ok = compat_write_file_atomic(cfg->path, b.data, b.size, true);
	free(b.data);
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
