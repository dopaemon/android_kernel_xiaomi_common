// SPDX-License-Identifier: GPL-2.0-only
/*
 * File-cache-sensitive swappiness controls for Android global reclaim.
 * The proc names and units follow the OnePlus 13 Oplus zram_opt interface.
 */
#include <linux/capability.h>
#include <linux/init.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/rcupdate.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/swap.h>
#include <linux/vmstat.h>

#include "oplus_mem_proc.h"
#include "zram_opt.h"

struct swap_tier {
	unsigned int value;
	unsigned int file_mb;
};

struct swap_policy {
	struct rcu_head rcu;
	int background;
	int direct;
	struct swap_tier kswapd_tiers[2];
	struct swap_tier direct_tier;
};

static struct swap_policy __rcu *policy;
static DEFINE_MUTEX(policy_lock);

static unsigned long file_mib(void)
{
	unsigned long pages = global_node_page_state(NR_ACTIVE_FILE) +
			      global_node_page_state(NR_INACTIVE_FILE);

	return pages >> (20 - PAGE_SHIFT);
}

static int effective_value(const struct swap_policy *cfg, bool kswapd, int fallback)
{
	const struct swap_tier *tiers;
	unsigned int i, count;
	unsigned long mib;
	int value;

	if (!cfg || !fallback)
		return fallback;

	if (kswapd) {
		tiers = cfg->kswapd_tiers;
		count = ARRAY_SIZE(cfg->kswapd_tiers);
		value = cfg->background;
	} else {
		tiers = &cfg->direct_tier;
		count = 1;
		value = cfg->direct;
	}

	if (!tiers[0].file_mb && !tiers[count - 1].file_mb)
		return value < 0 ? fallback : value;

	mib = file_mib();
	for (i = 0; i < count; i++) {
		if (tiers[i].file_mb && mib >= tiers[i].file_mb)
			return tiers[i].value;
	}
	return value < 0 ? fallback : value;
}

int oplus_reclaim_swappiness(int fallback)
{
	int value;

	rcu_read_lock();
	value = effective_value(rcu_dereference(policy), current_is_kswapd(), fallback);
	rcu_read_unlock();
	return value;
}

enum swap_control { SWAP_BASE, SWAP_BACKGROUND, SWAP_DIRECT };

static const struct {
	const char *name;
	enum swap_control control;
} controls[] = {
	{ "swappiness_para", SWAP_BASE },
	{ "dynamic_swappiness", SWAP_BACKGROUND },
	{ "dynamic_direct_swappiness", SWAP_DIRECT },
};

static int swap_control_show(struct seq_file *m, void *unused)
{
	const enum swap_control *control = m->private;
	const struct swap_policy *cfg;
	int base = READ_ONCE(vm_swappiness);

	guard(mutex)(&policy_lock);
	cfg = rcu_dereference_protected(policy, lockdep_is_held(&policy_lock));
	switch (*control) {
	case SWAP_BASE:
		seq_printf(m, "vm_swappiness: %d\ndirect_swappiness: %d\nkswapd_swappiness: %d\n",
			   cfg && cfg->background >= 0 ? cfg->background : base,
			   effective_value(cfg, false, base), effective_value(cfg, true, base));
		seq_printf(m, "file_mib: %lu\n", file_mib());
		break;
	case SWAP_BACKGROUND:
		if (!cfg)
			seq_puts(m, "0 0 0 0\n");
		else
			seq_printf(m, "%u %u %u %u\n",
				   cfg->kswapd_tiers[0].value, cfg->kswapd_tiers[0].file_mb,
				   cfg->kswapd_tiers[1].value, cfg->kswapd_tiers[1].file_mb);
		break;
	case SWAP_DIRECT:
		seq_printf(m, "%u %u\n", cfg ? cfg->direct_tier.value : 0,
			   cfg ? cfg->direct_tier.file_mb : 0);
		break;
	}
	return 0;
}

static int swap_control_open(struct inode *inode, struct file *file)
{
	return single_open(file, swap_control_show, pde_data(inode));
}

static int read_tier(char **input, struct swap_tier *tier)
{
	char *value = strsep(input, " \t");
	char *threshold;

	if (!value || !*input)
		return -EINVAL;
	*input = skip_spaces(*input);
	threshold = strsep(input, " \t");
	if (kstrtouint(value, 10, &tier->value) ||
	    kstrtouint(threshold, 10, &tier->file_mb))
		return -EINVAL;
	if (tier->value > MAX_SWAPPINESS)
		return -ERANGE;
	if (*input)
		*input = skip_spaces(*input);
	return 0;
}

static int change_policy(struct swap_policy *cfg, enum swap_control control, char *buf)
{
	char *input = strim(buf);
	int value, ret;

	if (control == SWAP_BASE) {
		char *name = strsep(&input, "=");

		if (!strcmp(name, "reset") && !input) {
			*cfg = (struct swap_policy){ .background = -1, .direct = -1 };
			return 0;
		}
		if (!input || kstrtoint(input, 10, &value))
			return -EINVAL;
		if (value < 0 || value > MAX_SWAPPINESS)
			return -ERANGE;
		if (!strcmp(name, "vm_swappiness"))
			cfg->background = value;
		else if (!strcmp(name, "direct_swappiness"))
			cfg->direct = value;
		else
			return -EINVAL;
		return 0;
	}

	if (control == SWAP_DIRECT) {
		ret = read_tier(&input, &cfg->direct_tier);
	} else {
		ret = read_tier(&input, &cfg->kswapd_tiers[0]);
		if (!ret)
			ret = read_tier(&input, &cfg->kswapd_tiers[1]);
	}
	return ret ?: (input ? -EINVAL : 0);
}

static ssize_t swap_control_write(struct file *file, const char __user *buf,
				  size_t count, loff_t *pos)
{
	const enum swap_control *control = pde_data(file_inode(file));
	struct swap_policy *next, *old;
	char text[80];
	int ret;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (!count || count >= sizeof(text))
		return -EINVAL;
	if (copy_from_user(text, buf, count))
		return -EFAULT;
	if (memchr(text, 0, count))
		return -EINVAL;
	text[count] = 0;

	guard(mutex)(&policy_lock);
	old = rcu_dereference_protected(policy, lockdep_is_held(&policy_lock));
	next = kzalloc(sizeof(*next), GFP_KERNEL);
	if (!next)
		return -ENOMEM;
	if (old)
		*next = *old;
	else
		next->background = next->direct = -1;
	ret = change_policy(next, *control, text);
	if (ret) {
		kfree(next);
		return ret;
	}
	if (next->background < 0 && next->direct < 0 &&
	    !next->direct_tier.file_mb && !next->kswapd_tiers[0].file_mb &&
	    !next->kswapd_tiers[1].file_mb) {
		kfree(next);
		next = NULL;
	}
	rcu_assign_pointer(policy, next);
	if (old)
		kfree_rcu(old, rcu);
	return count;
}

static const struct proc_ops swap_control_ops = {
	.proc_open = swap_control_open,
	.proc_read = seq_read,
	.proc_write = swap_control_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int __init oplus_swap_init(void)
{
	struct proc_dir_entry *dir = oplus_mem_get_proc_root();
	int i;

	if (!dir)
		return -ENOMEM;
	for (i = 0; i < ARRAY_SIZE(controls); i++) {
		if (!proc_create_data(controls[i].name, 0600, dir, &swap_control_ops,
				      (void *)&controls[i].control))
			goto fail;
	}
	return 0;
fail:
	while (i--)
		remove_proc_entry(controls[i].name, dir);
	return -ENOMEM;
}
late_initcall(oplus_swap_init);
