// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2015-2019 Jason A. Donenfeld <Jason@zx2c4.com>. All Rights Reserved.
 */

#include "header_protection.h"
#include "junk.h"
#include "queueing.h"
#include "timers.h"
#include "device.h"
#include "peer.h"
#include "socket.h"
#include "messages.h"
#include "cookie.h"
#include "type.h"

#include <linux/uio.h>
#include <linux/inetdevice.h>
#include <linux/socket.h>
#include <linux/random.h>
#include <net/ip_tunnels.h>
#include <net/udp.h>
#include <net/sock.h>

static void awg_packet_send_handshake_initiation(struct awg_peer *peer)
{
	struct message_handshake_initiation packet;
	struct awg_device *wg = peer->device;
	void *buffer;
	u8 ds;
	u16 junk_packet_count, junk_packet_size, jmin, jmax;
	int i;
	struct awg_jp_spec *spec;
	u16 min_timeout = !u16_range_is_zero(peer->device->rekey_timeout) ?
		u16_range_lo(peer->device->rekey_timeout) : REKEY_TIMEOUT;

	if (!awg_birthdate_has_expired(atomic64_read(&peer->last_sent_handshake),
				      min_timeout))
		return; /* This function is rate limited. */

	atomic64_set(&peer->last_sent_handshake, ktime_get_coarse_boottime_ns());
	net_dbg_ratelimited("%s: Sending handshake initiation to peer %llu (%pISpfsc)\n",
			    peer->device->dev->name, peer->internal_id,
			    &peer->endpoint.addr);

	atomic_set(&peer->awg_jp_packet_counter, get_random_u32());
	for (i = 0; i < ARRAY_SIZE(wg->ispecs); ++i) {
		spec = &wg->ispecs[i];
		mutex_lock(&spec->lock);
		if (spec->pkt_size > 0) {
			awg_jp_spec_applymods(spec, peer);
			awg_socket_send_buffer_to_peer(peer, spec->pkt, spec->pkt_size, 0, 0, false);
			atomic_inc(&peer->awg_jp_packet_counter);
		}
		mutex_unlock(&spec->lock);
	}

	/* Keep allocation and packet lengths consistent during link updates. */
	junk_packet_count = READ_ONCE(wg->jc);
	jmin = READ_ONCE(wg->jmin);
	jmax = READ_ONCE(wg->jmax);
	if (junk_packet_count && jmax && jmin <= jmax) {
		net_dbg_ratelimited("%s: Sending dummy junk packets to %llu (%pISpfsc)\n",
			    peer->device->dev->name, peer->internal_id,
			    &peer->endpoint.addr);

		buffer = kmalloc(jmax, GFP_KERNEL);

		while (buffer && junk_packet_count-- > 0) {
			junk_packet_size = get_random_u32_inclusive(jmin, jmax);

			get_random_bytes(buffer, junk_packet_size);
			get_random_bytes(&ds, 1);
			awg_socket_send_buffer_to_peer(peer, buffer, junk_packet_size, ds, 0, false);
		}

		kfree(buffer);
	}

	if (awg_noise_handshake_create_initiation(&packet, &peer->handshake,
			u32_range_pick_one(wg->init_header))) {
		awg_cookie_add_mac_to_packet(&packet, sizeof(packet), peer);
		awg_timers_any_authenticated_packet_traversal(peer);
		awg_timers_any_authenticated_packet_sent(peer);
		atomic64_set(&peer->last_sent_handshake,
			     ktime_get_coarse_boottime_ns());
		awg_socket_send_buffer_to_peer(peer, &packet, sizeof(packet),
					      HANDSHAKE_DSCP, wg->init_padding, true);
		awg_timers_handshake_initiated(peer);
	}
}

void awg_packet_handshake_send_worker(struct work_struct *work)
{
	struct awg_peer *peer = container_of(work, struct awg_peer,
					    transmit_handshake_work);

	awg_packet_send_handshake_initiation(peer);
	awg_peer_put(peer);
}

void awg_packet_send_queued_handshake_initiation(struct awg_peer *peer,
						bool is_retry)
{
	u16 min_timeout = !u16_range_is_zero(peer->device->rekey_timeout) ?
		u16_range_lo(peer->device->rekey_timeout) : REKEY_TIMEOUT;

	if (!is_retry) {
		peer->timer_handshake_attempts = 0;
		peer->max_handshake_attempts = !u16_range_is_zero(peer->device->max_handshake_attempts) ? u16_range_pick_one(peer->device->max_handshake_attempts) : MAX_TIMER_HANDSHAKES;
	}

	rcu_read_lock_bh();
	/* We check last_sent_handshake here in addition to the actual function
	 * we're queueing up, so that we don't queue things if not strictly
	 * necessary:
	 */
	if (!awg_birthdate_has_expired(atomic64_read(&peer->last_sent_handshake),
				      min_timeout) ||
			unlikely(READ_ONCE(peer->is_dead)))
		goto out;

	awg_peer_get(peer);
	/* Queues up calling packet_send_queued_handshakes(peer), where we do a
	 * peer_put(peer) after:
	 */
	if (!queue_work(peer->device->handshake_send_wq,
			&peer->transmit_handshake_work))
		/* If the work was already queued, we want to drop the
		 * extra reference:
		 */
		awg_peer_put(peer);
out:
	rcu_read_unlock_bh();
}

void awg_packet_send_handshake_response(struct awg_peer *peer)
{
	struct message_handshake_response packet;
	struct awg_device *wg = peer->device;

	atomic64_set(&peer->last_sent_handshake, ktime_get_coarse_boottime_ns());
	net_dbg_ratelimited("%s: Sending handshake response to peer %llu (%pISpfsc)\n",
			    peer->device->dev->name, peer->internal_id,
			    &peer->endpoint.addr);

	if (awg_noise_handshake_create_response(&packet, &peer->handshake,
			u32_range_pick_one(wg->resp_header))) {
		awg_cookie_add_mac_to_packet(&packet, sizeof(packet), peer);
		if (awg_noise_handshake_begin_session(&peer->handshake,
						     &peer->keypairs)) {
			awg_timers_session_derived(peer);
			awg_timers_any_authenticated_packet_traversal(peer);
			awg_timers_any_authenticated_packet_sent(peer);
			atomic64_set(&peer->last_sent_handshake,
				     ktime_get_coarse_boottime_ns());
			awg_socket_send_buffer_to_peer(peer, &packet,
						      sizeof(packet),
						      HANDSHAKE_DSCP,
							  wg->resp_padding, true);
		}
	}
}

void awg_packet_send_handshake_cookie(struct awg_device *wg,
				     struct sk_buff *initiating_skb,
				     __le32 sender_index)
{
	struct message_handshake_cookie packet;

	net_dbg_skb_ratelimited("%s: Sending cookie response for denied handshake message for %pISpfsc\n",
				wg->dev->name, initiating_skb);
	awg_cookie_message_create(&packet, initiating_skb, sender_index,
				 &wg->cookie_checker,
				 u32_range_pick_one(wg->cookie_header));
	awg_socket_send_buffer_as_reply_to_skb(wg, initiating_skb, &packet,
					      sizeof(packet),
						  wg->cookie_padding);
}

static int key_fresh_timeout(struct awg_peer *peer)
{
	return !u16_range_is_zero(peer->device->rekey_after_time) ? u16_range_pick_one(peer->device->rekey_after_time) : REKEY_AFTER_TIME;
}

static void keep_key_fresh(struct awg_peer *peer)
{
	struct noise_keypair *keypair;
	bool send;

	rcu_read_lock_bh();
	keypair = rcu_dereference_bh(peer->keypairs.current_keypair);
	send = keypair && READ_ONCE(keypair->sending.is_valid) &&
	       (atomic64_read(&keypair->sending_counter) > REKEY_AFTER_MESSAGES ||
		(keypair->i_am_the_initiator &&
		 awg_birthdate_has_expired(keypair->sending.birthdate, key_fresh_timeout(peer))));
	rcu_read_unlock_bh();

	if (unlikely(send))
		awg_packet_send_queued_handshake_initiation(peer, false);
}

static unsigned int calculate_skb_padding(struct sk_buff *skb)
{
	unsigned int padded_size, last_unit = skb->len;

	if (unlikely(!PACKET_CB(skb)->mtu))
		return ALIGN(last_unit, MESSAGE_PADDING_MULTIPLE) - last_unit;

	/* We do this modulo business with the MTU, just in case the networking
	 * layer gives us a packet that's bigger than the MTU. In that case, we
	 * wouldn't want the final subtraction to overflow in the case of the
	 * padded_size being clamped. Fortunately, that's very rarely the case,
	 * so we optimize for that not happening.
	 */
	if (unlikely(last_unit > PACKET_CB(skb)->mtu))
		last_unit %= PACKET_CB(skb)->mtu;

	padded_size = min(PACKET_CB(skb)->mtu,
			  ALIGN(last_unit, MESSAGE_PADDING_MULTIPLE));
	return padded_size - last_unit;
}

static bool encrypt_packet(struct sk_buff *skb, struct noise_keypair *keypair)
{
	struct awg_peer *peer = keypair->entry.peer;
	unsigned int padding_len, plaintext_len, trailer_len, packet_len;
	struct scatterlist sg[MAX_SKB_FRAGS + 8];
	u32 state[CHACHA_STATE_WORDS];
	struct message_data *header;
	struct sk_buff *trailer;
	char *crypto;
	int num_frags;
	unsigned int udp_window;
	int padding;
	u16_range_t content_padding_addition;

	padding = peer->device->transport_padding;
	content_padding_addition = peer->device->content_padding_addition;

	udp_window = padding + MESSAGE_MINIMUM_LENGTH + skb->len;
	if (READ_ONCE(peer->udp_window) < udp_window)
		WRITE_ONCE(peer->udp_window, udp_window);

	/* Force hash calculation before encryption so that flow analysis is
	 * consistent over the inner packet.
	 */
	skb_get_hash(skb);

	/* Calculate lengths. */
	packet_len = skb->len + MESSAGE_MINIMUM_LENGTH + padding;
	if (!u16_range_is_zero(content_padding_addition)) {
		padding_len = awg_peer_skb_randomize_padding_addition(peer, peer->device, packet_len);
	} else if (peer->device->random_trailers) {
		padding_len = awg_peer_skb_random_trailer(peer, peer->device, packet_len);
	} else {
		padding_len = calculate_skb_padding(skb);
	}

	trailer_len = padding_len + noise_encrypted_len(0);
	plaintext_len = skb->len + padding_len;

	/* Expand data section to have room for padding and auth tag. */
	num_frags = skb_cow_data(skb, trailer_len, &trailer);
	if (unlikely(num_frags < 0 || num_frags > ARRAY_SIZE(sg)))
		return false;

	/* Set the padding to zeros, and make sure it and the auth tag are part
	 * of the skb.
	 */
	memset(skb_tail_pointer(trailer), 0, padding_len);

	/* Expand head section to have room for our header and the network
	 * stack's headers.
	 */
	if (unlikely(skb_cow_head(skb, DATA_PACKET_HEAD_ROOM + padding) < 0))
		return false;

	/* Finalize checksum calculation for the inner packet, if required. */
	if (unlikely(skb->ip_summed == CHECKSUM_PARTIAL &&
		     skb_checksum_help(skb)))
		return false;

	/* Only after checksumming can we safely add on the padding at the end
	 * and the header.
	 */
	skb_set_inner_network_header(skb, 0);
	header = (struct message_data *)skb_push(skb, sizeof(*header));
	header->header.type = cpu_to_le32(
		u32_range_pick_one(peer->device->transport_header));
	header->key_idx = keypair->remote_index;
	header->counter = cpu_to_le64(PACKET_CB(skb)->nonce);
	pskb_put(skb, trailer, trailer_len);

	crypto = skb_push(skb, padding);
	get_random_bytes(crypto, padding);

	if (awg_header_protection_init(state, peer->device, crypto))
		chacha20_crypt(state, (u8 *)header, (u8 *)header, sizeof(*header));

	/* Now we can encrypt the scattergather segments */
	sg_init_table(sg, num_frags);
	if (skb_to_sgvec(skb, sg, sizeof(struct message_data) + padding,
			 noise_encrypted_len(plaintext_len)) <= 0)
		return false;
	return chacha20poly1305_encrypt_sg_inplace(sg, plaintext_len, NULL, 0,
						   PACKET_CB(skb)->nonce,
						   keypair->sending.key);
}

void awg_packet_send_keepalive(struct awg_peer *peer)
{
	struct sk_buff *skb;

	if (skb_queue_empty_lockless(&peer->staged_packet_queue)) {
		skb = alloc_skb(DATA_PACKET_HEAD_ROOM + MESSAGE_MINIMUM_LENGTH,
				GFP_ATOMIC);
		if (unlikely(!skb))
			return;
		skb_reserve(skb, DATA_PACKET_HEAD_ROOM);
		skb->dev = peer->device->dev;
		PACKET_CB(skb)->mtu = skb->dev->mtu;
		PACKET_CB(skb)->is_keepalive = true;
		skb_queue_tail(&peer->staged_packet_queue, skb);
		net_dbg_ratelimited("%s: Sending keepalive packet to peer %llu (%pISpfsc)\n",
				    peer->device->dev->name, peer->internal_id,
				    &peer->endpoint.addr);
	}

	awg_packet_send_staged_packets(peer);
}

static void awg_packet_create_data_done(struct awg_peer *peer, struct sk_buff *first)
{
	struct sk_buff *skb, *next;
	bool data_sent = false;

	awg_timers_any_authenticated_packet_traversal(peer);
	awg_timers_any_authenticated_packet_sent(peer);
	skb_list_walk_safe(first, skb, next) {
		bool is_keepalive = PACKET_CB(skb)->is_keepalive;

		if (likely(!awg_socket_send_skb_to_peer(peer, skb,
				PACKET_CB(skb)->ds) && !is_keepalive))
			data_sent = true;
	}

	if (likely(data_sent))
		awg_timers_data_sent(peer);

	keep_key_fresh(peer);
}

void awg_packet_tx_worker(struct work_struct *work)
{
	struct awg_peer *peer = container_of(work, struct awg_peer, transmit_packet_work);
	struct noise_keypair *keypair;
	enum packet_state state;
	struct sk_buff *first;

	while ((first = awg_prev_queue_peek(&peer->tx_queue)) != NULL &&
	       (state = atomic_read_acquire(&PACKET_CB(first)->state)) !=
		       PACKET_STATE_UNCRYPTED) {
		awg_prev_queue_drop_peeked(&peer->tx_queue);
		keypair = PACKET_CB(first)->keypair;

		if (likely(state == PACKET_STATE_CRYPTED))
			awg_packet_create_data_done(peer, first);
		else
			kfree_skb_list(first);

		awg_noise_keypair_put(keypair, false);
		awg_peer_put(peer);
		if (need_resched())
			cond_resched();
	}
}

void awg_packet_encrypt_worker(struct work_struct *work)
{
	struct crypt_queue *queue = container_of(work, struct multicore_worker,
						 work)->ptr;
	struct sk_buff *first, *skb, *next;

	while ((first = ptr_ring_consume_bh(&queue->ring)) != NULL) {
		enum packet_state state = PACKET_STATE_CRYPTED;

		skb_list_walk_safe(first, skb, next) {
			if (likely(encrypt_packet(
						  skb,
						  PACKET_CB(first)->keypair))) {
				awg_reset_packet(skb, true);
			} else {
				state = PACKET_STATE_DEAD;
				break;
			}
		}
		awg_queue_enqueue_per_peer_tx(first, state);

		if (need_resched())
			cond_resched();
	}
}

static void awg_packet_create_data(struct awg_peer *peer, struct sk_buff *first)
{
	struct awg_device *wg = peer->device;
	int ret = -EINVAL;

	rcu_read_lock_bh();
	if (unlikely(READ_ONCE(peer->is_dead)))
		goto err;

	ret = awg_queue_enqueue_per_device_and_peer(&wg->encrypt_queue, &peer->tx_queue, first,
						   wg->packet_crypt_wq);
	if (unlikely(ret == -EPIPE))
		awg_queue_enqueue_per_peer_tx(first, PACKET_STATE_DEAD);
err:
	rcu_read_unlock_bh();
	if (likely(!ret || ret == -EPIPE))
		return;
	awg_noise_keypair_put(PACKET_CB(first)->keypair, false);
	awg_peer_put(peer);
	kfree_skb_list(first);
}

void awg_packet_purge_staged_packets(struct awg_peer *peer)
{
	spin_lock_bh(&peer->staged_packet_queue.lock);
	DEV_STATS_ADD(peer->device->dev, tx_dropped,
		      peer->staged_packet_queue.qlen);
	__skb_queue_purge(&peer->staged_packet_queue);
	spin_unlock_bh(&peer->staged_packet_queue.lock);
}

void awg_packet_send_staged_packets(struct awg_peer *peer)
{
	struct noise_keypair *keypair;
	struct sk_buff_head packets;
	struct sk_buff *skb;

	/* Steal the current queue into our local one. */
	__skb_queue_head_init(&packets);
	spin_lock_bh(&peer->staged_packet_queue.lock);
	skb_queue_splice_init(&peer->staged_packet_queue, &packets);
	spin_unlock_bh(&peer->staged_packet_queue.lock);
	if (unlikely(skb_queue_empty(&packets)))
		return;

	/* First we make sure we have a valid reference to a valid key. */
	rcu_read_lock_bh();
	keypair = awg_noise_keypair_get(
		rcu_dereference_bh(peer->keypairs.current_keypair));
	rcu_read_unlock_bh();
	if (unlikely(!keypair))
		goto out_nokey;
	if (unlikely(!READ_ONCE(keypair->sending.is_valid)))
		goto out_nokey;
	if (unlikely(awg_birthdate_has_expired(keypair->sending.birthdate,
					      REJECT_AFTER_TIME)))
		goto out_invalid;

	/* After we know we have a somewhat valid key, we now try to assign
	 * nonces to all of the packets in the queue. If we can't assign nonces
	 * for all of them, we just consider it a failure and wait for the next
	 * handshake.
	 */
	skb_queue_walk(&packets, skb) {
		/* 0 for no outer TOS: no leak. TODO: at some later point, we
		 * might consider using flowi->tos as outer instead.
		 */
		PACKET_CB(skb)->ds = ip_tunnel_ecn_encap(0, ip_hdr(skb), skb);
		PACKET_CB(skb)->nonce =
				atomic64_inc_return(&keypair->sending_counter) - 1;
		if (unlikely(PACKET_CB(skb)->nonce >= REJECT_AFTER_MESSAGES))
			goto out_invalid;
	}

	packets.prev->next = NULL;
	awg_peer_get(keypair->entry.peer);
	PACKET_CB(packets.next)->keypair = keypair;
	awg_packet_create_data(peer, packets.next);
	return;

out_invalid:
	WRITE_ONCE(keypair->sending.is_valid, false);
out_nokey:
	awg_noise_keypair_put(keypair, false);

	/* We orphan the packets if we're waiting on a handshake, so that they
	 * don't block a socket's pool.
	 */
	skb_queue_walk(&packets, skb)
		skb_orphan(skb);
	/* Then we put them back on the top of the queue. We're not too
	 * concerned about accidentally getting things a little out of order if
	 * packets are being added really fast, because this queue is for before
	 * packets can even be sent and it's small anyway.
	 */
	spin_lock_bh(&peer->staged_packet_queue.lock);
	skb_queue_splice(&packets, &peer->staged_packet_queue);
	spin_unlock_bh(&peer->staged_packet_queue.lock);

	/* If we're exiting because there's something wrong with the key, it
	 * means we should initiate a new handshake.
	 */
	awg_packet_send_queued_handshake_initiation(peer, false);
}
