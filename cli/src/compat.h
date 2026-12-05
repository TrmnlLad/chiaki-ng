// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#ifndef CHIAKI_CTL_COMPAT_H
#define CHIAKI_CTL_COMPAT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

void compat_sleep_ms(uint32_t ms);

/**
 * Directory for chiaki-ctl files, without trailing separator:
 * $CHIAKI_CTL_DIR, else %APPDATA%\chiaki-ctl on Windows, $XDG_CONFIG_HOME/chiaki-ctl or ~/.config/chiaki-ctl elsewhere.
 */
const char *compat_config_dir(void);

bool compat_mkdirs(const char *dir);

/**
 * Writes data to path through a temp file and an atomic replace.
 * private_file restricts the file to the current user.
 */
bool compat_write_file_atomic(const char *path, const char *data, size_t size, bool private_file);

bool compat_file_exists(const char *path);

void compat_open_url(const char *url);

/**
 * Makes the console print UTF-8 and handle Ctrl+C sanely; no-op off Windows.
 */
void compat_console_init(void);

#endif
