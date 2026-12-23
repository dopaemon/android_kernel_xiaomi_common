/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _XM_IIO_H
#define _XM_IIO_H

#include <linux/fwnode.h>
#include <linux/iio/iio.h>

/* Xiaomi power-supply cells contain channel IDs, not array indices. */
static inline int xm_iio_xlate(struct iio_dev *indio_dev,
			       const struct fwnode_reference_args *spec)
{
	int i;

	if (spec->nargs != 1)
		return -EINVAL;
	for (i = 0; i < indio_dev->num_channels; i++)
		if (indio_dev->channels[i].channel == spec->args[0])
			return i;

	return -EINVAL;
}

#endif
