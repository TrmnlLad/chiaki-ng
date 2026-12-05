// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#include "compat.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <shellapi.h>
#else
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

void compat_sleep_ms(uint32_t ms)
{
#ifdef _WIN32
	Sleep(ms);
#else
	usleep((useconds_t)ms * 1000);
#endif
}

const char *compat_config_dir(void)
{
	static char dir[1024];
	const char *env = getenv("CHIAKI_CTL_DIR");
	if(env && *env)
	{
		snprintf(dir, sizeof(dir), "%s", env);
		return dir;
	}
#ifdef _WIN32
	const char *appdata = getenv("APPDATA");
	snprintf(dir, sizeof(dir), "%s\\chiaki-ctl", appdata && *appdata ? appdata : ".");
#else
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	if(xdg && *xdg)
		snprintf(dir, sizeof(dir), "%s/chiaki-ctl", xdg);
	else
		snprintf(dir, sizeof(dir), "%s/.config/chiaki-ctl", home && *home ? home : ".");
#endif
	return dir;
}

static bool is_sep(char c)
{
#ifdef _WIN32
	return c == '/' || c == '\\';
#else
	return c == '/';
#endif
}

static bool mkdir_one(const char *path)
{
#ifdef _WIN32
	int r = _mkdir(path);
#else
	int r = mkdir(path, 0700);
#endif
	return r == 0 || errno == EEXIST;
}

bool compat_mkdirs(const char *dir)
{
	char buf[1024];
	snprintf(buf, sizeof(buf), "%s", dir);
	size_t len = strlen(buf);
	for(size_t i = 1; i < len; i++)
	{
		if(!is_sep(buf[i]) || buf[i - 1] == ':')
			continue;
		char c = buf[i];
		buf[i] = '\0';
		mkdir_one(buf);
		buf[i] = c;
	}
	return mkdir_one(buf);
}

bool compat_file_exists(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0;
}

bool compat_write_file_atomic(const char *path, const char *data, size_t size, bool private_file)
{
	char tmp[1100];
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
#ifdef _WIN32
	// %APPDATA% is already per-user; the ACL inherited from it keeps other users out
	(void)private_file;
	FILE *f = fopen(tmp, "wb");
	if(!f)
		return false;
	bool ok = fwrite(data, 1, size, f) == size;
	ok = fclose(f) == 0 && ok;
	if(ok)
		ok = MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
	if(!ok)
		remove(tmp);
	return ok;
#else
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, private_file ? 0600 : 0644);
	if(fd < 0)
		return false;
	bool ok = true;
	size_t off = 0;
	while(off < size)
	{
		ssize_t w = write(fd, data + off, size - off);
		if(w <= 0)
		{
			ok = false;
			break;
		}
		off += (size_t)w;
	}
	ok = close(fd) == 0 && ok;
	if(ok)
		ok = rename(tmp, path) == 0;
	if(!ok)
		unlink(tmp);
	return ok;
#endif
}

void compat_open_url(const char *url)
{
#ifdef _WIN32
	ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
#else
	const char *opener =
#ifdef __APPLE__
		"open";
#else
		getenv("WSL_DISTRO_NAME") ? "wslview" : "xdg-open";
#endif
	pid_t pid;
	char *argv[] = { (char *)opener, (char *)url, NULL };
	if(posix_spawnp(&pid, opener, NULL, NULL, argv, environ) == 0)
		waitpid(pid, NULL, 0);
#endif
}

void compat_console_init(void)
{
#ifdef _WIN32
	SetConsoleOutputCP(CP_UTF8);
	setvbuf(stdout, NULL, _IONBF, 0);
#endif
}
