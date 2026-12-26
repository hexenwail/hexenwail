/* Hexen II-specific socket options, host errors and interface scan facts.
 * Shared UDP constants and address layout checks are in net_udp_socket_target.c.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 Hexenwail contributors.
 */
#include "q_stdinc.h"
#include "arch_def.h"
#include "net_sys.h"

#include <stddef.h>

#if defined(PLATFORM_WINDOWS)
/* Native storage remains opaque to Rust. H2 and HexenWorld acquire and
 * release their own Winsock references, even in the integrated client. */
WSADATA winsockdata;
const int H2UDP_MSG_PEEK = MSG_PEEK;
int H2UDP_Startup(void) { return WSAStartup(MAKEWORD(1, 1), &winsockdata); }

#if !defined(_USE_WINSOCK2)
extern INT_PTR PASCAL H2UDP_BlockingHook(void);
static void install_hook(void) { WSASetBlockingHook(H2UDP_BlockingHook); }
static void remove_hook(void) { WSAUnhookBlockingHook(); }
static void cancel_call(void) { WSACancelBlockingCall(); }
static int pump_message(void)
{
	MSG msg;
	BOOL found = PeekMessage(&msg, NULL, 0, 0, PM_REMOVE);
	if (found) {
		TranslateMessage(&msg);
		DispatchMessage(&msg);
	}
	return found;
}
static const struct h2udp_hooks {
	void (*install)(void);
	void (*remove)(void);
	void (*cancel)(void);
	int (*pump)(void);
} hooks = { install_hook, remove_hook, cancel_call, pump_message };
const struct h2udp_hooks *const H2UDP_Hooks = &hooks;
#else
const struct h2udp_hooks *const H2UDP_Hooks = NULL;
#endif

#elif defined(PLATFORM_UNIX) && !defined(__EMSCRIPTEN__)
/* SIOCGIFCONF/SIOCGIFADDR live in <net/if.h> on the platforms that have them;
 * net_sys.h has already pulled in <sys/ioctl.h>, <sys/socket.h>,
 * <netinet/in.h> and <netdb.h>.  The browser build has no network interface
 * to enumerate and no net/if.h, which is why it is excluded here rather than
 * left to fail.
 *
 * The macro below, not SIOCGIFCONF alone, is what gates the scan further
 * down.  Emscripten defines SIOCGIFCONF but leaves struct ifreq incomplete,
 * so gating on the macro compiled sizeof(struct ifreq) against an incomplete
 * type and broke the web build.  The header being present is the condition
 * that actually makes the scan expressible. */
#include <net/if.h>
#define H2UDP_HAVE_IFSCAN_HEADER 1
#endif

int H2UDP_SOL_SOCKET(void) { return SOL_SOCKET; }
int H2UDP_SO_BROADCAST(void) { return SO_BROADCAST; }

#ifndef PLATFORM_WINDOWS
/* --- ioctl requests ------------------------------------------------------- */

#if defined(FIONREAD)
unsigned long H2UDP_FIONREAD(void) { return (unsigned long) FIONREAD; }
#else
/* No FIONREAD means CheckNewConnections cannot poll for a pending packet; the
 * Rust side reads 0 as "unsupported" rather than inventing a number. */
unsigned long H2UDP_FIONREAD(void) { return 0; }
#endif

/* h_errno is a macro on glibc (*__h_errno_location()) and on the BSDs
 * (*__h_errno()), and some old EMX SDKs have no hstrerror at all -- net_sys.h
 * already defines that fallback. */
#if defined(__EMSCRIPTEN__)
/* The browser build never resolves a host name (there is no DNS), so there is
 * nothing to report through h_errno. */
const char *H2UDP_host_error_string(void) { return strerror(errno); }
#else
const char *H2UDP_host_error_string(void) { return hstrerror(h_errno); }
#endif

/* --- interface scan ------------------------------------------------------- */

#if defined(H2UDP_HAVE_IFSCAN_HEADER) && defined(SIOCGIFCONF) && defined(SIOCGIFADDR)
int H2UDP_has_ifscan(void) { return 1; }
unsigned long H2UDP_SIOCGIFCONF(void) { return (unsigned long) SIOCGIFCONF; }
unsigned long H2UDP_SIOCGIFADDR(void) { return (unsigned long) SIOCGIFADDR; }
int H2UDP_ifreq_sizeof(void) { return (int) sizeof(struct ifreq); }
int H2UDP_ifreq_name_offset(void) { return (int) offsetof(struct ifreq, ifr_name); }
int H2UDP_ifreq_addr_offset(void) { return (int) offsetof(struct ifreq, ifr_addr); }
int H2UDP_ifconf_sizeof(void) { return (int) sizeof(struct ifconf); }
int H2UDP_ifconf_len_offset(void) { return (int) offsetof(struct ifconf, ifc_len); }
int H2UDP_ifconf_buf_offset(void) { return (int) offsetof(struct ifconf, ifc_buf); }
#else
int H2UDP_has_ifscan(void) { return 0; }
unsigned long H2UDP_SIOCGIFCONF(void) { return 0; }
unsigned long H2UDP_SIOCGIFADDR(void) { return 0; }
int H2UDP_ifreq_sizeof(void) { return 0; }
int H2UDP_ifreq_name_offset(void) { return 0; }
int H2UDP_ifreq_addr_offset(void) { return 0; }
int H2UDP_ifconf_sizeof(void) { return 0; }
int H2UDP_ifconf_len_offset(void) { return 0; }
int H2UDP_ifconf_buf_offset(void) { return 0; }
#endif
#endif /* !PLATFORM_WINDOWS */
