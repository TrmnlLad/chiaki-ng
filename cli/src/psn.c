// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#include <stdint.h>

#include "psn.h"

#include <chiaki/base64.h>

#include <curl/curl.h>

#include <ctype.h>
#include <getopt.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

extern char **environ;

// Public PS Remote Play app credentials, same as upstream chiaki-ng.
#define PSN_CLIENT_ID "ba495a24-818c-472b-b12d-ff231c1b5745"
#define PSN_CLIENT_SECRET "mvaiZkRsAsI1IBkY"
#define PSN_REDIRECT "https://remoteplay.dl.playstation.net/remoteplay/redirect"
#define PSN_SCOPE "psn:clientapp referenceDataService:countryConfig.read pushNotification:webSocket.desktop.connect sessionManager:remotePlaySession.system.update"
#define PSN_TOKEN_URL "https://auth.api.sonyentertainmentnetwork.com/2.0/oauth/token"
#define PSN_AUTHORIZE_URL "https://auth.api.sonyentertainmentnetwork.com/2.0/oauth/authorize?service_entity=urn:service-entity:psn&response_type=code&client_id=" PSN_CLIENT_ID "&redirect_uri=" PSN_REDIRECT "&scope=psn:clientapp%20referenceDataService:countryConfig.read%20pushNotification:webSocket.desktop.connect%20sessionManager:remotePlaySession.system.update&request_locale=en_US&ui=pr&service_logo=ps&layout_type=popup&smcid=remoteplay&prompt=always&PlatformPrivacyWs1=minimal&"

typedef struct buf_t
{
	char *data;
	size_t size;
} Buf;

static size_t write_cb(char *ptr, size_t size, size_t nmemb, void *user)
{
	Buf *b = user;
	size_t n = size * nmemb;
	char *d = realloc(b->data, b->size + n + 1);
	if(!d)
		return 0;
	b->data = d;
	memcpy(b->data + b->size, ptr, n);
	b->size += n;
	b->data[b->size] = '\0';
	return n;
}

static bool http(const char *url, const char *post_body, Buf *out, long *status)
{
	CURL *c = curl_easy_init();
	if(!c)
		return false;
	memset(out, 0, sizeof(*out));
	curl_easy_setopt(c, CURLOPT_URL, url);
	curl_easy_setopt(c, CURLOPT_HTTPAUTH, CURLAUTH_BASIC);
	curl_easy_setopt(c, CURLOPT_USERNAME, PSN_CLIENT_ID);
	curl_easy_setopt(c, CURLOPT_PASSWORD, PSN_CLIENT_SECRET);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, write_cb);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, out);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
	struct curl_slist *headers = NULL;
	if(post_body)
	{
		headers = curl_slist_append(headers, "Content-Type: application/x-www-form-urlencoded");
		curl_easy_setopt(c, CURLOPT_POSTFIELDS, post_body);
	}
	else
		headers = curl_slist_append(headers, "Accept: application/json");
	curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
	CURLcode r = curl_easy_perform(c);
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, status);
	curl_slist_free_all(headers);
	curl_easy_cleanup(c);
	if(r != CURLE_OK)
	{
		fprintf(stderr, "Request failed: %s\n", curl_easy_strerror(r));
		return false;
	}
	return true;
}

// Minimal extraction of a top-level "key": "string" or "key": number from a JSON object.
static bool json_get(const char *json, const char *key, char *out, size_t out_size)
{
	char pat[128];
	snprintf(pat, sizeof(pat), "\"%s\"", key);
	const char *p = strstr(json, pat);
	if(!p)
		return false;
	p += strlen(pat);
	while(isspace((unsigned char)*p) || *p == ':')
		p++;
	size_t n = 0;
	if(*p == '"')
	{
		p++;
		while(*p && *p != '"' && n + 1 < out_size)
			out[n++] = *p++;
	}
	else
	{
		while(*p && (isalnum((unsigned char)*p) || *p == '-' || *p == '.') && n + 1 < out_size)
			out[n++] = *p++;
	}
	out[n] = '\0';
	return n > 0;
}

static bool extract_code(const char *redirect, char *code, size_t code_size)
{
	const char *p = strstr(redirect, "?code=");
	if(!p)
		p = strstr(redirect, "&code=");
	if(!p)
	{
		// allow pasting the bare code
		if(strchr(redirect, '/') || strchr(redirect, '='))
			return false;
		snprintf(code, code_size, "%s", redirect);
		return *code != '\0';
	}
	p += 6;
	size_t n = 0;
	while(*p && *p != '&' && !isspace((unsigned char)*p) && n + 1 < code_size)
		code[n++] = *p++;
	code[n] = '\0';
	return n > 0;
}

static void open_browser(const char *url)
{
	pid_t pid;
	char *argv[] = { "open", (char *)url, NULL };
	if(posix_spawnp(&pid, "open", NULL, NULL, argv, environ) == 0)
		waitpid(pid, NULL, 0);
}

static bool account_id_to_b64(uint64_t user_id, char *out, size_t out_size)
{
	uint8_t bytes[8];
	for(int i = 0; i < 8; i++)
		bytes[i] = (uint8_t)(user_id >> (8 * i));
	return chiaki_base64_encode(bytes, sizeof(bytes), out, out_size) == CHIAKI_ERR_SUCCESS;
}

static void login_usage(void)
{
	printf(
		"Usage: chiaki-ctl login [--no-browser] [--account-id BASE64]\n"
		"\n"
		"Signs in to PSN once to look up your account id, which PS5 registration needs.\n"
		"Only the account id is saved; the access token is discarded.\n"
		"\n"
		"  --no-browser          Print the sign-in URL instead of opening it\n"
		"  --account-id BASE64   Skip sign-in and save a known account id\n");
}

int cmd_login(Cfg *cfg, int argc, char *argv[])
{
	static struct option opts[] = {
		{ "no-browser", no_argument, NULL, 'n' },
		{ "account-id", required_argument, NULL, 'a' },
		{ "help", no_argument, NULL, 'h' },
		{ 0 }
	};
	bool browser = true;
	const char *manual = NULL;
	int c;
	optind = 1;
	while((c = getopt_long(argc, argv, "na:h", opts, NULL)) != -1)
	{
		switch(c)
		{
			case 'n': browser = false; break;
			case 'a': manual = optarg; break;
			case 'h': login_usage(); return 0;
			default: login_usage(); return 1;
		}
	}

	if(manual)
	{
		uint8_t raw[16];
		size_t raw_size = sizeof(raw);
		if(chiaki_base64_decode(manual, strlen(manual), raw, &raw_size) != CHIAKI_ERR_SUCCESS || raw_size != 8)
		{
			fprintf(stderr, "Account id must be base64 of 8 bytes.\n");
			return 1;
		}
		cfg_set(cfg, "psn", "account_id", manual);
		if(!cfg_save(cfg))
		{
			fprintf(stderr, "Failed to write %s\n", cfg->path);
			return 1;
		}
		printf("Saved account id.\n");
		return 0;
	}

	printf("1. Sign in to PlayStation Network in the browser:\n\n   %s\n\n", PSN_AUTHORIZE_URL);
	if(browser)
		open_browser(PSN_AUTHORIZE_URL);
	printf("2. After signing in you land on a page that says \"redirect\".\n"
	       "   Copy that page's full URL from the address bar and paste it here:\n\n> ");
	fflush(stdout);

	char line[4096];
	if(!fgets(line, sizeof(line), stdin))
		return 1;
	char code[512];
	if(!extract_code(line, code, sizeof(code)))
	{
		fprintf(stderr, "No ?code= found in what was pasted.\n");
		return 1;
	}

	curl_global_init(CURL_GLOBAL_DEFAULT);
	int ret = 1;
	Buf resp = { 0 };
	long status = 0;
	char body[2048];
	snprintf(body, sizeof(body),
		"grant_type=authorization_code&code=%s&scope=psn:clientapp%%20referenceDataService:countryConfig.read%%20pushNotification:webSocket.desktop.connect%%20sessionManager:remotePlaySession.system.update&redirect_uri=" PSN_REDIRECT,
		code);
	if(!http(PSN_TOKEN_URL, body, &resp, &status))
		goto out;
	char token[1024];
	if(status != 200 || !json_get(resp.data ? resp.data : "", "access_token", token, sizeof(token)))
	{
		fprintf(stderr, "Token exchange failed (HTTP %ld). The code is single-use and expires quickly; run login again.\n", status);
		goto out;
	}
	free(resp.data);
	resp.data = NULL;

	char url[2048];
	snprintf(url, sizeof(url), "%s/%s", PSN_TOKEN_URL, token);
	memset(token, 0, sizeof(token));
	if(!http(url, NULL, &resp, &status))
		goto out;
	char user_id[64], online_id[64] = "";
	if(status != 200 || !json_get(resp.data ? resp.data : "", "user_id", user_id, sizeof(user_id)))
	{
		fprintf(stderr, "Account lookup failed (HTTP %ld).\n", status);
		goto out;
	}
	json_get(resp.data, "online_id", online_id, sizeof(online_id));

	char b64[32];
	if(!account_id_to_b64(strtoull(user_id, NULL, 10), b64, sizeof(b64)))
		goto out;
	cfg_set(cfg, "psn", "account_id", b64);
	if(*online_id)
		cfg_set(cfg, "psn", "online_id", online_id);
	if(!cfg_save(cfg))
	{
		fprintf(stderr, "Failed to write %s\n", cfg->path);
		goto out;
	}
	printf("\nSigned in%s%s. Account id %s saved to %s\n", *online_id ? " as " : "", online_id, b64, cfg->path);
	ret = 0;
out:
	free(resp.data);
	curl_global_cleanup();
	return ret;
}

bool psn_account_id_resolve(Cfg *cfg, const char *override_b64, uint8_t out[8])
{
	const char *b64 = override_b64 ? override_b64 : cfg_get(cfg, "psn", "account_id", NULL);
	if(!b64)
		return false;
	uint8_t raw[16];
	size_t raw_size = sizeof(raw);
	if(chiaki_base64_decode(b64, strlen(b64), raw, &raw_size) != CHIAKI_ERR_SUCCESS || raw_size != 8)
		return false;
	memcpy(out, raw, 8);
	return true;
}
