// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2019-2025 Oplus. All rights reserved.
 * Oplus HANS (Hibernate App Native Service) background freeze manager.
 */

#define pr_fmt(fmt) "oplus_hans: " fmt

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/netlink.h>
#include <linux/genetlink.h>
#include <linux/skbuff.h>
#include <linux/string.h>
#include <net/sock.h>
#include <net/genetlink.h>
#include "hans.h"

#define NETLINK_PORT_HANS        (0x15356)
#define PRINT_LIMIT              (1000)

static atomic_t hans_deamon_port = ATOMIC_INIT(-1);
static unsigned long log_jiffies;
static int hans_handler(struct sk_buff *skb, struct genl_info *info);

static const struct genl_ops hans_genl_ops[] = {
	{
		.cmd = HANS_CMD_GENL,
		.flags = 0,
		.doit = hans_handler,
		.dumpit = NULL,
	},
};

static struct genl_family hans_genl_family = {
	.id = GENL_ID_GENERATE,
	.hdrsize = 0,
	.name = HANS_FAMILY,
	.version = HANS_FAMILY_VERSION,
	.maxattr = HANS_ATTR_MSG_MAX,
	.ops = hans_genl_ops,
	.n_ops = ARRAY_SIZE(hans_genl_ops),
	.resv_start_op = HANS_CMD_GENL + 1,
};

static inline int genl_msg_prepare_usr_msg(unsigned char cmd, size_t size,
					   pid_t pid, struct sk_buff **skbp)
{
	struct sk_buff *skb;

	skb = genlmsg_new(size, GFP_ATOMIC);
	if (!skb) {
		pr_err("new genlmsg alloc failed\n");
		return -ENOMEM;
	}

	genlmsg_put(skb, pid, 0, &hans_genl_family, 0, cmd);
	*skbp = skb;
	return 0;
}

static inline int genl_msg_mk_usr_msg(struct sk_buff *skb, int type,
				      void *data, int len)
{
	return nla_put(skb, type, len, data);
}

static void hans_kern_support_cgrpv2(void)
{
	hans_report(PKG, -1, -1, -1, -1, "PKG", HANS_USE_CGRPV2);
	pr_info("hans support cgroupv2\n");
}

bool hans_is_ready(void)
{
	return atomic_read(&hans_deamon_port) != -1;
}

/*
 * Netlink report function to tell HANS native daemon unfreeze process info.
 */
int hans_report(enum message_type type, int caller_pid, int caller_uid,
		int target_pid, int target_uid, const char *rpc_name, int code)
{
	int len, ret;
	void *head;
	size_t size;
	struct hans_message data;
	struct sk_buff *skb = NULL;
	int port = atomic_read(&hans_deamon_port);

	if (port == -1) {
		pr_debug("%s: hans_deamon_port invalid\n", __func__);
		return HANS_ERROR;
	}

	if (type >= TYPE_MAX) {
		pr_err("%s: type = %d invalid\n", __func__, type);
		return HANS_ERROR;
	}

	len = sizeof(struct hans_message);
	size = nla_total_size(len);

	ret = genl_msg_prepare_usr_msg(HANS_CMD_GENL, size, (pid_t)port, &skb);
	if (ret) {
		pr_err("%s: genl_msg_prepare_usr_msg failed\n", __func__);
		return HANS_ERROR;
	}

	memset(&data, 0, sizeof(data));
	data.type = type;
	data.port = NETLINK_PORT_HANS;
	data.caller_pid = caller_pid;
	data.caller_uid = caller_uid;
	data.target_pid = target_pid;
	data.target_uid = target_uid;
	data.pkg_cmd = -1;
	data.code = code;
	strscpy(data.rpc_name, rpc_name ? rpc_name : "", INTERFACETOKEN_BUFF_SIZE);

	ret = genl_msg_mk_usr_msg(skb, HANS_ATTR_MSG_GENL, &data, len);
	if (ret) {
		pr_err("%s: genl_msg_mk_usr_msg failed\n", __func__);
		kfree_skb(skb);
		return HANS_ERROR;
	}

	head = genlmsg_data(nlmsg_data(nlmsg_hdr(skb)));
	genlmsg_end(skb, head);

	ret = genlmsg_unicast(&init_net, skb, (u32)port);
	if (ret < 0) {
		pr_debug("%s: genlmsg_unicast failed, err = %d\n", __func__, ret);
		return HANS_ERROR;
	}

	return HANS_NOERROR;
}

/* Handle message from HANS native daemon */
static int hans_handler(struct sk_buff *skb, struct genl_info *info)
{
	struct hans_message *data = NULL;
	struct nlmsghdr *nlh = NULL;
	struct genlmsghdr *genlhdr = NULL;
	struct nlattr *nla = NULL;
	unsigned int len = 0;

	if (!skb) {
		pr_err("%s: recv skb NULL\n", __func__);
		return HANS_ERROR;
	}

	if (skb->len >= NLMSG_SPACE(0)) {
		nlh = nlmsg_hdr(skb);
		genlhdr = nlmsg_data(nlh);
		nla = genlmsg_data(genlhdr);

		if (nla->nla_type == HANS_ATTR_MSG_GENL) {
			len = NLA_PAYLOAD(nla->nla_len);
			data = (struct hans_message *)NLA_DATA(nla);

			if (len < (sizeof(struct hans_message) - sizeof(int))) {
				pr_err("%s: hans_message len check failed, len=%u min=%zu\n",
				       __func__, len,
				       sizeof(struct hans_message) - sizeof(int));
				return HANS_ERROR;
			}

			if (data->port < 0) {
				pr_err("%s: portid = %d invalid\n", __func__, data->port);
				return HANS_ERROR;
			}
			if (data->type < 0 || data->type >= TYPE_MAX) {
				pr_err("%s: type = %d invalid\n", __func__, data->type);
				return HANS_ERROR;
			}
			if (atomic_read(&hans_deamon_port) == -1 && data->type != LOOP_BACK) {
				pr_err("%s: handshake not setup, type = %d\n", __func__, data->type);
				return HANS_ERROR;
			}

			switch (data->type) {
			case LOOP_BACK:
				atomic_set(&hans_deamon_port, data->port);
				hans_report(LOOP_BACK, -1, -1, -1, -1, "loop back", CPUCTL_VERSION);
				pr_info("--> LOOP_BACK, port = %d\n", data->port);
				hans_kern_support_cgrpv2();
				break;

			case PKG:
				if (len < sizeof(struct hans_message)) {
					hans_network_cmd_parse(data->target_uid, 0, data->pkg_cmd);
					break;
				}
				if (printk_timed_ratelimit(&log_jiffies, PRINT_LIMIT)) {
					pr_debug("--> PKG, uid=%d persistent=%d pkg_cmd=%d\n",
						 data->target_uid, data->persistent, data->pkg_cmd);
				}
				hans_network_cmd_parse(data->target_uid, data->persistent,
						       data->pkg_cmd);
				break;

			case FROZEN_TRANS:
			case CPUCTL_TRANS:
				if (CHECK_KERN_SUPPORT_CGRPV2 == data->target_uid) {
					hans_kern_support_cgrpv2();
				} else {
					if (len < sizeof(struct hans_message)) {
						hans_check_frozen_transcation(data->target_uid,
									      data->type, 0);
						break;
					}
					if (printk_timed_ratelimit(&log_jiffies, PRINT_LIMIT)) {
						pr_debug("--> FROZEN_TRANS, uid=%d check_type=%d\n",
							 data->target_uid, data->persistent);
					}
					hans_check_frozen_transcation(data->target_uid,
								      data->type,
								      data->persistent);
				}
				break;

			default:
				pr_err("%s: hans_message type invalid %d\n", __func__, data->type);
				break;
			}
		}
	}

	return HANS_NOERROR;
}

static int register_hans_vendor_hooks(void)
{
	int rc;

	rc = register_trace_android_vh_binder_preset(hans_binder_preset_handler, NULL);
	if (rc) {
		pr_err("register_trace_android_vh_binder_preset failed, rc=%d\n", rc);
		return rc;
	}

	rc = register_trace_android_vh_binder_trans(hans_binder_trans_handler, NULL);
	if (rc) {
		pr_err("register_trace_android_vh_binder_trans failed, rc=%d\n", rc);
		goto err_trans;
	}

	rc = register_trace_android_vh_binder_reply(hans_binder_reply_handler, NULL);
	if (rc) {
		pr_err("register_trace_android_vh_binder_reply failed, rc=%d\n", rc);
		goto err_reply;
	}

	rc = register_trace_android_vh_binder_alloc_new_buf_locked(hans_binder_alloc_handler, NULL);
	if (rc) {
		pr_err("register_trace_android_vh_binder_alloc_new_buf_locked failed, rc=%d\n", rc);
		goto err_alloc;
	}

	rc = register_trace_android_vh_do_send_sig_info(hans_send_signal_handler, NULL);
	if (rc) {
		pr_err("register_trace_android_vh_do_send_sig_info failed, rc=%d\n", rc);
		goto err_sig;
	}

	return 0;

err_sig:
	unregister_trace_android_vh_binder_alloc_new_buf_locked(hans_binder_alloc_handler, NULL);
err_alloc:
	unregister_trace_android_vh_binder_reply(hans_binder_reply_handler, NULL);
err_reply:
	unregister_trace_android_vh_binder_trans(hans_binder_trans_handler, NULL);
err_trans:
	unregister_trace_android_vh_binder_preset(hans_binder_preset_handler, NULL);
	return rc;
}

static void unregister_hans_vendor_hooks(void)
{
	unregister_trace_android_vh_do_send_sig_info(hans_send_signal_handler, NULL);
	unregister_trace_android_vh_binder_alloc_new_buf_locked(hans_binder_alloc_handler, NULL);
	unregister_trace_android_vh_binder_reply(hans_binder_reply_handler, NULL);
	unregister_trace_android_vh_binder_trans(hans_binder_trans_handler, NULL);
	unregister_trace_android_vh_binder_preset(hans_binder_preset_handler, NULL);
}

static int __init hans_core_init(void)
{
	if (genl_register_family(&hans_genl_family) != 0) {
		pr_err("genl_register_family error\n");
		return -EINVAL;
	}

	if (register_hans_vendor_hooks() != 0) {
		pr_err("hans vendor hook register failed\n");
		goto vh_failed;
	}

	atomic_set(&hans_deamon_port, -1);

	if (hans_netfilter_init() == HANS_ERROR) {
		pr_err("netfilter init failed\n");
		goto nf_failed;
	}

	pr_info("initialized successfully\n");
	return 0;

nf_failed:
	unregister_hans_vendor_hooks();
vh_failed:
	genl_unregister_family(&hans_genl_family);
	return -EINVAL;
}

static void __exit hans_core_exit(void)
{
	hans_netfilter_deinit();
	unregister_hans_vendor_hooks();
	genl_unregister_family(&hans_genl_family);
	pr_info("exited\n");
}

module_init(hans_core_init);
module_exit(hans_core_exit);
MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("Oplus HANS background app freeze manager");
