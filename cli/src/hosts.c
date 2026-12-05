// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#include "compat.h"
#include "hosts.h"
#include "psn.h"

#include <chiaki/discovery.h>
#include <chiaki/log.h>
#include <chiaki/regist.h>
#include <chiaki/thread.h>

#include <ctype.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

extern ChiakiLog *ctl_log;

static void hex_encode(const uint8_t *in, size_t n, char *out)
{
	static const char digits[] = "0123456789abcdef";
	for(size_t i = 0; i < n; i++)
	{
		out[2 * i] = digits[in[i] >> 4];
		out[2 * i + 1] = digits[in[i] & 0xf];
	}
	out[2 * n] = '\0';
}

static bool hex_decode(const char *in, uint8_t *out, size_t n)
{
	if(!in || strlen(in) != 2 * n)
		return false;
	for(size_t i = 0; i < n; i++)
	{
		unsigned int v;
		if(sscanf(in + 2 * i, "%2x", &v) != 1)
			return false;
		out[i] = (uint8_t)v;
	}
	return true;
}

static bool load_host(Cfg *cfg, const char *section, HostInfo *out)
{
	memset(out, 0, sizeof(*out));
	snprintf(out->section, sizeof(out->section), "%s", section);
	snprintf(out->name, sizeof(out->name), "%s", section + strlen("host:"));
	snprintf(out->address, sizeof(out->address), "%s", cfg_get(cfg, section, "address", ""));
	out->ps5 = strcasecmp(cfg_get(cfg, section, "console", "ps5"), "ps4") != 0;
	snprintf(out->login_pin, sizeof(out->login_pin), "%s", cfg_get(cfg, section, "login_pin", ""));
	return hex_decode(cfg_get(cfg, section, "regist_key", NULL), (uint8_t *)out->regist_key, sizeof(out->regist_key))
		&& hex_decode(cfg_get(cfg, section, "rp_key", NULL), out->rp_key, sizeof(out->rp_key))
		&& *out->address;
}

typedef struct resolve_ctx_t
{
	Cfg *cfg;
	const char *sel;
	HostInfo *out;
	int matches;
} ResolveCtx;

static void resolve_cb(const char *section, void *user)
{
	ResolveCtx *ctx = user;
	HostInfo h;
	if(!load_host(ctx->cfg, section, &h))
		return;
	if(ctx->sel && strcasecmp(h.name, ctx->sel) != 0 && strcmp(h.address, ctx->sel) != 0)
		return;
	if(ctx->matches++ == 0)
		*ctx->out = h;
}

bool host_resolve(Cfg *cfg, const char *sel, HostInfo *out)
{
	ResolveCtx ctx = { cfg, sel, out, 0 };
	cfg_foreach_section(cfg, "host:", resolve_cb, &ctx);
	if(ctx.matches == 0)
	{
		if(sel)
			fprintf(stderr, "No registered console named or at \"%s\". See: chiaki-ctl hosts\n", sel);
		else
			fprintf(stderr, "No registered console. Run: chiaki-ctl register --host <ip> --pin <8 digits>\n");
		return false;
	}
	if(ctx.matches > 1 && !sel)
	{
		fprintf(stderr, "Several consoles are registered; pick one with --host <name|ip>. See: chiaki-ctl hosts\n");
		return false;
	}
	return true;
}

uint64_t host_wakeup_credential(const HostInfo *host)
{
	char key[sizeof(host->regist_key) + 1];
	memcpy(key, host->regist_key, sizeof(host->regist_key));
	key[sizeof(host->regist_key)] = '\0';
	return (uint64_t)strtoull(key, NULL, 16);
}

/* ---------- discover ---------- */

typedef struct seen_t
{
	char addr[64];
	char id[64];
} Seen;

static Seen seen[32];
static int seen_count;
static ChiakiMutex seen_mutex;

static void discovery_cb(ChiakiDiscoveryHost *host, void *user)
{
	chiaki_mutex_lock(&seen_mutex);
	for(int i = 0; i < seen_count; i++)
	{
		if(strcmp(seen[i].addr, host->host_addr ? host->host_addr : "") == 0
			&& strcmp(seen[i].id, host->host_id ? host->host_id : "") == 0)
		{
			chiaki_mutex_unlock(&seen_mutex);
			return;
		}
	}
	if(seen_count < (int)(sizeof(seen) / sizeof(seen[0])))
	{
		snprintf(seen[seen_count].addr, sizeof(seen[0].addr), "%s", host->host_addr ? host->host_addr : "");
		snprintf(seen[seen_count].id, sizeof(seen[0].id), "%s", host->host_id ? host->host_id : "");
		seen_count++;
	}
	chiaki_mutex_unlock(&seen_mutex);

	printf("%-16s %-4s %-8s %-24s %s%s\n",
		host->host_addr ? host->host_addr : "?",
		chiaki_discovery_host_is_ps5(host) ? "PS5" : "PS4",
		chiaki_discovery_host_state_string(host->state),
		host->host_name ? host->host_name : "",
		host->running_app_name ? "playing " : "",
		host->running_app_name ? host->running_app_name : "");
	fflush(stdout);
}

static bool make_addr(const char *host, uint16_t port, struct sockaddr_storage *out, socklen_t *len)
{
	struct addrinfo hints = { 0 }, *res;
	hints.ai_socktype = SOCK_DGRAM;
	hints.ai_family = strchr(host, ':') ? AF_INET6 : AF_INET;
	if(getaddrinfo(host, NULL, &hints, &res) != 0)
		return false;
	memcpy(out, res->ai_addr, res->ai_addrlen);
	*len = res->ai_addrlen;
	freeaddrinfo(res);
	if(out->ss_family == AF_INET)
		((struct sockaddr_in *)out)->sin_port = htons(port);
	else
		((struct sockaddr_in6 *)out)->sin6_port = htons(port);
	return true;
}

int cmd_discover(Cfg *cfg, int argc, char *argv[])
{
	static struct option opts[] = {
		{ "host", required_argument, NULL, 'H' },
		{ "timeout", required_argument, NULL, 't' },
		{ "help", no_argument, NULL, 'h' },
		{ 0 }
	};
	const char *target = "255.255.255.255";
	double timeout = 2.0;
	int c;
	optind = 1;
	while((c = getopt_long(argc, argv, "H:t:h", opts, NULL)) != -1)
	{
		switch(c)
		{
			case 'H': target = optarg; break;
			case 't': timeout = atof(optarg); break;
			case 'h':
				printf("Usage: chiaki-ctl discover [--host IP] [--timeout SECONDS]\n"
				       "Finds consoles on the LAN (broadcast by default).\n");
				return 0;
			default: return 1;
		}
	}

	struct sockaddr_storage addr;
	socklen_t addr_len;
	if(!make_addr(target, CHIAKI_DISCOVERY_PORT_PS5, &addr, &addr_len))
	{
		fprintf(stderr, "Can't resolve %s\n", target);
		return 1;
	}

	chiaki_mutex_init(&seen_mutex, false);
	ChiakiDiscovery discovery;
	if(chiaki_discovery_init(&discovery, ctl_log, addr.ss_family) != CHIAKI_ERR_SUCCESS)
	{
		fprintf(stderr, "Discovery init failed\n");
		return 1;
	}
	ChiakiDiscoveryThread thread;
	if(chiaki_discovery_thread_start(&thread, &discovery, discovery_cb, NULL) != CHIAKI_ERR_SUCCESS)
	{
		chiaki_discovery_fini(&discovery);
		return 1;
	}

	printf("%-16s %-4s %-8s %-24s %s\n", "ADDRESS", "TYPE", "STATE", "NAME", "");
	ChiakiDiscoveryPacket packet = { 0 };
	packet.cmd = CHIAKI_DISCOVERY_CMD_SRCH;
	for(int round = 0; round < 3; round++)
	{
		packet.protocol_version = CHIAKI_DISCOVERY_PROTOCOL_VERSION_PS5;
		((struct sockaddr_in *)&addr)->sin_port = htons(CHIAKI_DISCOVERY_PORT_PS5);
		chiaki_discovery_send(&discovery, &packet, (struct sockaddr *)&addr, addr_len);
		packet.protocol_version = CHIAKI_DISCOVERY_PROTOCOL_VERSION_PS4;
		((struct sockaddr_in *)&addr)->sin_port = htons(CHIAKI_DISCOVERY_PORT_PS4);
		chiaki_discovery_send(&discovery, &packet, (struct sockaddr *)&addr, addr_len);
		compat_sleep_ms((uint32_t)(timeout * 1000 / 3));
	}
	chiaki_discovery_thread_stop(&thread);
	chiaki_discovery_fini(&discovery);
	if(!seen_count)
		printf("No consoles answered. Make sure Remote Play is enabled and the console is on or in rest mode.\n");
	return 0;
}

/* ---------- register ---------- */

typedef struct regist_wait_t
{
	ChiakiMutex mutex;
	ChiakiCond cond;
	bool done;
	ChiakiRegistEventType type;
	ChiakiRegisteredHost host;
} RegistWait;

static void regist_cb(ChiakiRegistEvent *event, void *user)
{
	RegistWait *w = user;
	chiaki_mutex_lock(&w->mutex);
	w->type = event->type;
	if(event->type == CHIAKI_REGIST_EVENT_TYPE_FINISHED_SUCCESS && event->registered_host)
		w->host = *event->registered_host;
	w->done = true;
	chiaki_cond_signal(&w->cond);
	chiaki_mutex_unlock(&w->mutex);
}

static void sanitize_name(const char *in, char *out, size_t out_size)
{
	size_t n = 0;
	for(; *in && n + 1 < out_size; in++)
	{
		char ch = *in;
		if(isalnum((unsigned char)ch) || ch == '-' || ch == '_')
			out[n++] = ch;
		else if(n && out[n - 1] != '-')
			out[n++] = '-';
	}
	while(n && out[n - 1] == '-')
		n--;
	out[n] = '\0';
	if(!n)
		snprintf(out, out_size, "console");
}

static void register_usage(void)
{
	printf(
		"Usage: chiaki-ctl register --host IP --pin PIN [options]\n"
		"\n"
		"Pairs with a console. On the console open:\n"
		"  PS5: Settings > System > Remote Play > Pair Device\n"
		"  PS4: Settings > Remote Play Connection Settings > Add Device\n"
		"and use the 8-digit code shown.\n"
		"\n"
		"  --host IP             Console address (see: chiaki-ctl discover)\n"
		"  --pin PIN             8-digit pairing code from the console\n"
		"  --ps4                 Console is a PS4 (default PS5)\n"
		"  --name NAME           Name to save it under (default: console nickname)\n"
		"  --account-id BASE64   Override the account id from 'chiaki-ctl login'\n"
		"  --login-pin PIN       Console's 4-digit Remote Play login PIN, if it has one\n"
		"  --broadcast           Register via broadcast instead of directly\n");
}

int cmd_register(Cfg *cfg, int argc, char *argv[])
{
	static struct option opts[] = {
		{ "host", required_argument, NULL, 'H' },
		{ "pin", required_argument, NULL, 'p' },
		{ "ps4", no_argument, NULL, '4' },
		{ "name", required_argument, NULL, 'N' },
		{ "account-id", required_argument, NULL, 'a' },
		{ "login-pin", required_argument, NULL, 'l' },
		{ "broadcast", no_argument, NULL, 'b' },
		{ "help", no_argument, NULL, 'h' },
		{ 0 }
	};
	const char *host = NULL, *pin = NULL, *name = NULL, *account = NULL, *login_pin = NULL;
	bool ps4 = false, broadcast = false;
	int c;
	optind = 1;
	while((c = getopt_long(argc, argv, "H:p:4N:a:l:bh", opts, NULL)) != -1)
	{
		switch(c)
		{
			case 'H': host = optarg; break;
			case 'p': pin = optarg; break;
			case '4': ps4 = true; break;
			case 'N': name = optarg; break;
			case 'a': account = optarg; break;
			case 'l': login_pin = optarg; break;
			case 'b': broadcast = true; break;
			case 'h': register_usage(); return 0;
			default: register_usage(); return 1;
		}
	}
	if(!host || !pin)
	{
		register_usage();
		return 1;
	}
	if(strlen(pin) != 8 || strspn(pin, "0123456789") != 8)
	{
		fprintf(stderr, "The pairing PIN is 8 digits.\n");
		return 1;
	}

	ChiakiRegistInfo info;
	memset(&info, 0, sizeof(info));
	info.target = ps4 ? CHIAKI_TARGET_PS4_10 : CHIAKI_TARGET_PS5_1;
	info.host = host;
	info.broadcast = broadcast;
	info.pin = (uint32_t)strtoul(pin, NULL, 10);
	info.console_pin = 0;
	if(!psn_account_id_resolve(cfg, account, info.psn_account_id))
	{
		fprintf(stderr, "No PSN account id. Run 'chiaki-ctl login' first (or pass --account-id).\n");
		return 1;
	}

	RegistWait w;
	memset(&w, 0, sizeof(w));
	chiaki_mutex_init(&w.mutex, false);
	chiaki_cond_init(&w.cond);

	ChiakiRegist regist;
	if(chiaki_regist_start(&regist, ctl_log, &info, regist_cb, &w) != CHIAKI_ERR_SUCCESS)
	{
		fprintf(stderr, "Failed to start registration\n");
		return 1;
	}
	printf("Registering with %s...\n", host);
	chiaki_mutex_lock(&w.mutex);
	while(!w.done)
		chiaki_cond_wait(&w.cond, &w.mutex);
	chiaki_mutex_unlock(&w.mutex);
	chiaki_regist_fini(&regist);
	chiaki_cond_fini(&w.cond);
	chiaki_mutex_fini(&w.mutex);

	if(w.type != CHIAKI_REGIST_EVENT_TYPE_FINISHED_SUCCESS)
	{
		fprintf(stderr, "Registration failed. Check the PIN (it changes every time the pairing screen opens) and that the account id belongs to the console's user.\n");
		return 1;
	}

	char clean[64];
	sanitize_name(name ? name : w.host.server_nickname, clean, sizeof(clean));
	char section[128];
	snprintf(section, sizeof(section), "host:%s", clean);
	cfg_remove_section(cfg, section);

	char hex[64];
	cfg_set(cfg, section, "address", host);
	cfg_set(cfg, section, "console", ps4 ? "ps4" : "ps5");
	cfg_set(cfg, section, "nickname", w.host.server_nickname);
	hex_encode((const uint8_t *)w.host.rp_regist_key, sizeof(w.host.rp_regist_key), hex);
	cfg_set(cfg, section, "regist_key", hex);
	hex_encode(w.host.rp_key, sizeof(w.host.rp_key), hex);
	cfg_set(cfg, section, "rp_key", hex);
	char mac[32];
	snprintf(mac, sizeof(mac), "%02x:%02x:%02x:%02x:%02x:%02x",
		w.host.server_mac[0], w.host.server_mac[1], w.host.server_mac[2],
		w.host.server_mac[3], w.host.server_mac[4], w.host.server_mac[5]);
	cfg_set(cfg, section, "mac", mac);
	if(login_pin)
		cfg_set(cfg, section, "login_pin", login_pin);
	if(!cfg_save(cfg))
	{
		fprintf(stderr, "Registered, but failed to write %s\n", cfg->path);
		return 1;
	}
	printf("Registered \"%s\" as %s. Start with: chiaki-ctl play --host %s\n",
		w.host.server_nickname, clean, clean);
	return 0;
}

/* ---------- wake / hosts / forget ---------- */

int cmd_wake(Cfg *cfg, int argc, char *argv[])
{
	static struct option opts[] = {
		{ "host", required_argument, NULL, 'H' },
		{ "help", no_argument, NULL, 'h' },
		{ 0 }
	};
	const char *sel = NULL;
	int c;
	optind = 1;
	while((c = getopt_long(argc, argv, "H:h", opts, NULL)) != -1)
	{
		switch(c)
		{
			case 'H': sel = optarg; break;
			case 'h': printf("Usage: chiaki-ctl wake [--host NAME|IP]\nWakes a registered console from rest mode.\n"); return 0;
			default: return 1;
		}
	}
	HostInfo host;
	if(!host_resolve(cfg, sel, &host))
		return 1;
	ChiakiErrorCode err = chiaki_discovery_wakeup(ctl_log, NULL, host.address, host_wakeup_credential(&host), host.ps5);
	if(err != CHIAKI_ERR_SUCCESS)
	{
		fprintf(stderr, "Wakeup failed: %s\n", chiaki_error_string(err));
		return 1;
	}
	printf("Wakeup sent to %s (%s).\n", host.name, host.address);
	return 0;
}

static void list_cb(const char *section, void *user)
{
	Cfg *cfg = user;
	HostInfo h;
	bool ok = load_host(cfg, section, &h);
	printf("%-20s %-16s %-4s %s%s\n", h.name, h.address, h.ps5 ? "PS5" : "PS4",
		cfg_get(cfg, section, "nickname", ""), ok ? "" : "  (incomplete, re-register)");
}

int cmd_hosts(Cfg *cfg, int argc, char *argv[])
{
	printf("%-20s %-16s %-4s %s\n", "NAME", "ADDRESS", "TYPE", "NICKNAME");
	cfg_foreach_section(cfg, "host:", list_cb, cfg);
	return 0;
}

int cmd_forget(Cfg *cfg, int argc, char *argv[])
{
	if(argc < 2)
	{
		fprintf(stderr, "Usage: chiaki-ctl forget NAME\n");
		return 1;
	}
	HostInfo h;
	if(!host_resolve(cfg, argv[1], &h))
		return 1;
	cfg_remove_section(cfg, h.section);
	if(!cfg_save(cfg))
		return 1;
	printf("Forgot %s.\n", h.name);
	return 0;
}
