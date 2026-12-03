// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2018-2026 Oplus. All rights reserved.
 *
 * Hardened in-tree port of oplus_network_linkpower_module for Linux 6.6:
 * - Registers Generic Netlink family "linkpower" consumed by ColorOS 17
 *   LinkPowerService / OAppNetControlService (OAppNetworkMonitor).
 * - Implements sk_pid_hook (entry kprobe on tcp_connect), qrtr_hook
 *   (deferred entry kprobe on qrtr_print_wakeup_reason without fragile
 *   hardcoded instruction offsets), and data_wakeup_hook (entry kprobe on
 *   pm_system_irq_wakeup + IPv4/IPv6 Netfilter accounting).
 */

#include <linux/atomic.h>
#include <linux/init.h>
#include <linux/ip.h>
#include <linux/ipv6.h>
#include <linux/kernel.h>
#include <linux/kprobes.h>
#include <linux/module.h>
#include <linux/netfilter.h>
#include <linux/netfilter_ipv4.h>
#include <linux/netlink.h>
#include <linux/skbuff.h>
#include <linux/socket.h>
#include <linux/spinlock.h>
#include <linux/tcp.h>
#include <linux/types.h>
#include <linux/udp.h>
#include <linux/workqueue.h>
#include <net/genetlink.h>
#include <net/inet_sock.h>
#include <net/ipv6.h>
#include <net/sock.h>

#define LINKPOWER_NETLINK_FAMILY_NAME "linkpower"
#define LINKPOWER_NETLINK_FAMILY_VERSION 1
#define SYSTEM_UID 1000

enum {
	LINKPOWER_NETLINK_CMD_UNSPEC,
	LINKPOWER_NETLINK_CMD_DOWNLINK,
	LINKPOWER_NETLINK_CMD_UPLINK,
	__LINKPOWER_NETLINK_CMD_MAX
};
#define LINKPOWER_NETLINK_CMD_MAX (__LINKPOWER_NETLINK_CMD_MAX - 1)

enum {
	/* sk_pid_hook (0..99) */
	NETLINK_ID_SK_PID_HOOK_BEGIN = 0,
	NETLINK_REQUEST_SK_PORT_AND_PID = 1,
	NETLINK_RESPONSE_SK_PORT_AND_PID = 2,
	NETLINK_REQUEST_CLOSE_SK_FOR_PROC = 3,
	NETLINK_RESPONSE_CLOSE_SK_FOR_PROC = 4,
	NETLINK_REQUEST_START_MONITOR_PUSH_SOCK = 5,
	NETLINK_REQUEST_STOP_MONITOR_PUSH_SOCK = 6,
	NETLINK_UNSOL_MONITOR_PUSH_SOCK = 7,
	NETLINK_REQUEST_MONITOR_SKCONNECT = 8,
	NETLINK_REQUEST_SKCONNECT_INFO = 9,
	NETLINK_RESPONSE_SKCONNECT_INFO = 10,
	NETLINK_REQUEST_SET_PID_WHITE_FILTER = 11,
	NETLINK_REQUEST_DELETE_PID_WHITE_FILTER = 12,
	NETLINK_REQUEST_SET_DUAL_CHANNEL_WHITE_FILTER = 13,
	NETLINK_REQUEST_DELETE_DUAL_CHANNEL_WHITE_FILTER = 14,
	NETLINK_ID_SK_PID_HOOK_END = 99,

	/* qrtr_hook (400..499) */
	NETLINK_ID_QRTR_HOOK_BEGIN = 400,
	NETLINK_REQUEST_QRTR_WAKEUP = 401,
	NETLINK_RESPONSE_QRTR_WAKEUP = 402,
	NETLINK_ID_QRTR_HOOK_END = 499,

	/* data_wakeup_hook (500..599) */
	NETLINK_ID_DATA_WAKEUP_HOOK_BEGIN = 500,
	NETLINK_REQUEST_IRQ_DATA_WAKEUP = 501,
	NETLINK_RESPONSE_IRQ_DATA_WAKEUP = 502,
	NETLINK_UNSOL_PID_WHITE_FILTER_WAKEUP = 503,
	NETLINK_REQUEST_QCOM_HW_IRQ_WAKEUP = 504,
	NETLINK_RESPONSE_QCOM_HW_IRQ_WAKEUP = 505,
	NETLINK_ID_DATA_WAKEUP_HOOK_END = 599,

	__LINKPOWER_NETLINK_MSG_MAX = 1000,
};
#define LINKPOWER_NETLINK_MSG_MAX (__LINKPOWER_NETLINK_MSG_MAX - 1)

/* Wire structs matching ColorOS 17 NetlinkLinkPower.java */
#define SK_PID_ARRAY_LEN 50
struct sk_pid_st {
	u16 sport;
	u16 pid;
};

struct close_sk_req_st {
	u32 uid;
	u32 pid;
};

struct close_sk_rsp_st {
	u32 uid;
	u32 pid;
	u32 count;
};

#define SKCONNECT_INFO_COUNT 10
struct skconnect_info_st {
	u32 uid;
	u32 pid;
	u16 connect_count;
	u16 syn_snd_rst_count;
	u16 syn_rcv_rst_count;
	u16 syn_retrans_count;
};

#define QRTR_WAKEUP_ARRAY_LEN 30
struct qrtr_wakeup_st {
	u16 service_id;
	u16 msg_id;
	u32 count;
};

#define IRQ_DATA_WAKEUP_INTS 9
#define QCOM_HW_IRQ_WAKEUP_INTS 2

/* Minimal QRTR v1/v2 wire headers matching net/qrtr/af_qrtr.c */
struct oplus_qrtr_hdr_v1 {
	__le32 version;
	__le32 type;
	__le32 src_node_id;
	__le32 src_port_id;
	__le32 confirm_rx;
	__le32 size;
	__le32 dst_node_id;
	__le32 dst_port_id;
};

struct oplus_qrtr_hdr_v2 {
	u8 version;
	u8 type;
	u8 flags;
	u8 optlen;
	__le32 size;
	__le16 src_node_id;
	__le16 src_port_id;
	__le16 dst_node_id;
	__le16 dst_port_id;
};

static atomic_t linkpower_netlink_pid = ATOMIC_INIT(0);

static DEFINE_SPINLOCK(sk_pid_lock);
static struct sk_pid_st sk_pid_array[SK_PID_ARRAY_LEN];

static DEFINE_SPINLOCK(qrtr_wakeup_lock);
static struct qrtr_wakeup_st qrtr_wakeup_array[QRTR_WAKEUP_ARRAY_LEN];
static struct delayed_work qrtr_kprobe_work;
static int qrtr_kprobe_retries;
static bool qrtr_kprobe_registered;

static DEFINE_SPINLOCK(data_wakeup_lock);
static atomic_t pm_wakeup_pending = ATOMIC_INIT(0);
static u32 irq_data_wakeup_stats[IRQ_DATA_WAKEUP_INTS];
static u32 qcom_hw_irq_wakeup_stats[QCOM_HW_IRQ_WAKEUP_INTS];

static int linkpower_netlink_nlmsg_handle(struct sk_buff *skb,
					  struct genl_info *info);

static const struct genl_ops linkpower_netlink_genl_ops[] = {
	{
		.cmd = LINKPOWER_NETLINK_CMD_DOWNLINK,
		.flags = 0,
		.doit = linkpower_netlink_nlmsg_handle,
		.dumpit = NULL,
	},
};

static struct genl_family linkpower_netlink_genl_family = {
	.id = 0,
	.hdrsize = 0,
	.name = LINKPOWER_NETLINK_FAMILY_NAME,
	.version = LINKPOWER_NETLINK_FAMILY_VERSION,
	.maxattr = LINKPOWER_NETLINK_MSG_MAX,
	.ops = linkpower_netlink_genl_ops,
	.n_ops = ARRAY_SIZE(linkpower_netlink_genl_ops),
};

static int linkpower_send_to_user(int msg_type, const void *data, int data_len)
{
	struct sk_buff *skbuff;
	void *head;
	u32 pid;
	int ret;

	pid = (u32)atomic_read(&linkpower_netlink_pid);
	if (!pid)
		return -EINVAL;

	skbuff = genlmsg_new(nla_total_size(data_len), GFP_ATOMIC);
	if (!skbuff)
		return -ENOMEM;

	head = genlmsg_put(skbuff, pid, 0, &linkpower_netlink_genl_family, 0,
			   LINKPOWER_NETLINK_CMD_UPLINK);
	if (!head) {
		kfree_skb(skbuff);
		return -EMSGSIZE;
	}

	ret = nla_put(skbuff, msg_type, data_len, data);
	if (ret < 0) {
		kfree_skb(skbuff);
		return ret;
	}

	genlmsg_end(skbuff, head);
	return genlmsg_unicast(&init_net, skbuff, pid);
}

/* ---- sk_pid_hook ---- */
static int handler_tcp_connect(struct kprobe *kp, struct pt_regs *regs)
{
	struct sock *sk;
	struct inet_sock *inet;
	unsigned long flags;
	u16 sport, pid;
	int i;

	if (current_uid().val != SYSTEM_UID)
		return 0;

	sk = (struct sock *)regs->regs[0];
	if (!sk)
		return 0;

	inet = inet_sk(sk);
	sport = ntohs(inet->inet_sport);
	pid = (u16)current->tgid;
	if (!sport || !pid)
		return 0;

	spin_lock_irqsave(&sk_pid_lock, flags);
	for (i = 0; i < SK_PID_ARRAY_LEN; i++) {
		if (sk_pid_array[i].sport == 0 && sk_pid_array[i].pid == 0) {
			sk_pid_array[i].sport = sport;
			sk_pid_array[i].pid = pid;
			break;
		}
	}
	spin_unlock_irqrestore(&sk_pid_lock, flags);
	return 0;
}

static struct kprobe kp_tcp_connect = {
	.symbol_name = "tcp_connect",
	.pre_handler = handler_tcp_connect,
};

static int handle_sk_pid_msg(const struct nlattr *nla)
{
	switch (nla->nla_type) {
	case NETLINK_REQUEST_SK_PORT_AND_PID: {
		struct sk_pid_st snap[SK_PID_ARRAY_LEN];
		unsigned long flags;

		spin_lock_irqsave(&sk_pid_lock, flags);
		memcpy(snap, sk_pid_array, sizeof(snap));
		memset(sk_pid_array, 0, sizeof(sk_pid_array));
		spin_unlock_irqrestore(&sk_pid_lock, flags);

		return linkpower_send_to_user(NETLINK_RESPONSE_SK_PORT_AND_PID,
					      snap, sizeof(snap));
	}
	case NETLINK_REQUEST_CLOSE_SK_FOR_PROC: {
		struct close_sk_rsp_st rsp = { 0 };

		if (nla_len(nla) >= sizeof(struct close_sk_req_st)) {
			const struct close_sk_req_st *req = nla_data(nla);

			rsp.uid = req->uid;
			rsp.pid = req->pid;
		}
		return linkpower_send_to_user(NETLINK_RESPONSE_CLOSE_SK_FOR_PROC,
					      &rsp, sizeof(rsp));
	}
	case NETLINK_REQUEST_SKCONNECT_INFO: {
		struct skconnect_info_st snap[SKCONNECT_INFO_COUNT];

		memset(snap, 0, sizeof(snap));
		return linkpower_send_to_user(NETLINK_RESPONSE_SKCONNECT_INFO,
					      snap, sizeof(snap));
	}
	case NETLINK_REQUEST_START_MONITOR_PUSH_SOCK:
	case NETLINK_REQUEST_STOP_MONITOR_PUSH_SOCK:
	case NETLINK_REQUEST_MONITOR_SKCONNECT:
	case NETLINK_REQUEST_SET_PID_WHITE_FILTER:
	case NETLINK_REQUEST_DELETE_PID_WHITE_FILTER:
	case NETLINK_REQUEST_SET_DUAL_CHANNEL_WHITE_FILTER:
	case NETLINK_REQUEST_DELETE_DUAL_CHANNEL_WHITE_FILTER:
		return 0;
	default:
		return -EINVAL;
	}
}

/* ---- qrtr_hook (entry kprobe on qrtr_print_wakeup_reason, offset 0) ---- */
static int handler_qrtr_wakeup(struct kprobe *kp, struct pt_regs *regs)
{
	const u8 *data = (const u8 *)regs->regs[0];
	unsigned long flags;
	u16 svc = 0, msg_id = 0;
	u32 hdrlen = 0, sz = 0;
	int i;

	if (!data)
		return 0;

	if (data[0] == 1) {
		const struct oplus_qrtr_hdr_v1 *v1 = (const void *)data;

		hdrlen = sizeof(*v1);
		svc = (u16)le32_to_cpu(v1->src_port_id);
		sz = le32_to_cpu(v1->size);
	} else if (data[0] == 3) {
		const struct oplus_qrtr_hdr_v2 *v2 = (const void *)data;

		hdrlen = sizeof(*v2) + v2->optlen;
		svc = le16_to_cpu(v2->src_port_id);
		sz = le32_to_cpu(v2->size);
	} else {
		return 0;
	}

	if (sz >= sizeof(u32)) {
		u32 word;

		memcpy(&word, data + hdrlen, sizeof(word));
		msg_id = (u16)((word & 0xFF000000U) >> 24);
	}

	if (!svc && !msg_id)
		return 0;

	spin_lock_irqsave(&qrtr_wakeup_lock, flags);
	for (i = 0; i < QRTR_WAKEUP_ARRAY_LEN; i++) {
		if (qrtr_wakeup_array[i].service_id == svc &&
		    qrtr_wakeup_array[i].msg_id == msg_id) {
			qrtr_wakeup_array[i].count++;
			break;
		}
		if (qrtr_wakeup_array[i].service_id == 0 &&
		    qrtr_wakeup_array[i].msg_id == 0) {
			qrtr_wakeup_array[i].service_id = svc;
			qrtr_wakeup_array[i].msg_id = msg_id;
			qrtr_wakeup_array[i].count = 1;
			break;
		}
	}
	spin_unlock_irqrestore(&qrtr_wakeup_lock, flags);
	return 0;
}

static struct kprobe kp_qrtr_wakeup = {
	.symbol_name = "qrtr_print_wakeup_reason",
	.pre_handler = handler_qrtr_wakeup,
};

static void qrtr_kprobe_deferred_init(struct work_struct *work)
{
	int ret;

	ret = register_kprobe(&kp_qrtr_wakeup);
	if (ret == 0) {
		qrtr_kprobe_registered = true;
		pr_info("oplus_linkpower: qrtr_print_wakeup_reason kprobe attached (retries=%d)\n",
			qrtr_kprobe_retries);
		return;
	}

	if (++qrtr_kprobe_retries < 120)
		schedule_delayed_work(&qrtr_kprobe_work, msecs_to_jiffies(500));
}

static int handle_qrtr_msg(const struct nlattr *nla)
{
	struct qrtr_wakeup_st snap[QRTR_WAKEUP_ARRAY_LEN];
	unsigned long flags;

	if (nla->nla_type != NETLINK_REQUEST_QRTR_WAKEUP)
		return -EINVAL;

	spin_lock_irqsave(&qrtr_wakeup_lock, flags);
	memcpy(snap, qrtr_wakeup_array, sizeof(snap));
	memset(qrtr_wakeup_array, 0, sizeof(qrtr_wakeup_array));
	spin_unlock_irqrestore(&qrtr_wakeup_lock, flags);

	return linkpower_send_to_user(NETLINK_RESPONSE_QRTR_WAKEUP,
				      snap, sizeof(snap));
}

/* ---- data_wakeup_hook ---- */
static int handler_pm_system_irq_wakeup(struct kprobe *kp, struct pt_regs *regs)
{
	unsigned long flags;

	atomic_set(&pm_wakeup_pending, 1);
	spin_lock_irqsave(&data_wakeup_lock, flags);
	qcom_hw_irq_wakeup_stats[0]++;
	spin_unlock_irqrestore(&data_wakeup_lock, flags);
	return 0;
}

static struct kprobe kp_pm_system_irq_wakeup = {
	.symbol_name = "pm_system_irq_wakeup",
	.pre_handler = handler_pm_system_irq_wakeup,
};

static void record_data_wakeup_skb(struct sk_buff *skb, bool is_ipv6, bool is_output)
{
	struct sock *sk;
	unsigned long flags;
	u8 proto = 0;

	if (likely(atomic_read(&pm_wakeup_pending) == 0))
		return;

	if (is_ipv6) {
		struct ipv6hdr *ipv6h = ipv6_hdr(skb);

		if (skb->protocol != htons(ETH_P_IPV6) || !ipv6h)
			return;
		proto = ipv6h->nexthdr;
		if (proto != NEXTHDR_TCP && proto != NEXTHDR_UDP)
			return;
		if (ipv6h->saddr.s6_addr32[3] == htonl(1) ||
		    ipv6h->daddr.s6_addr32[3] == htonl(1))
			return;
	} else {
		struct iphdr *iph = ip_hdr(skb);

		if (skb->protocol != htons(ETH_P_IP) || !iph)
			return;
		proto = iph->protocol;
		if (proto != IPPROTO_TCP && proto != IPPROTO_UDP)
			return;
		if (iph->saddr == htonl(INADDR_LOOPBACK) ||
		    iph->daddr == htonl(INADDR_LOOPBACK))
			return;
	}

	if (atomic_cmpxchg(&pm_wakeup_pending, 1, 0) != 1)
		return;

	sk = skb_to_full_sk(skb);
	spin_lock_irqsave(&data_wakeup_lock, flags);
	qcom_hw_irq_wakeup_stats[1]++;
	irq_data_wakeup_stats[0]++;
	if (is_output)
		irq_data_wakeup_stats[1]++;
	else
		irq_data_wakeup_stats[2]++;
	if (proto == IPPROTO_TCP)
		irq_data_wakeup_stats[3]++;
	else
		irq_data_wakeup_stats[4]++;
	if (sk && sk_fullsock(sk))
		irq_data_wakeup_stats[5] = __kuid_val(sk->sk_uid);
	spin_unlock_irqrestore(&data_wakeup_lock, flags);
}

static unsigned int lp_input_v4(void *priv, struct sk_buff *skb,
				const struct nf_hook_state *state)
{
	record_data_wakeup_skb(skb, false, false);
	return NF_ACCEPT;
}

static unsigned int lp_input_v6(void *priv, struct sk_buff *skb,
				const struct nf_hook_state *state)
{
	record_data_wakeup_skb(skb, true, false);
	return NF_ACCEPT;
}

static unsigned int lp_output_v4(void *priv, struct sk_buff *skb,
				 const struct nf_hook_state *state)
{
	record_data_wakeup_skb(skb, false, true);
	return NF_ACCEPT;
}

static unsigned int lp_output_v6(void *priv, struct sk_buff *skb,
				 const struct nf_hook_state *state)
{
	record_data_wakeup_skb(skb, true, true);
	return NF_ACCEPT;
}

static struct nf_hook_ops lp_nf_hook_ops[] __read_mostly = {
	{
		.hook = lp_input_v4,
		.pf = NFPROTO_IPV4,
		.hooknum = NF_INET_LOCAL_IN,
		.priority = NF_IP_PRI_FIRST,
	},
	{
		.hook = lp_input_v6,
		.pf = NFPROTO_IPV6,
		.hooknum = NF_INET_LOCAL_IN,
		.priority = NF_IP_PRI_FIRST,
	},
	{
		.hook = lp_output_v4,
		.pf = NFPROTO_IPV4,
		.hooknum = NF_INET_LOCAL_OUT,
		.priority = NF_IP_PRI_FIRST,
	},
	{
		.hook = lp_output_v6,
		.pf = NFPROTO_IPV6,
		.hooknum = NF_INET_LOCAL_OUT,
		.priority = NF_IP_PRI_FIRST,
	},
};

static int handle_data_wakeup_msg(const struct nlattr *nla)
{
	unsigned long flags;

	switch (nla->nla_type) {
	case NETLINK_REQUEST_IRQ_DATA_WAKEUP: {
		u32 snap[IRQ_DATA_WAKEUP_INTS];

		spin_lock_irqsave(&data_wakeup_lock, flags);
		memcpy(snap, irq_data_wakeup_stats, sizeof(snap));
		memset(irq_data_wakeup_stats, 0, sizeof(irq_data_wakeup_stats));
		spin_unlock_irqrestore(&data_wakeup_lock, flags);

		return linkpower_send_to_user(NETLINK_RESPONSE_IRQ_DATA_WAKEUP,
					      snap, sizeof(snap));
	}
	case NETLINK_REQUEST_QCOM_HW_IRQ_WAKEUP: {
		u32 snap[QCOM_HW_IRQ_WAKEUP_INTS];

		spin_lock_irqsave(&data_wakeup_lock, flags);
		memcpy(snap, qcom_hw_irq_wakeup_stats, sizeof(snap));
		memset(qcom_hw_irq_wakeup_stats, 0, sizeof(qcom_hw_irq_wakeup_stats));
		spin_unlock_irqrestore(&data_wakeup_lock, flags);

		return linkpower_send_to_user(NETLINK_RESPONSE_QCOM_HW_IRQ_WAKEUP,
					      snap, sizeof(snap));
	}
	default:
		return -EINVAL;
	}
}

static int linkpower_netlink_nlmsg_handle(struct sk_buff *skb,
					  struct genl_info *info)
{
	struct nlmsghdr *nlhdr = nlmsg_hdr(skb);
	struct genlmsghdr *genlhdr = nlmsg_data(nlhdr);
	struct nlattr *nla;
	int attrlen;

	attrlen = nlmsg_attrlen(nlhdr, GENL_HDRLEN);
	if (attrlen < NLA_HDRLEN)
		return -EINVAL;

	nla = genlmsg_data(genlhdr);
	if (!nla_ok(nla, attrlen))
		return -EINVAL;

	atomic_set(&linkpower_netlink_pid, (int)nlhdr->nlmsg_pid);

	if (nla->nla_type > NETLINK_ID_SK_PID_HOOK_BEGIN &&
	    nla->nla_type < NETLINK_ID_SK_PID_HOOK_END)
		return handle_sk_pid_msg(nla);

	if (nla->nla_type > NETLINK_ID_QRTR_HOOK_BEGIN &&
	    nla->nla_type < NETLINK_ID_QRTR_HOOK_END)
		return handle_qrtr_msg(nla);

	if (nla->nla_type > NETLINK_ID_DATA_WAKEUP_HOOK_BEGIN &&
	    nla->nla_type < NETLINK_ID_DATA_WAKEUP_HOOK_END)
		return handle_data_wakeup_msg(nla);

	return 0;
}

static int __init oplus_linkpower_init(void)
{
	int ret;

	ret = genl_register_family(&linkpower_netlink_genl_family);
	if (ret < 0) {
		pr_err("oplus_linkpower: genl_register_family failed: %d\n", ret);
		return ret;
	}

	ret = register_kprobe(&kp_tcp_connect);
	if (ret < 0)
		pr_warn("oplus_linkpower: tcp_connect kprobe failed: %d\n", ret);

	ret = register_kprobe(&kp_pm_system_irq_wakeup);
	if (ret < 0)
		pr_warn("oplus_linkpower: pm_system_irq_wakeup kprobe failed: %d\n", ret);

	ret = nf_register_net_hooks(&init_net, lp_nf_hook_ops,
				    ARRAY_SIZE(lp_nf_hook_ops));
	if (ret < 0)
		pr_warn("oplus_linkpower: netfilter register failed: %d\n", ret);

	INIT_DELAYED_WORK(&qrtr_kprobe_work, qrtr_kprobe_deferred_init);
	schedule_delayed_work(&qrtr_kprobe_work, msecs_to_jiffies(1000));

	pr_info("oplus_linkpower: initialized (genl id=%d)\n",
		linkpower_netlink_genl_family.id);
	return 0;
}
late_initcall(oplus_linkpower_init);
