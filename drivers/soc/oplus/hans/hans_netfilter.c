// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2019-2025 Oplus. All rights reserved.
 * Oplus HANS IPv4/IPv6 incoming TCP packet wake monitor.
 */

#define pr_fmt(fmt) "oplus_hans: " fmt

#include <linux/netfilter.h>
#include <linux/netfilter_ipv4.h>
#include <linux/netfilter_ipv6.h>
#include <net/net_namespace.h>
#include <net/sock.h>
#include <net/ip.h>
#include <net/ipv6.h>
#include <net/tcp.h>
#include <linux/jiffies.h>
#include <linux/hashtable.h>
#include <linux/types.h>
#include <linux/slab.h>
#include <linux/uidgid.h>
#include "hans.h"

#define HANS_UID_HASH_BITS   6
static DEFINE_HASHTABLE(uid_map, HANS_UID_HASH_BITS);
struct uid_info {
	uid_t uid;
	struct hlist_node hnode;
};

#define HANS_P_UID_HASH_BITS 5
static DEFINE_HASHTABLE(p_uid_map, HANS_P_UID_HASH_BITS);
struct p_uid_info {
	uid_t uid;
	unsigned long last_arrival_time;
	struct hlist_node hnode;
};

static spinlock_t hans_map_lock;

/*
 * persistent == 0: add a monitored uid (removed on next incoming packet)
 * persistent == 1: add a persistent uid
 * persistent == 2: remove a persistent uid
 */
static int hans_add_uid_hash(uid_t target_uid, int persistent)
{
	unsigned long flags;
	struct p_uid_info *p_info;
	struct uid_info *info;

	spin_lock_irqsave(&hans_map_lock, flags);
	if (persistent == 1) {
		hash_for_each_possible(p_uid_map, p_info, hnode, target_uid) {
			if (p_info->uid == target_uid) {
				spin_unlock_irqrestore(&hans_map_lock, flags);
				return -1;
			}
		}

		p_info = kmalloc(sizeof(*p_info), GFP_ATOMIC);
		if (!p_info) {
			spin_unlock_irqrestore(&hans_map_lock, flags);
			return -1;
		}
		p_info->uid = target_uid;
		p_info->last_arrival_time = 0UL;
		hash_add(p_uid_map, &p_info->hnode, target_uid);
		spin_unlock_irqrestore(&hans_map_lock, flags);
		pr_debug("uid %u added to p_uid_map\n", target_uid);
		return 0;
	} else if (persistent == 2) {
		hash_for_each_possible(p_uid_map, p_info, hnode, target_uid) {
			if (p_info->uid == target_uid) {
				hash_del(&p_info->hnode);
				kfree(p_info);
				spin_unlock_irqrestore(&hans_map_lock, flags);
				pr_debug("uid %u removed from p_uid_map\n", target_uid);
				return 0;
			}
		}
		spin_unlock_irqrestore(&hans_map_lock, flags);
		return -1;
	}

	hash_for_each_possible(uid_map, info, hnode, target_uid) {
		if (info->uid == target_uid) {
			spin_unlock_irqrestore(&hans_map_lock, flags);
			return -1;
		}
	}

	hash_for_each_possible(p_uid_map, p_info, hnode, target_uid) {
		if (p_info->uid == target_uid) {
			if (time_before(jiffies, p_info->last_arrival_time + HZ)) {
				spin_unlock_irqrestore(&hans_map_lock, flags);
				pr_debug("uid %u packet arrived <1s ago, unfreeze\n", target_uid);
				if (hans_report(PKG, -1, target_uid, -1, target_uid,
						"PKG", -1) != HANS_NOERROR)
					pr_debug("hans_report PKG failed, uid=%u\n", target_uid);
				return -1;
			}
		}
	}

	info = kmalloc(sizeof(*info), GFP_ATOMIC);
	if (!info) {
		spin_unlock_irqrestore(&hans_map_lock, flags);
		return -1;
	}
	info->uid = target_uid;
	hash_add(uid_map, &info->hnode, target_uid);
	spin_unlock_irqrestore(&hans_map_lock, flags);
	pr_debug("uid %u added to uid_map\n", target_uid);
	return 0;
}

static void hans_save_persistent_uid_info_hash(uid_t target_uid, struct sk_buff *skb,
					       u8 pf, unsigned int thoff)
{
	unsigned long flags;
	struct p_uid_info *p_info;
	struct tcphdr _tcph, *tcph;
	int tcp_payload_len = 0;
	unsigned int tcp_hdr_len;

	if (pf == NFPROTO_IPV4) {
		struct iphdr _iph, *iph;
		unsigned int ihl;

		iph = skb_header_pointer(skb, skb_network_offset(skb),
					 sizeof(_iph), &_iph);
		if (!iph || iph->protocol != IPPROTO_TCP)
			return;
		ihl = iph->ihl * 4;
		if (ihl < sizeof(struct iphdr))
			return;
		tcph = skb_header_pointer(skb, skb_network_offset(skb) + ihl,
					  sizeof(_tcph), &_tcph);
		if (!tcph)
			return;
		tcp_hdr_len = tcph->doff * 4;
		if (tcp_hdr_len < sizeof(struct tcphdr))
			return;
		tcp_payload_len = (int)ntohs(iph->tot_len) - (int)ihl - (int)tcp_hdr_len;
#if IS_ENABLED(CONFIG_IPV6)
	} else if (pf == NFPROTO_IPV6) {
		struct ipv6hdr _ipv6h, *ipv6h;
		int net_off = skb_network_offset(skb);
		int ext_len;

		ipv6h = skb_header_pointer(skb, net_off, sizeof(_ipv6h), &_ipv6h);
		if (!ipv6h || thoff < net_off + sizeof(struct ipv6hdr))
			return;
		tcph = skb_header_pointer(skb, thoff, sizeof(_tcph), &_tcph);
		if (!tcph)
			return;
		tcp_hdr_len = tcph->doff * 4;
		if (tcp_hdr_len < sizeof(struct tcphdr))
			return;
		ext_len = (int)thoff - (net_off + (int)sizeof(struct ipv6hdr));
		tcp_payload_len = (int)ntohs(ipv6h->payload_len) - ext_len - (int)tcp_hdr_len;
#endif
	} else {
		return;
	}

	if (tcp_payload_len > 0) {
		spin_lock_irqsave(&hans_map_lock, flags);
		hash_for_each_possible(p_uid_map, p_info, hnode, target_uid) {
			if (p_info->uid == target_uid) {
				p_info->last_arrival_time = jiffies;
				break;
			}
		}
		spin_unlock_irqrestore(&hans_map_lock, flags);
	}
}

static bool hans_find_remove_monitored_uid_hash(uid_t target_uid)
{
	bool found = false;
	unsigned long flags;
	struct uid_info *info;

	spin_lock_irqsave(&hans_map_lock, flags);
	hash_for_each_possible(uid_map, info, hnode, target_uid) {
		if (info->uid == target_uid) {
			hash_del(&info->hnode);
			kfree(info);
			found = true;
			break;
		}
	}
	spin_unlock_irqrestore(&hans_map_lock, flags);

	if (found)
		pr_debug("uid %u removed from uid_map\n", target_uid);

	return found;
}

static void hans_remove_all_monitored_uid_hash(void)
{
	unsigned long flags;
	int bkt;
	struct hlist_node *tmp;
	struct uid_info *info;
	struct p_uid_info *p_info;

	spin_lock_irqsave(&hans_map_lock, flags);

	hash_for_each_safe(uid_map, bkt, tmp, info, hnode) {
		hash_del(&info->hnode);
		kfree(info);
	}

	hash_for_each_safe(p_uid_map, bkt, tmp, p_info, hnode) {
		hash_del(&p_info->hnode);
		kfree(p_info);
	}

	hash_init(uid_map);
	hash_init(p_uid_map);

	spin_unlock_irqrestore(&hans_map_lock, flags);
}

static inline uid_t sock2uid(struct sock *sk)
{
	if (!sk)
		return 0;
	return from_kuid_munged(&init_user_ns, sk->sk_uid);
}

void hans_network_cmd_parse(uid_t uid, int persistent, enum pkg_cmd cmd)
{
	switch (cmd) {
	case ADD_ONE_UID:
		hans_add_uid_hash(uid, persistent);
		break;
	case DEL_ONE_UID:
		hans_find_remove_monitored_uid_hash(uid);
		break;
	case DEL_ALL_UID:
		hans_remove_all_monitored_uid_hash();
		break;
	default:
		pr_err("%s: pkg_cmd type invalid %d\n", __func__, cmd);
		break;
	}
}

static unsigned int hans_nf_ipv4v6_in(void *priv, struct sk_buff *skb,
				      const struct nf_hook_state *state)
{
	struct sock *sk;
	uid_t uid;
	unsigned int thoff = 0;
	unsigned short frag_off = 0;
	bool found;
	struct net_device *dev = NULL;

	if (unlikely(!hans_is_ready()) || !skb || !skb->len || !state)
		return NF_ACCEPT;

	if (state->hook == NF_INET_LOCAL_IN)
		dev = state->in;
	if (!dev)
		return NF_ACCEPT;

	if (state->pf == NFPROTO_IPV4) {
		struct iphdr _iph, *iph;

		iph = skb_header_pointer(skb, skb_network_offset(skb),
					 sizeof(_iph), &_iph);
		if (!iph || iph->protocol != IPPROTO_TCP)
			return NF_ACCEPT;
#if IS_ENABLED(CONFIG_IPV6)
	} else if (state->pf == NFPROTO_IPV6) {
		if (ipv6_find_hdr(skb, &thoff, -1, &frag_off, NULL) != IPPROTO_TCP)
			return NF_ACCEPT;
#endif
	} else {
		return NF_ACCEPT;
	}

	sk = skb_to_full_sk(skb);
	if (!sk || !sk_fullsock(sk))
		return NF_ACCEPT;

	uid = sock2uid(sk);
	if (uid < MIN_USERAPP_UID)
		return NF_ACCEPT;

	hans_save_persistent_uid_info_hash(uid, skb, state->pf, thoff);

	found = hans_find_remove_monitored_uid_hash(uid);
	if (!found)
		return NF_ACCEPT;

	if (hans_report(PKG, -1, -1, -1, uid, "PKG", -1) != HANS_NOERROR)
		pr_debug("hans_report PKG failed, uid=%u\n", uid);

	return NF_ACCEPT;
}

static struct nf_hook_ops hans_nf_ops[] = {
	{
		.hook     = hans_nf_ipv4v6_in,
		.pf       = NFPROTO_IPV4,
		.hooknum  = NF_INET_LOCAL_IN,
		.priority = NF_IP_PRI_SELINUX_LAST + 1,
	},
#if IS_ENABLED(CONFIG_IPV6)
	{
		.hook     = hans_nf_ipv4v6_in,
		.pf       = NFPROTO_IPV6,
		.hooknum  = NF_INET_LOCAL_IN,
		.priority = NF_IP6_PRI_SELINUX_LAST + 1,
	},
#endif
};

static int __net_init hans_nf_net_init(struct net *net)
{
	return nf_register_net_hooks(net, hans_nf_ops, ARRAY_SIZE(hans_nf_ops));
}

static void __net_exit hans_nf_net_exit(struct net *net)
{
	nf_unregister_net_hooks(net, hans_nf_ops, ARRAY_SIZE(hans_nf_ops));
}

static struct pernet_operations hans_net_ops = {
	.init = hans_nf_net_init,
	.exit = hans_nf_net_exit,
};

void hans_netfilter_deinit(void)
{
	unregister_pernet_subsys(&hans_net_ops);
	hans_remove_all_monitored_uid_hash();
}

int hans_netfilter_init(void)
{
	int err;

	spin_lock_init(&hans_map_lock);
	hash_init(uid_map);
	hash_init(p_uid_map);

	err = register_pernet_subsys(&hans_net_ops);
	if (err) {
		pr_err("register pernet netfilter hooks failed, err=%d\n", err);
		return HANS_ERROR;
	}
	return HANS_NOERROR;
}
