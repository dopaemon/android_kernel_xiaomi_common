/* SPDX-License-Identifier: (GPL-2.0 WITH Linux-syscall-note) OR MIT */
/*
 * Copyright (C) 2015-2019 Jason A. Donenfeld <Jason@zx2c4.com>. All Rights Reserved.
 *
 * Documentation
 * =============
 *
 * The below enums and macros are for interfacing with AmneziaWG, using generic
 * netlink, with family AWG_GENL_NAME and version AWG_GENL_VERSION. It defines two
 * methods: get and set. Note that while they share many common attributes,
 * these two functions actually accept a slightly different set of inputs and
 * outputs.
 *
 * AWG_CMD_GET_DEVICE
 * -----------------
 *
 * May only be called via NLM_F_REQUEST | NLM_F_DUMP. The command should contain
 * one but not both of:
 *
 *    AWGDEVICE_A_IFINDEX: NLA_U32
 *    AWGDEVICE_A_IFNAME: NLA_NUL_STRING, maxlen IFNAMSIZ - 1
 *
 * The kernel will then return several messages (NLM_F_MULTI) containing the
 * following tree of nested items:
 *
 *    AWGDEVICE_A_IFINDEX: NLA_U32
 *    AWGDEVICE_A_IFNAME: NLA_NUL_STRING, maxlen IFNAMSIZ - 1
 *    AWGDEVICE_A_PRIVATE_KEY: NLA_EXACT_LEN, len AWG_KEY_LEN
 *    AWGDEVICE_A_PUBLIC_KEY: NLA_EXACT_LEN, len AWG_KEY_LEN
 *    AWGDEVICE_A_LISTEN_PORT: NLA_U16
 *    AWGDEVICE_A_FWMARK: NLA_U32
 *    AWGDEVICE_A_PEERS: NLA_NESTED
 *        0: NLA_NESTED
 *            AWGPEER_A_PUBLIC_KEY: NLA_EXACT_LEN, len AWG_KEY_LEN
 *            AWGPEER_A_PRESHARED_KEY: NLA_EXACT_LEN, len AWG_KEY_LEN
 *            AWGPEER_A_ENDPOINT: NLA_MIN_LEN(struct sockaddr), struct sockaddr_in or struct sockaddr_in6
 *            AWGPEER_A_PERSISTENT_KEEPALIVE_INTERVAL: NLA_U16
 *            AWGPEER_A_LAST_HANDSHAKE_TIME: NLA_EXACT_LEN, struct __kernel_timespec
 *            AWGPEER_A_RX_BYTES: NLA_U64
 *            AWGPEER_A_TX_BYTES: NLA_U64
 *            AWGPEER_A_ALLOWEDIPS: NLA_NESTED
 *                0: NLA_NESTED
 *                    AWGALLOWEDIP_A_FAMILY: NLA_U16
 *                    AWGALLOWEDIP_A_IPADDR: NLA_MIN_LEN(struct in_addr), struct in_addr or struct in6_addr
 *                    AWGALLOWEDIP_A_CIDR_MASK: NLA_U8
 *                0: NLA_NESTED
 *                    ...
 *                0: NLA_NESTED
 *                    ...
 *                ...
 *            AWGPEER_A_PROTOCOL_VERSION: NLA_U32
 *        0: NLA_NESTED
 *            ...
 *        ...
 *
 * It is possible that all of the allowed IPs of a single peer will not
 * fit within a single netlink message. In that case, the same peer will
 * be written in the following message, except it will only contain
 * AWGPEER_A_PUBLIC_KEY and AWGPEER_A_ALLOWEDIPS. This may occur several
 * times in a row for the same peer. It is then up to the receiver to
 * coalesce adjacent peers. Likewise, it is possible that all peers will
 * not fit within a single message. So, subsequent peers will be sent
 * in following messages, except those will only contain AWGDEVICE_A_IFNAME
 * and AWGDEVICE_A_PEERS. It is then up to the receiver to coalesce these
 * messages to form the complete list of peers.
 *
 * Since this is an NLA_F_DUMP command, the final message will always be
 * NLMSG_DONE, even if an error occurs. However, this NLMSG_DONE message
 * contains an integer error code. It is either zero or a negative error
 * code corresponding to the errno.
 *
 * AWG_CMD_SET_DEVICE
 * -----------------
 *
 * May only be called via NLM_F_REQUEST. The command should contain the
 * following tree of nested items, containing one but not both of
 * AWGDEVICE_A_IFINDEX and AWGDEVICE_A_IFNAME:
 *
 *    AWGDEVICE_A_IFINDEX: NLA_U32
 *    AWGDEVICE_A_IFNAME: NLA_NUL_STRING, maxlen IFNAMSIZ - 1
 *    AWGDEVICE_A_FLAGS: NLA_U32, 0 or AWGDEVICE_F_REPLACE_PEERS if all current
 *                      peers should be removed prior to adding the list below.
 *    AWGDEVICE_A_PRIVATE_KEY: len AWG_KEY_LEN, all zeros to remove
 *    AWGDEVICE_A_LISTEN_PORT: NLA_U16, 0 to choose randomly
 *    AWGDEVICE_A_FWMARK: NLA_U32, 0 to disable
 *    AWGDEVICE_A_PEERS: NLA_NESTED
 *        0: NLA_NESTED
 *            AWGPEER_A_PUBLIC_KEY: len AWG_KEY_LEN
 *            AWGPEER_A_FLAGS: NLA_U32, 0 and/or AWGPEER_F_REMOVE_ME if the
 *                            specified peer should not exist at the end of the
 *                            operation, rather than added/updated and/or
 *                            AWGPEER_F_REPLACE_ALLOWEDIPS if all current allowed
 *                            IPs of this peer should be removed prior to adding
 *                            the list below and/or AWGPEER_F_UPDATE_ONLY if the
 *                            peer should only be set if it already exists.
 *            AWGPEER_A_PRESHARED_KEY: len AWG_KEY_LEN, all zeros to remove
 *            AWGPEER_A_ENDPOINT: struct sockaddr_in or struct sockaddr_in6
 *            AWGPEER_A_PERSISTENT_KEEPALIVE_INTERVAL: NLA_U16, 0 to disable
 *            AWGPEER_A_ALLOWEDIPS: NLA_NESTED
 *                0: NLA_NESTED
 *                    AWGALLOWEDIP_A_FAMILY: NLA_U16
 *                    AWGALLOWEDIP_A_IPADDR: struct in_addr or struct in6_addr
 *                    AWGALLOWEDIP_A_CIDR_MASK: NLA_U8
 *                    AWGALLOWEDIP_A_FLAGS: NLA_U32, AWGALLOWEDIP_F_REMOVE_ME if
 *                                         the specified IP should be removed;
 *                                         otherwise, this IP will be added if
 *                                         it is not already present.
 *                0: NLA_NESTED
 *                    ...
 *                0: NLA_NESTED
 *                    ...
 *                ...
 *            AWGPEER_A_PROTOCOL_VERSION: NLA_U32, should not be set or used at
 *                                       all by most users of this API, as the
 *                                       most recent protocol will be used when
 *                                       this is unset. Otherwise, must be set
 *                                       to 1.
 *            AWGPEER_A_ADVANCED_SECURITY: flag indicating that advanced security
 *                                       techniques provided by AmneziaWG should
 *                                       be used.
 *        0: NLA_NESTED
 *            ...
 *        ...
 *
 * It is possible that the amount of configuration data exceeds that of
 * the maximum message length accepted by the kernel. In that case, several
 * messages should be sent one after another, with each successive one
 * filling in information not contained in the prior. Note that if
 * AWGDEVICE_F_REPLACE_PEERS is specified in the first message, it probably
 * should not be specified in fragments that come after, so that the list
 * of peers is only cleared the first time but appended after. Likewise for
 * peers, if AWGPEER_F_REPLACE_ALLOWEDIPS is specified in the first message
 * of a peer, it likely should not be specified in subsequent fragments.
 *
 * If an error occurs, NLMSG_ERROR will reply containing an errno.
 *
 * AWG_CMD_UNKNOWN_PEER
 * ----------------------
 *
 * This command is sent on the multicast group AWG_MULTICAST_GROUP_AUTH
 * when the initiation message received from a peer with an unknown public
 * key.
 * The kernel will send a single message containing the
 * following tree of nested items:
 *
 *    AWGDEVICE_A_IFINDEX: NLA_U32
 *    AWGDEVICE_A_IFNAME: NLA_NUL_STRING, maxlen IFNAMSIZ - 1
 *    AWGDEVICE_A_PEER: NLA_NESTED
 *        AWGPEER_A_PUBLIC_KEY: NLA_EXACT_LEN, len AWG_KEY_LEN
 *        AWGPEER_A_ENDPOINT: NLA_MIN_LEN(struct sockaddr), struct sockaddr_in or struct sockaddr_in6
 *        AWGPEER_A_ADVANCED_SECURITY: flag indicating that advanced security
 *                                    techniques provided by AmneziaWG should
 *                                    be used.
 *
 */

#ifndef _UAPI_LINUX_AMNEZIAWG_H
#define _UAPI_LINUX_AMNEZIAWG_H

#define AWG_GENL_NAME "amneziawg"
#define AWG_GENL_VERSION 3

#define AWG_KEY_LEN 32

#define AWG_MULTICAST_GROUP_AUTH "auth"

enum awg_cmd {
	AWG_CMD_GET_DEVICE,
	AWG_CMD_SET_DEVICE,
	AWG_CMD_UNKNOWN_PEER,
	__AWG_CMD_MAX
};
#define AWG_CMD_MAX (__AWG_CMD_MAX - 1)

enum awgdevice_flag {
	AWGDEVICE_F_REPLACE_PEERS = 1U << 0,
	__AWGDEVICE_F_ALL = AWGDEVICE_F_REPLACE_PEERS
};
enum awgdevice_attribute {
	AWGDEVICE_A_UNSPEC,
	AWGDEVICE_A_IFINDEX,
	AWGDEVICE_A_IFNAME,
	AWGDEVICE_A_PRIVATE_KEY,
	AWGDEVICE_A_PUBLIC_KEY,
	AWGDEVICE_A_FLAGS,
	AWGDEVICE_A_LISTEN_PORT,
	AWGDEVICE_A_FWMARK,
	AWGDEVICE_A_PEERS,
	AWGDEVICE_A_JC,
	AWGDEVICE_A_JMIN,
	AWGDEVICE_A_JMAX,
	AWGDEVICE_A_S1,
	AWGDEVICE_A_S2,
	AWGDEVICE_A_H1,
	AWGDEVICE_A_H2,
	AWGDEVICE_A_H3,
	AWGDEVICE_A_H4,
	AWGDEVICE_A_PEER,
	AWGDEVICE_A_S3,
	AWGDEVICE_A_S4,
	AWGDEVICE_A_I1,
	AWGDEVICE_A_I2,
	AWGDEVICE_A_I3,
	AWGDEVICE_A_I4,
	AWGDEVICE_A_I5,
	AWGDEVICE_A_HEADER_PROTECTION_KEY,
	AWGDEVICE_A_CONTENT_PADDING_ADDITION,
	AWGDEVICE_A_REKEY_AFTER_TIME,
	AWGDEVICE_A_REKEY_TIMEOUT,
	AWGDEVICE_A_REJECT_AFTER_TIME,
	AWGDEVICE_A_KEEPALIVE_TIMEOUT,
	AWGDEVICE_A_MAX_HANDSHAKE_ATTEMPTS,
	AWGDEVICE_A_RANDOM_TRAILERS,
	AWGDEVICE_A_DISABLE_COOKIES,
	__AWGDEVICE_A_LAST
};
#define AWGDEVICE_A_MAX (__AWGDEVICE_A_LAST - 1)

enum awgpeer_flag {
	AWGPEER_F_REMOVE_ME = 1U << 0,
	AWGPEER_F_REPLACE_ALLOWEDIPS = 1U << 1,
	AWGPEER_F_UPDATE_ONLY = 1U << 2,
	AWGPEER_F_HAS_ADVANCED_SECURITY = 1U << 3,
	__AWGPEER_F_ALL = AWGPEER_F_REMOVE_ME | AWGPEER_F_REPLACE_ALLOWEDIPS |
			 AWGPEER_F_UPDATE_ONLY | AWGPEER_F_HAS_ADVANCED_SECURITY
};
enum awgpeer_attribute {
	AWGPEER_A_UNSPEC,
	AWGPEER_A_PUBLIC_KEY,
	AWGPEER_A_PRESHARED_KEY,
	AWGPEER_A_FLAGS,
	AWGPEER_A_ENDPOINT,
	AWGPEER_A_PERSISTENT_KEEPALIVE_INTERVAL,
	AWGPEER_A_LAST_HANDSHAKE_TIME,
	AWGPEER_A_RX_BYTES,
	AWGPEER_A_TX_BYTES,
	AWGPEER_A_ALLOWEDIPS,
	AWGPEER_A_PROTOCOL_VERSION,
	AWGPEER_A_ADVANCED_SECURITY,
	__AWGPEER_A_LAST
};
#define AWGPEER_A_MAX (__AWGPEER_A_LAST - 1)

enum awgallowedip_flag {
	AWGALLOWEDIP_F_REMOVE_ME = 1U << 0,
	__AWGALLOWEDIP_F_ALL = AWGALLOWEDIP_F_REMOVE_ME
};
enum awgallowedip_attribute {
	AWGALLOWEDIP_A_UNSPEC,
	AWGALLOWEDIP_A_FAMILY,
	AWGALLOWEDIP_A_IPADDR,
	AWGALLOWEDIP_A_CIDR_MASK,
	AWGALLOWEDIP_A_FLAGS,
	__AWGALLOWEDIP_A_LAST
};
#define AWGALLOWEDIP_A_MAX (__AWGALLOWEDIP_A_LAST - 1)

#endif /* _UAPI_LINUX_AMNEZIAWG_H */
