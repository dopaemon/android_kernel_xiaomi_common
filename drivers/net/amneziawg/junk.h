/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _AWG_JUNK_H
#define _AWG_JUNK_H

#include <linux/list.h>
#include <linux/mutex.h>

struct awg_peer;

typedef void (*awg_jp_modifier_func)(char *, int, struct awg_peer *);

struct awg_jp_tag {
	u8 *pkt;
	awg_jp_modifier_func func;
	struct list_head head;
	int pkt_size;
};

void awg_jp_tag_free(struct awg_jp_tag *tag);
int awg_jp_parse_tags(char *str, struct list_head *head);

struct awg_jp_modifier {
	awg_jp_modifier_func func;
	char *buf;
	int buf_len;
};

struct awg_jp_spec {
	char *desc;
	u8 *pkt;
	struct awg_jp_modifier *mods;
	struct mutex lock;
	int pkt_size;
	int mods_size;
};

void awg_jp_spec_free(struct awg_jp_spec *spec);
int awg_jp_spec_setup(struct awg_jp_spec *spec, const char *desc);
void awg_jp_spec_applymods(struct awg_jp_spec *spec, struct awg_peer *peer);

#endif
