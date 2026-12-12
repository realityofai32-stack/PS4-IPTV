/* PS4 network constants for libtorrent + Boost.Asio (NG27; forced in front of every engine source with -include).
 *
 * The OpenOrbis headers are musl's (Linux) with the FreeBSD values patched in for errno, SOL_SOCKET / SO_*, AF_*,
 * fcntl and poll - but not for the IPPROTO_IP / IPPROTO_IPV6 / IPPROTO_TCP option names, the ioctl numbers, MSG_*
 * and SOCK_CLOEXEC. The console's kernel is FreeBSD 9-based: a Linux number there names another option, e.g.
 *   IP_TTL 2 = FreeBSD IP_HDRINCL (the caller would have to write the IP header), IP_TOS 1 = IP_OPTIONS,
 *   TCP_KEEPIDLE 4 = TCP_NOPUSH (sends held back), MSG_NOSIGNAL 0x4000 = MSG_NBIO (SIGPIPE not suppressed: the app's
 *   crash guard treats SIGPIPE as fatal), FIONBIO is not defined at all (only LINUX_FIONBIO).
 * Values below are FreeBSD 9.0's (sys/netinet/in.h, sys/netinet6/in6.h, sys/sys/socket.h, sys/sys/filio.h,
 * release/9.0.0). Options FreeBSD does not have are removed, so the code takes its portable path. The audit that
 * produced this list: build/v7-ng27-work/tools/const_audit.py (every macro libtorrent / Asio name, PS4 vs FreeBSD).
 * getaddrinfo / AI_* / EAI_* / NI_* are musl's own user-space resolver (sceNetGetDnsInfo for the servers): its own
 * values are right and stay. */

#ifndef V7_PS4_NET_COMPAT_H
#define V7_PS4_NET_COMPAT_H

#if defined(__ORBIS__)

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <fcntl.h>
#include <time.h>

/* ---- clocks: CLOCK_MONOTONIC is 1 in the headers = FreeBSD CLOCK_VIRTUAL (process CPU time). Asio's event
 * (pthread_condattr_setclock + clock_gettime for timed waits) must use FreeBSD's CLOCK_MONOTONIC, 4 - the clock
 * src/platform/clock.cpp uses on the console. */
#undef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC 4

/* ---- IPPROTO_IP options */
#undef IP_TOS
#define IP_TOS 3
#undef IP_TTL
#define IP_TTL 4
#undef IP_MULTICAST_IF
#define IP_MULTICAST_IF 9
#undef IP_MULTICAST_TTL
#define IP_MULTICAST_TTL 10
#undef IP_MULTICAST_LOOP
#define IP_MULTICAST_LOOP 11
#undef IP_ADD_MEMBERSHIP
#define IP_ADD_MEMBERSHIP 12
#undef IP_DROP_MEMBERSHIP
#define IP_DROP_MEMBERSHIP 13
#undef IP_DONTFRAG
#define IP_DONTFRAG 67
/* Linux only */
#undef IP_MTU_DISCOVER
#undef IP_PMTUDISC_DONT
#undef IP_PMTUDISC_WANT
#undef IP_PMTUDISC_DO
#undef IP_PMTUDISC_PROBE
#undef IP_UNICAST_IF
#undef IP_PKTINFO
#undef IP_RECVERR

/* ---- IPPROTO_IPV6 options */
#undef IPV6_UNICAST_HOPS
#define IPV6_UNICAST_HOPS 4
#undef IPV6_MULTICAST_IF
#define IPV6_MULTICAST_IF 9
#undef IPV6_MULTICAST_HOPS
#define IPV6_MULTICAST_HOPS 10
#undef IPV6_MULTICAST_LOOP
#define IPV6_MULTICAST_LOOP 11
#undef IPV6_JOIN_GROUP
#define IPV6_JOIN_GROUP 12
#undef IPV6_LEAVE_GROUP
#define IPV6_LEAVE_GROUP 13
#undef IPV6_V6ONLY
#define IPV6_V6ONLY 27
#undef IPV6_TCLASS
#define IPV6_TCLASS 61
#undef IPV6_UNICAST_IF
#undef IPV6_RECVPKTINFO
#undef IPV6_PKTINFO
#undef IPV6_MTU_DISCOVER
#undef IPV6_RECVERR

/* ---- IPPROTO_TCP: FreeBSD 9.0 has none of these */
#undef TCP_KEEPIDLE
#undef TCP_KEEPINTVL
#undef TCP_KEEPCNT
#undef TCP_NOTSENT_LOWAT
#undef TCP_QUICKACK
#undef TCP_CORK
#undef TCP_USER_TIMEOUT
#undef TCP_FASTOPEN

/* ---- send / recv flags */
#undef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0x20000
#undef MSG_TRUNC
#define MSG_TRUNC 0x10
#undef MSG_EOR
#define MSG_EOR 0x8

/* ---- socket flags / options */
#undef SOCK_CLOEXEC
#undef SOCK_NONBLOCK
#undef SO_BINDTODEVICE
#ifndef SO_NOSIGPIPE
#define SO_NOSIGPIPE 0x0800
#endif

/* ---- ioctl (FreeBSD sys/filio.h); interface ioctls are left undefined (no interface enumeration on PS4) */
#undef FIONBIO
#define FIONBIO 0x8004667eUL
#undef FIONREAD
#define FIONREAD 0x4004667fUL
#undef SIOCATMARK
#define SIOCATMARK 0x40047307UL
#undef SIOCGIFCONF
#undef SIOCGIFFLAGS
#undef SIOCGIFNETMASK
#undef SIOCGIFMTU
#undef SIOCGIFADDR
#undef SIOCGIFHWADDR

#endif /* __ORBIS__ */
#endif /* V7_PS4_NET_COMPAT_H */
