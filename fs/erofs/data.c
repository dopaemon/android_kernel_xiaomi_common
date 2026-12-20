// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2017-2018 HUAWEI, Inc.
 *             https://www.huawei.com/
 * Copyright (C) 2021, Alibaba Cloud
 */
#include "internal.h"
#include <linux/filelock.h>
#include <linux/sched/mm.h>
#include <trace/events/erofs.h>

void erofs_unmap_metabuf(struct erofs_buf *buf)
{
	if (!buf->base)
		return;
	kunmap_local(buf->base);
	buf->base = NULL;
}

void erofs_put_metabuf(struct erofs_buf *buf)
{
	if (!buf->page)
		return;
	erofs_unmap_metabuf(buf);
	folio_put(page_folio(buf->page));
	buf->page = NULL;
}

void *erofs_bread(struct erofs_buf *buf, erofs_off_t offset, bool need_kmap)
{
	pgoff_t index = (buf->off + offset) >> PAGE_SHIFT;
	struct folio *folio = NULL;

	if (buf->page) {
		folio = page_folio(buf->page);
		if (folio->mapping != buf->mapping)
			/* the cached folio belongs to another address_space */
			folio = NULL;
		else if (folio_file_page(folio, index) != buf->page)
			erofs_unmap_metabuf(buf);
	}
	if (!folio || !folio_contains(folio, index)) {
		erofs_put_metabuf(buf);
		folio = read_cache_folio(buf->mapping, index,
				buf->mc ? erofs_read_meta_folio : NULL, NULL);
		if (IS_ERR(folio))
			return folio;
	}
	buf->page = folio_file_page(folio, index);
	if (!need_kmap)
		return NULL;
	if (!buf->base)
		buf->base = kmap_local_page(buf->page);
	return buf->base + ((buf->off + offset) & ~PAGE_MASK);
}

int erofs_init_metabuf(struct erofs_buf *buf, struct super_block *sb,
		       bool in_metabox)
{
	struct erofs_sb_info *sbi = EROFS_SB(sb);

	buf->mc = false;
	buf->off = 0;
	if (in_metabox) {
		if (unlikely(!sbi->metabox_inode))
			return -EFSCORRUPTED;
		buf->mapping = sbi->metabox_inode->i_mapping;
		return 0;
	}
	if (erofs_is_fileio_mode(sbi)) {
		buf->mapping = sbi->managed_cache->i_mapping;
		buf->mc = true;
	} else {
		buf->off = sbi->dif0.fsoff;
		buf->mapping = sb->s_bdev->bd_inode->i_mapping;
	}
	return 0;
}

void *erofs_read_metabuf(struct erofs_buf *buf, struct super_block *sb,
			 erofs_off_t offset, bool in_metabox)
{
	int err;

	err = erofs_init_metabuf(buf, sb, in_metabox);
	if (err)
		return ERR_PTR(err);
	return erofs_bread(buf, offset, true);
}

static int erofs_map_chunks(struct inode *inode, struct erofs_map_blocks *map)
{
	struct erofs_buf buf = __EROFS_BUF_INITIALIZER;
	struct super_block *sb = inode->i_sb;
	struct erofs_inode *vi = EROFS_I(inode);
	struct erofs_inode_chunk_index *idx;
	unsigned int unit = vi->chunkformat & EROFS_CHUNK_FORMAT_INDEXES ?
		sizeof(*idx) : EROFS_BLOCK_MAP_ENTRY_SIZE;
	erofs_blk_t addrmask = (vi->chunkformat & EROFS_CHUNK_FORMAT_48BIT) ?
		BIT_ULL(48) - 1 : BIT_ULL(32) - 1;
	u64 nr = map->m_la >> vi->chunkbits, chunksize = 1ULL << vi->chunkbits;
	erofs_off_t pos = ALIGN(erofs_iloc(inode) + vi->inode_isize +
				vi->xattr_isize, unit) + unit * nr;
	/* m_llen will be clamped to EOF in the end */
	erofs_off_t endpos = round_up(pos + 1, sb->s_blocksize);
	u64 last, addr;

	idx = erofs_read_metabuf(&buf, sb, pos, erofs_inode_in_metabox(inode));
	if (IS_ERR(idx))
		return PTR_ERR(idx);

	map->m_la = nr << vi->chunkbits;
	map->m_llen = 0;
	nr = 0;
	do {
		if (unit == EROFS_BLOCK_MAP_ENTRY_SIZE) {
			addr = le32_to_cpu(((__le32 *)idx)[nr]);
			if (addr == (u32)EROFS_NULL_ADDR)
				addr = EROFS_NULL_ADDR;
		} else {
			addr = (((u64)le16_to_cpu(idx[nr].startblk_hi) << 32) |
				le32_to_cpu(idx[nr].startblk_lo)) & addrmask;
			if (addr ^ (EROFS_NULL_ADDR & addrmask))
				addr |= (u64)(le16_to_cpu(idx[nr].device_id) &
					EROFS_SB(sb)->device_id_mask) << 48;
			else
				addr = EROFS_NULL_ADDR;
		}
		if (!nr) {
			last = addr;
			continue;
		}
		/* expand and account the prior chunk here */
		map->m_llen += chunksize;
		if (last != EROFS_NULL_ADDR)
			last += erofs_blknr(sb, chunksize);
	} while (addr == last && pos + (++nr) * unit < endpos);

	if (last != EROFS_NULL_ADDR) {
		map->m_pa = erofs_pos(sb, last & addrmask) - map->m_llen;
		map->m_deviceid = last >> 48;
		map->m_flags = EROFS_MAP_MAPPED;
	}
	if (addr == last)
		map->m_llen += chunksize;
	map->m_llen = min_t(erofs_off_t, map->m_llen,
			round_up(inode->i_size - map->m_la, sb->s_blocksize));
	erofs_put_metabuf(&buf);
	return 0;
}

int erofs_map_blocks(struct inode *inode, struct erofs_map_blocks *map)
{
	struct super_block *sb = inode->i_sb;
	struct erofs_inode *vi = EROFS_I(inode);
	bool tailinline = (vi->datalayout == EROFS_INODE_FLAT_INLINE);
	erofs_off_t pos;
	int err = 0;

	trace_erofs_map_blocks_enter(inode, map, 0);
	map->m_deviceid = 0;
	map->m_flags = 0;
	if (map->m_la >= inode->i_size)
		goto out;
	if (vi->datalayout == EROFS_INODE_CHUNK_BASED) {
		err = erofs_map_chunks(inode, map);
	} else if (tailinline || vi->startblk != EROFS_NULL_ADDR) {
		pos = erofs_pos(sb, erofs_iblks(inode) - tailinline);
		map->m_flags = EROFS_MAP_MAPPED;
		if (map->m_la < pos) {
			map->m_pa = erofs_pos(sb, vi->startblk) + map->m_la;
			map->m_llen = pos - map->m_la;
		} else {
			map->m_pa = erofs_iloc(inode) + vi->inode_isize +
				vi->xattr_isize + erofs_blkoff(sb, map->m_la);
			map->m_llen = inode->i_size - map->m_la;
			map->m_flags |= EROFS_MAP_META;
			if (erofs_blkoff(sb, map->m_pa) + map->m_llen >
			    sb->s_blocksize) {
				erofs_err(sb, "inline data across blocks @ nid %llu", vi->nid);
				return -EFSCORRUPTED;
			}
		}
	}
out:
	map->m_plen = err ? 0 : map->m_llen;
	trace_erofs_map_blocks_exit(inode, map, 0, err);
	return err;
}

static void erofs_fill_from_devinfo(struct erofs_map_dev *map,
		struct super_block *sb, struct erofs_device_info *dif)
{
	map->m_sb = sb;
	map->m_dif = dif;
	map->m_bdev = dif->bdev_handle ? dif->bdev_handle->bdev : NULL;
}

int erofs_map_dev(struct super_block *sb, struct erofs_map_dev *map)
{
	struct erofs_dev_context *devs = EROFS_SB(sb)->devs;
	struct erofs_device_info *dif;
	erofs_off_t startoff;
	int id;

	erofs_fill_from_devinfo(map, sb, &EROFS_SB(sb)->dif0);
	map->m_bdev = sb->s_bdev;	/* use s_bdev for the primary device */
	if (map->m_deviceid) {
		down_read(&devs->rwsem);
		dif = idr_find(&devs->tree, map->m_deviceid - 1);
		if (!dif) {
			up_read(&devs->rwsem);
			return -ENODEV;
		}
		if (devs->flatdev) {
			map->m_pa += erofs_pos(sb, dif->uniaddr);
			up_read(&devs->rwsem);
			return 0;
		}
		erofs_fill_from_devinfo(map, sb, dif);
		up_read(&devs->rwsem);
	} else if (devs->extra_devices && !devs->flatdev) {
		down_read(&devs->rwsem);
		idr_for_each_entry(&devs->tree, dif, id) {
			if (!dif->uniaddr)
				continue;

			startoff = erofs_pos(sb, dif->uniaddr);
			if (map->m_pa >= startoff &&
			    map->m_pa < startoff + erofs_pos(sb, dif->blocks)) {
				map->m_pa -= startoff;
				erofs_fill_from_devinfo(map, sb, dif);
				break;
			}
		}
		up_read(&devs->rwsem);
	}
	return 0;
}

/*
 * bit 30: I/O error occurred on this folio
 * bit 29: CPU has dirty data in D-cache (needs aliasing handling);
 * bit 0 - 28: remaining parts to complete this folio, biased by 1 so that
 *	       ->private stays non-NULL while the folio is attached
 */
#define EROFS_ONLINEFOLIO_EIO		30
#define EROFS_ONLINEFOLIO_DIRTY		29
#define EROFS_ONLINEFOLIO_COUNT_MASK	(BIT(EROFS_ONLINEFOLIO_DIRTY) - 1)
#define EROFS_ONLINEFOLIO_BIAS		1

void erofs_onlinefolio_init(struct folio *folio)
{
	union {
		atomic_t o;
		void *v;
	} u = { .o = ATOMIC_INIT(1 + EROFS_ONLINEFOLIO_BIAS) };

	/* valid only if file-backed folio is locked */
	folio_attach_private(folio, u.v);
}

void erofs_onlinefolio_split(struct folio *folio)
{
	atomic_inc((atomic_t *)&folio->private);
}

void erofs_onlinefolio_end(struct folio *folio, int err, bool dirty)
{
	int orig, v;

	do {
		orig = atomic_read((atomic_t *)&folio->private);
		DBG_BUGON((orig & EROFS_ONLINEFOLIO_COUNT_MASK) <= EROFS_ONLINEFOLIO_BIAS);
		v = dirty << EROFS_ONLINEFOLIO_DIRTY;
		v |= (orig - 1) | (!!err << EROFS_ONLINEFOLIO_EIO);
	} while (atomic_cmpxchg((atomic_t *)&folio->private, orig, v) != orig);

	if ((v & EROFS_ONLINEFOLIO_COUNT_MASK) != EROFS_ONLINEFOLIO_BIAS)
		return;
	folio_detach_private(folio);
	if (v & BIT(EROFS_ONLINEFOLIO_DIRTY))
		flush_dcache_folio(folio);
	folio_end_read(folio, !(v & BIT(EROFS_ONLINEFOLIO_EIO)));
}

static int erofs_iomap_begin(struct inode *inode, loff_t offset, loff_t length,
		unsigned int flags, struct iomap *iomap, struct iomap *srcmap)
{
	struct super_block *sb = inode->i_sb;
	struct erofs_map_blocks map;
	struct erofs_map_dev mdev;
	int ret;

	map.m_la = offset;
	map.m_llen = length;
	ret = erofs_map_blocks(inode, &map);
	if (ret < 0)
		return ret;

	iomap->offset = map.m_la;
	iomap->length = map.m_llen;
	iomap->flags = 0;
	iomap->addr = IOMAP_NULL_ADDR;
	iomap->private = NULL;
	if (!(map.m_flags & EROFS_MAP_MAPPED)) {
		iomap->type = IOMAP_HOLE;
		return 0;
	}

	if (!(map.m_flags & EROFS_MAP_META) || !erofs_inode_in_metabox(inode)) {
		mdev = (struct erofs_map_dev) {
			.m_deviceid = map.m_deviceid,
			.m_pa = map.m_pa,
		};
		ret = erofs_map_dev(sb, &mdev);
		if (ret)
			return ret;

		iomap->private = mdev.m_dif;
		if (flags & IOMAP_DAX)
			iomap->dax_dev = mdev.m_dif->dax_dev;
		else
			iomap->bdev = mdev.m_bdev;
		iomap->addr = mdev.m_dif->fsoff + mdev.m_pa;
		if (flags & IOMAP_DAX)
			iomap->addr += mdev.m_dif->dax_part_off;
	}

	if (map.m_flags & EROFS_MAP_META) {
		iomap->type = IOMAP_INLINE;
		/* read context should read the inlined data */
		if (!(flags & IOMAP_REPORT)) {
			struct erofs_buf buf = __EROFS_BUF_INITIALIZER;
			void *ptr;

			ptr = erofs_read_metabuf(&buf, sb, map.m_pa,
						 erofs_inode_in_metabox(inode));
			if (IS_ERR(ptr))
				return PTR_ERR(ptr);
			iomap->inline_data = ptr;
			iomap->private = buf.base;
		}
	} else {
		iomap->type = IOMAP_MAPPED;
	}
	return 0;
}

static int erofs_iomap_end(struct inode *inode, loff_t pos, loff_t length,
		ssize_t written, unsigned int flags, struct iomap *iomap)
{
	if (iomap->type == IOMAP_INLINE && iomap->inline_data) {
		struct erofs_buf buf = {
			.page = kmap_to_page(iomap->private),
			.base = iomap->private,
		};

		erofs_put_metabuf(&buf);
	}
	return written;
}

static const struct iomap_ops erofs_iomap_ops = {
	.iomap_begin = erofs_iomap_begin,
	.iomap_end = erofs_iomap_end,
};

int erofs_fiemap(struct inode *inode, struct fiemap_extent_info *fieinfo,
		 u64 start, u64 len)
{
	if (erofs_inode_is_data_compressed(EROFS_I(inode)->datalayout)) {
		if (!IS_ENABLED(CONFIG_EROFS_FS_ZIP))
			return -EOPNOTSUPP;
		return iomap_fiemap(inode, fieinfo, start, len,
				    &z_erofs_iomap_report_ops);
	}
	return iomap_fiemap(inode, fieinfo, start, len, &erofs_iomap_ops);
}

static void erofs_read_endio(struct bio *bio)
{
	struct folio_iter fi;
	int err = blk_status_to_errno(bio->bi_status);

	bio_for_each_folio_all(fi, bio)
		erofs_onlinefolio_end(fi.folio, err, false);
	if (bio->bi_bdev)
		bio_put(bio);
}

static void erofs_submit_read(struct bio *bio)
{
	if (bio->bi_bdev)
		submit_bio(bio);
	else
		erofs_fileio_submit_bio(bio);
}

/*
 * Linux 6.6 iomap_read_folio() only submits block I/O against the folio's
 * host inode.  Iterate the real inode explicitly for file-backed images and
 * shared inodes, counting each queued range before unlocking the folio.
 */
static void erofs_read_mapped_folio(struct inode *inode, struct folio *folio,
				    struct bio **pending, bool readahead)
{
	struct iomap_iter iter = {
		.inode = inode,
		.pos = folio_pos(folio),
		.len = folio_size(folio),
	};
	struct bio *bio = *pending;
	int ret;

	erofs_onlinefolio_init(folio);
	while ((ret = iomap_iter(&iter, &erofs_iomap_ops)) > 0) {
		struct iomap *iomap = &iter.iomap;
		size_t off = offset_in_folio(folio, iter.pos);
		size_t len = iomap_length(&iter);
		sector_t sector;

		iter.processed = len;
		if (iomap->type == IOMAP_HOLE) {
			folio_zero_range(folio, off, len);
			continue;
		}
		if (iomap->type == IOMAP_INLINE) {
			memcpy_to_folio(folio, off,
					iomap_inline_data(iomap, iter.pos), len);
			continue;
		}

		sector = iomap_sector(iomap, iter.pos);
		/* Add at most one range per folio to each bio. */
		if (!bio || off || bio->bi_private != iomap->private ||
		    bio_end_sector(bio) != sector ||
		    !bio_add_folio(bio, folio, len, off)) {
			if (bio)
				erofs_submit_read(bio);
			if (iomap->bdev) {
				bio = bio_alloc(iomap->bdev, BIO_MAX_VECS,
						REQ_OP_READ, GFP_NOIO);
			} else {
				struct erofs_map_dev dev = {
					.m_sb = inode->i_sb,
					.m_dif = iomap->private,
				};

				bio = erofs_fileio_bio_alloc(&dev);
			}
			if (readahead)
				bio->bi_opf |= REQ_RAHEAD;
			bio->bi_end_io = erofs_read_endio;
			bio->bi_private = iomap->private;
			bio->bi_iter.bi_sector = sector;
			bio_add_folio_nofail(bio, folio, len, off);
		}
		erofs_onlinefolio_split(folio);
	}
	*pending = bio;
	erofs_onlinefolio_end(folio, ret, false);
}

static int erofs_read_folio(struct file *file, struct folio *folio)
{
	struct bio *bio = NULL;
	bool need_iput;
	struct inode *inode = erofs_real_inode(folio_inode(folio), &need_iput);

	trace_erofs_read_folio(inode, folio, true);
	if (!need_iput && !erofs_is_fileio_mode(EROFS_I_SB(inode)))
		return iomap_read_folio(folio, &erofs_iomap_ops);
	erofs_read_mapped_folio(inode, folio, &bio, false);
	if (bio)
		erofs_submit_read(bio);
	if (need_iput)
		iput(inode);
	return 0;
}

static void erofs_readahead(struct readahead_control *rac)
{
	struct bio *bio = NULL;
	struct folio *folio;
	bool need_iput;
	struct inode *inode = erofs_real_inode(rac->mapping->host, &need_iput);

	trace_erofs_readahead(inode, readahead_index(rac),
			      readahead_count(rac), true);
	if (!need_iput && !erofs_is_fileio_mode(EROFS_I_SB(inode))) {
		iomap_readahead(rac, &erofs_iomap_ops);
		return;
	}
	while ((folio = readahead_folio(rac)))
		erofs_read_mapped_folio(inode, folio, &bio, true);
	if (bio)
		erofs_submit_read(bio);
	if (need_iput)
		iput(inode);
}

static sector_t erofs_bmap(struct address_space *mapping, sector_t block)
{
	return iomap_bmap(mapping, block, &erofs_iomap_ops);
}

static int erofs_file_open(struct inode *inode, struct file *file)
{
	file->f_mode |= FMODE_CAN_ODIRECT;
	return 0;
}

static ssize_t erofs_file_read_iter(struct kiocb *iocb, struct iov_iter *to)
{
	struct inode *inode = file_inode(iocb->ki_filp);

	/* no need taking (shared) inode lock since it's a ro filesystem */
	if (!iov_iter_count(to))
		return 0;

	if (IS_ENABLED(CONFIG_FS_DAX) && IS_DAX(inode))
		return dax_iomap_rw(iocb, to, &erofs_iomap_ops);

	if (iocb->ki_flags & IOCB_DIRECT) {
		if (erofs_inode_is_data_compressed(EROFS_I(inode)->datalayout)) {
			iocb->ki_flags &= ~IOCB_DIRECT;
		} else if (inode->i_sb->s_bdev) {
			unsigned int mask = bdev_logical_block_size(inode->i_sb->s_bdev) - 1;

			if ((iocb->ki_pos | iov_iter_count(to) |
			     iov_iter_alignment(to)) & mask)
				return -EINVAL;
			return iomap_dio_rw(iocb, to, &erofs_iomap_ops,
					    NULL, 0, NULL, 0);
		}
	}
	return filemap_read(iocb, to, 0);
}

const struct address_space_operations erofs_aops = {
	.read_folio = erofs_read_folio,
	.readahead = erofs_readahead,
	.bmap = erofs_bmap,
	.release_folio = iomap_release_folio,
	.invalidate_folio = iomap_invalidate_folio,
};

#ifdef CONFIG_FS_DAX
static vm_fault_t erofs_dax_huge_fault(struct vm_fault *vmf,
		unsigned int order)
{
	return dax_iomap_fault(vmf, order, NULL, NULL, &erofs_iomap_ops);
}

static vm_fault_t erofs_dax_fault(struct vm_fault *vmf)
{
	return erofs_dax_huge_fault(vmf, 0);
}

static const struct vm_operations_struct erofs_dax_vm_ops = {
	.fault		= erofs_dax_fault,
	.huge_fault	= erofs_dax_huge_fault,
};

static int erofs_file_mmap(struct file *file, struct vm_area_struct *vma)
{
	if (!IS_DAX(file_inode(file)))
		return generic_file_readonly_mmap(file, vma);

	if ((vma->vm_flags & VM_SHARED) && (vma->vm_flags & VM_MAYWRITE))
		return -EINVAL;

	vma->vm_ops = &erofs_dax_vm_ops;
	vm_flags_set(vma, VM_HUGEPAGE);
	return 0;
}
#else
#define erofs_file_mmap	generic_file_readonly_mmap
#endif

loff_t erofs_file_llseek(struct file *file, loff_t offset, int whence)
{
	struct inode *inode = file->f_mapping->host;
	const struct iomap_ops *ops = &erofs_iomap_ops;

	if (erofs_inode_is_data_compressed(EROFS_I(inode)->datalayout)) {
		if (!IS_ENABLED(CONFIG_EROFS_FS_ZIP))
			return generic_file_llseek(file, offset, whence);
		ops = &z_erofs_iomap_report_ops;
	}

	if (whence == SEEK_HOLE)
		offset = iomap_seek_hole(inode, offset, ops);
	else if (whence == SEEK_DATA)
		offset = iomap_seek_data(inode, offset, ops);
	else
		return generic_file_llseek(file, offset, whence);

	if (offset < 0)
		return offset;
	return vfs_setpos(file, offset, inode->i_sb->s_maxbytes);
}

const struct file_operations erofs_file_fops = {
	.open		= erofs_file_open,
	.llseek		= erofs_file_llseek,
	.read_iter	= erofs_file_read_iter,
	.unlocked_ioctl = erofs_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl   = erofs_compat_ioctl,
#endif
	.mmap		= erofs_file_mmap,
	.get_unmapped_area = thp_get_unmapped_area,
	.splice_read	= filemap_splice_read,
	.setlease	= generic_setlease,
};
