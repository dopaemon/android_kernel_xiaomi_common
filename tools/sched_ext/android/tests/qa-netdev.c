// SPDX-License-Identifier: GPL-2.0-only
/* Give /qa-init a multiqueue dummy device. Leave the link down. */
#include <errno.h>
#include <linux/rtnetlink.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

#define IFNAME "dctest0"
#define KIND "dummy"

int main(void)
{
	const struct sockaddr_nl kernel = { .nl_family = AF_NETLINK };
	const struct {
		struct nlmsghdr hdr;
		struct ifinfomsg ifi;
		struct rtattr name;
		char ifname[RTA_ALIGN(sizeof(IFNAME))];
		struct rtattr tx;
		__u32 tx_count;
		struct rtattr rx;
		__u32 rx_count;
		struct rtattr info;
		struct rtattr kind;
		char driver[RTA_ALIGN(sizeof(KIND))];
	} req = {
		.hdr.nlmsg_len = sizeof(req),
		.hdr.nlmsg_type = RTM_NEWLINK,
		.hdr.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE | NLM_F_EXCL,
		.hdr.nlmsg_seq = 1,
		.name = { RTA_LENGTH(sizeof(IFNAME)), IFLA_IFNAME },
		.ifname = IFNAME,
		.tx = { RTA_LENGTH(sizeof(__u32)), IFLA_NUM_TX_QUEUES },
		.tx_count = 2,
		.rx = { RTA_LENGTH(sizeof(__u32)), IFLA_NUM_RX_QUEUES },
		.rx_count = 2,
		.info = { RTA_LENGTH(RTA_SPACE(sizeof(KIND))), IFLA_LINKINFO | NLA_F_NESTED },
		.kind = { RTA_LENGTH(sizeof(KIND)), IFLA_INFO_KIND },
		.driver = KIND,
	};
	struct {
		struct nlmsghdr hdr;
		struct nlmsgerr ack;
	} reply;
	ssize_t len;
	int fd;

	if (getppid() != 1 || access("/qa-init", X_OK))
		return 1;
	fd = socket(AF_NETLINK, SOCK_RAW, NETLINK_ROUTE);
	if (fd < 0 || sendto(fd, &req, sizeof(req), 0,
			     (const struct sockaddr *)&kernel, sizeof(kernel)) < 0) {
		perror("qa-netdev");
		return 1;
	}
	/* Errors may echo the request after the fixed acknowledgement. */
	len = recv(fd, &reply, sizeof(reply), 0);
	if (len < 0) {
		perror("recv");
		return 1;
	}
	close(fd);
	if (len != sizeof(reply) || reply.hdr.nlmsg_len < sizeof(reply) ||
	    reply.hdr.nlmsg_type != NLMSG_ERROR || reply.hdr.nlmsg_seq != req.hdr.nlmsg_seq)
		return 1;
	if (reply.ack.error) {
		errno = -reply.ack.error;
		perror("RTM_NEWLINK dctest0");
		return 1;
	}
	return 0;
}
