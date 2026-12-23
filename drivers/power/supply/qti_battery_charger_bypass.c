// SPDX-License-Identifier: GPL-2.0-only
/*
 * Xiaomi Waipio GLINK charging control. The battery FCC vote and the USB
 * input limit are independent. Leave source selection, ICL, cooling and
 * safety limits to the existing firmware and thermal clients.
 */
#include <linux/device.h>
#include <linux/module.h>
#include <linux/power_supply.h>
#include <linux/soc/qcom/qti_pmic_glink.h>

#include "qti_battery_charger.h"

#define XM_BYPASS_CHECK_MS	5000
#define XM_BYPASS_REPEAT_MS	250

static int xm_read(struct battery_chg_dev *bcdev, enum psy_type type, u32 id, u32 *val)
{
	return battery_chg_xfer_property(bcdev, type, id, false, val);
}

static int xm_write_fcc(struct battery_chg_dev *bcdev, u32 ua)
{
	return battery_chg_xfer_property(bcdev, PSY_TYPE_BATTERY, BATT_CONSTANT_CURRENT,
					 true, &ua);
}

/*
 * Compose the two AP-side FCC requests separately from the cooling level.
 * The firmware's effective reading can include thermal and other votes.
 * Replaying that reading as a new AP request would pin a stale limit.
 */
static u32 xm_normal_fcc(struct battery_chg_dev *bcdev)
{
	u32 ua = bcdev->requested_fcc_ua;

	if (bcdev->restrict_chg_en)
		ua = min(ua, bcdev->restrict_fcc_ua);
	return ua;
}

/* Serialize with both the bypass worker and the other sysfs writers. */
int xm_bypass_set_fcc(struct battery_chg_dev *bcdev, enum xm_fcc_request request,
		      u32 value)
{
	u32 previous;
	int rc;

	guard(mutex)(&bcdev->bypass_lock);
	if (bcdev->bypass_stopped)
		return -ESHUTDOWN;

	switch (request) {
	case XM_FCC_CURRENT:
		previous = bcdev->requested_fcc_ua;
		bcdev->requested_fcc_ua = value;
		break;
	case XM_FCC_RESTRICT:
		previous = bcdev->restrict_chg_en;
		bcdev->restrict_chg_en = value;
		break;
	case XM_FCC_RESTRICT_CURRENT:
		previous = bcdev->restrict_fcc_ua;
		bcdev->restrict_fcc_ua = value;
		if (!bcdev->restrict_chg_en)
			return 0;
		break;
	default:
		return -EINVAL;
	}

	/* Keep the latest request for release, including a separate zero vote. */
	if (bcdev->bypass_state != XM_BYPASS_OFF)
		return 0;

	rc = xm_write_fcc(bcdev, xm_normal_fcc(bcdev));
	if (rc) {
		if (request == XM_FCC_CURRENT)
			bcdev->requested_fcc_ua = previous;
		else if (request == XM_FCC_RESTRICT)
			bcdev->restrict_chg_en = previous;
		else
			bcdev->restrict_fcc_ua = previous;
	}
	return rc;
}

/* Always check the local interlocks, USB input and battery health. */
static int xm_bypass_input_status(struct battery_chg_dev *bcdev)
{
	u32 val;
	int rc;

	if (bcdev->mtbf_current || READ_ONCE(bcdev->reverse_chg_flag) ||
	    READ_ONCE(bcdev->boost_mode))
		return -EBUSY;
	if (READ_ONCE(bcdev->report_power_absent) || READ_ONCE(bcdev->report_connector_temp))
		return -EPERM;
	rc = xm_read(bcdev, PSY_TYPE_USB, USB_ONLINE, &val);
	if (rc || val != 1)
		return rc ?: -ENODEV;
	rc = xm_read(bcdev, PSY_TYPE_BATTERY, BATT_HEALTH, &val);
	if (rc || val != POWER_SUPPLY_HEALTH_GOOD)
		return rc ?: -EPERM;
	return 0;
}

static int xm_bypass_allowed(struct battery_chg_dev *bcdev)
{
	u32 val;
	int rc;

	rc = xm_bypass_input_status(bcdev);
	if (rc)
		return rc;
	rc = xm_read(bcdev, PSY_TYPE_WLS, WLS_ONLINE, &val);
	if (rc || val)
		return rc ?: -EBUSY;
	if (bcdev->support_reverse_chg) {
		/* WLS boost has a common ID across the different Xiaomi XM layouts. */
		rc = xm_read(bcdev, PSY_TYPE_WLS, WLS_BOOST_EN, &val);
		if (rc || val)
			return rc ?: -EBUSY;
	}
	rc = xm_read(bcdev, PSY_TYPE_XM, XM_PROP_VBUS_DISABLE, &val);
	if (rc || val)
		return rc ?: -EBUSY;
	rc = xm_read(bcdev, PSY_TYPE_XM, XM_PROP_INPUT_SUSPEND, &val);
	if (rc || val)
		return rc ?: -EBUSY;

	rc = xm_read(bcdev, PSY_TYPE_BATTERY, BATT_PRESENT, &val);
	if (rc || val != 1)
		return rc ?: -ENODEV;

	/* Use real pack measurements even when fake_soc is set. */
	rc = xm_read(bcdev, PSY_TYPE_BATTERY, BATT_CAPACITY, &val);
	if (rc || val < 100 || val > 10000)
		return rc ?: -ERANGE;
	rc = xm_read(bcdev, PSY_TYPE_BATTERY, BATT_VOLT_NOW, &val);
	if (rc || (s32)val <= 0 || val / 1000 <= bcdev->shutdown_volt_mv)
		return rc ?: -ERANGE;
	return 0;
}

static void xm_bypass_schedule(struct battery_chg_dev *bcdev)
{
	if (!bcdev->bypass_stopped)
		mod_delayed_work(system_wq, &bcdev->bypass_work,
				 msecs_to_jiffies(XM_BYPASS_CHECK_MS));
}

static int xm_bypass_release(struct battery_chg_dev *bcdev)
{
	int rc;

	lockdep_assert_held(&bcdev->bypass_lock);
	if (bcdev->bypass_state == XM_BYPASS_OFF)
		return 0;

	/*
	 * A timed out write may have reached the DSP. Retain ownership until
	 * restoration is acknowledged, including across a GLINK restart.
	 */
	bcdev->bypass_state = XM_BYPASS_RELEASING;
	rc = xm_write_fcc(bcdev, xm_normal_fcc(bcdev));
	if (rc) {
		xm_bypass_schedule(bcdev);
		return rc;
	}

	bcdev->bypass_state = XM_BYPASS_OFF;
	cancel_delayed_work(&bcdev->bypass_work);
	return 0;
}

static int xm_bypass_verify(struct battery_chg_dev *bcdev)
{
	u32 ua;
	int rc;

	rc = xm_read(bcdev, PSY_TYPE_BATTERY, BATT_CONSTANT_CURRENT, &ua);
	if (rc)
		return rc;
	if (bcdev->bypass_generation != atomic_read(&bcdev->link_generation))
		return -ENOTCONN;
	return ua ? -EOPNOTSUPP : 0;
}

static int xm_bypass_enable(struct battery_chg_dev *bcdev, bool repeat)
{
	int rc, restore;

	lockdep_assert_held(&bcdev->bypass_lock);
	if (bcdev->bypass_state == XM_BYPASS_RELEASING)
		return -EBUSY;

	if (bcdev->bypass_state == XM_BYPASS_OFF)
		bcdev->bypass_generation = atomic_read(&bcdev->link_generation);
	else if (bcdev->bypass_generation != atomic_read(&bcdev->link_generation)) {
		rc = -ENOTCONN;
		goto release;
	}

	/*
	 * A burst of identical sysfs writes does not install another vote.
	 * Require a live FCC reply but never extend the last full check or
	 * postpone the watchdog. Notifications and recovery always take
	 * the full path, including when queued during this transaction.
	 */
	if (repeat && time_before(jiffies, bcdev->bypass_checked +
				  msecs_to_jiffies(XM_BYPASS_REPEAT_MS)) &&
	    !work_busy(&bcdev->battery_check_work) && !work_busy(&bcdev->usb_type_work)) {
		rc = xm_bypass_input_status(bcdev);
		if (!rc)
			rc = xm_bypass_verify(bcdev);
		if (rc)
			goto release;
		return 0;
	}

	rc = xm_bypass_allowed(bcdev);
	if (rc)
		goto release;

	if (bcdev->bypass_state == XM_BYPASS_OFF) {
		/* Do not start an override if the firmware cannot report FCC. */
		u32 ua;

		rc = xm_read(bcdev, PSY_TYPE_BATTERY, BATT_CONSTANT_CURRENT, &ua);
		if (rc)
			return rc;
		if (!ua && xm_normal_fcc(bcdev))
			return -EBUSY;
		if (bcdev->bypass_generation != atomic_read(&bcdev->link_generation))
			return -ENOTCONN;
		rc = xm_write_fcc(bcdev, 0);
		/* An explicit rejection has not installed a vote. */
		if (rc == -ENODATA || rc == -EBUSY)
			return rc;
		bcdev->bypass_state = XM_BYPASS_RELEASING;
		if (rc)
			goto release;

		/* Losing input during the SET can itself make FCC read as zero. */
		rc = xm_bypass_allowed(bcdev);
		if (rc)
			goto release;
	}
	rc = xm_bypass_verify(bcdev);
	if (rc)
		goto release;

	bcdev->bypass_state = XM_BYPASS_ON;
	bcdev->bypass_checked = jiffies;
	xm_bypass_schedule(bcdev);
	return 0;
release:
	restore = xm_bypass_release(bcdev);
	return restore ?: rc;
}

enum xm_bypass_action {
	XM_INHIBIT,
	XM_RELEASE,
	XM_CHECK,
	XM_LINK_UP,
};

static int xm_bypass_update(struct battery_chg_dev *bcdev, enum xm_bypass_action action,
			    bool *validated)
{
	struct power_supply *batt = bcdev->psy_list[PSY_TYPE_BATTERY].psy;
	enum xm_bypass_state old;
	bool changed, repeat;
	int rc;

	scoped_guard(mutex, &bcdev->bypass_lock) {
		if (bcdev->bypass_stopped)
			return -ESHUTDOWN;
		old = bcdev->bypass_state;
		repeat = action == XM_INHIBIT && old == XM_BYPASS_ON;
		if (action == XM_LINK_UP && old == XM_BYPASS_OFF) {
			/*
			 * The DSP may have discarded the normal AP vote, including
			 * an independent zero. Leave the firmware alone if there
			 * was no request. Reuse the release path for retries.
			 */
			if (xm_normal_fcc(bcdev) == U32_MAX)
				return 0;
			bcdev->bypass_state = XM_BYPASS_RELEASING;
		}
		if (action == XM_CHECK || action == XM_LINK_UP) {
			if (bcdev->bypass_state == XM_BYPASS_OFF)
				return 0;
			action = bcdev->bypass_state == XM_BYPASS_ON ?
				 XM_INHIBIT : XM_RELEASE;
		}
		rc = action == XM_INHIBIT ? xm_bypass_enable(bcdev, repeat) :
					    xm_bypass_release(bcdev);
		if (validated)
			*validated = !rc && bcdev->bypass_state == XM_BYPASS_ON;
		changed = old != bcdev->bypass_state;
	}

	if (changed && batt) {
		sysfs_notify(&batt->dev.kobj, NULL, "battery_charging_enabled");
		power_supply_changed(batt);
	}
	return rc;
}

int xm_bypass_set(struct battery_chg_dev *bcdev, bool inhibit)
{
	return xm_bypass_update(bcdev, inhibit ? XM_INHIBIT : XM_RELEASE, NULL);
}

void xm_bypass_link_up(struct battery_chg_dev *bcdev)
{
	int rc = xm_bypass_update(bcdev, XM_LINK_UP, NULL);

	if (rc && rc != -ESHUTDOWN && rc != -ENOTCONN)
		dev_warn_ratelimited(bcdev->dev, "Failed to restore charge policy: %d\n", rc);
}

/* True only after a successful full set of fresh measurements. */
bool xm_bypass_check(struct battery_chg_dev *bcdev)
{
	bool validated = false;
	int rc = xm_bypass_update(bcdev, XM_CHECK, &validated);

	if (rc && rc != -ESHUTDOWN && rc != -ENODEV)
		dev_warn_ratelimited(bcdev->dev, "Charge inhibit check failed: %d\n", rc);
	return validated;
}

void xm_bypass_stop(struct battery_chg_dev *bcdev)
{
	int rc;

	scoped_guard(mutex, &bcdev->bypass_lock) {
		bcdev->bypass_stopped = true;
		rc = xm_bypass_release(bcdev);
	}
	cancel_delayed_work_sync(&bcdev->bypass_work);
	if (rc)
		dev_warn(bcdev->dev, "Failed to release charge inhibit: %d\n", rc);
}

int xm_bypass_get(struct battery_chg_dev *bcdev)
{
	guard(mutex)(&bcdev->bypass_lock);
	if (bcdev->bypass_stopped)
		return -ESHUTDOWN;
	if (bcdev->bypass_state == XM_BYPASS_RELEASING)
		return -EAGAIN;
	if (bcdev->bypass_state == XM_BYPASS_OFF)
		return 0;
	if (atomic_read(&bcdev->state) != PMIC_GLINK_STATE_UP ||
	    bcdev->bypass_generation != atomic_read(&bcdev->link_generation))
		return -ENOTCONN;
	return 1;
}

/* The Lineage health HAL expects 1 for normal charging and 0 for inhibit. */
static ssize_t battery_charging_enabled_show(struct device *dev,
					     struct device_attribute *attr, char *buf)
{
	struct battery_chg_dev *bcdev = power_supply_get_drvdata(dev_get_drvdata(dev));
	int rc = xm_bypass_get(bcdev);

	return rc < 0 ? rc : sysfs_emit(buf, "%d\n", !rc);
}

static ssize_t battery_charging_enabled_store(struct device *dev,
					      struct device_attribute *attr,
					      const char *buf, size_t count)
{
	struct battery_chg_dev *bcdev = power_supply_get_drvdata(dev_get_drvdata(dev));
	bool enabled;
	int rc;

	if (kstrtobool(buf, &enabled))
		return -EINVAL;
	rc = xm_bypass_set(bcdev, !enabled);
	return rc < 0 ? rc : count;
}
static DEVICE_ATTR_RW(battery_charging_enabled);

static struct attribute *xm_battery_attrs[] = {
	&dev_attr_battery_charging_enabled.attr,
	NULL,
};

static const struct attribute_group xm_battery_group = {
	.attrs = xm_battery_attrs,
};

const struct attribute_group *xm_battery_groups[] = {
	&xm_battery_group,
	NULL,
};
