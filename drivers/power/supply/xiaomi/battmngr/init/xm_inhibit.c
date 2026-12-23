// SPDX-License-Identifier: GPL-2.0-only
/* Wired charging policy for the discrete Ziyi charger and dual LN8000. */
#include "inc/xm_battmngr_init.h"

enum xm_channel {
	XM_USB,
	XM_HIZ,
	XM_OTG,
	XM_PACK,
	XM_MASTER,
	XM_SLAVE,
	XM_MAIN,
	XM_COUNT,
};

static const char *const channel_names[XM_COUNT] = {
	[XM_USB] = "syv_charge_online",
	[XM_HIZ] = "syv_chager_hz",
	[XM_OTG] = "syv_otg_enable",
	[XM_PACK] = "bqfg_charge_ok",
	[XM_MASTER] = "ln_standby",
	[XM_SLAVE] = "ln_standby_slave",
	[XM_MAIN] = "syv_inhibit",
};

struct xm_inhibit {
	struct xm_battmngr *manager;
	struct mutex lock;
	struct iio_channel *channels[XM_COUNT];
	struct delayed_work check;
	unsigned long held;
	bool active;
	bool stopping;
};

static int xm_channel_check(struct xm_inhibit *ctl, enum xm_channel channel, int expected)
{
	int value, rc;

	rc = iio_read_channel_processed(ctl->channels[channel], &value);
	if (rc < 0)
		return rc;
	return value == expected ? 0 : -EBUSY;
}

static int xm_eligible(struct xm_inhibit *ctl)
{
	struct xm_charger *charger = &ctl->manager->charger;
	int rc;

	if (READ_ONCE(charger->input_suspend) || READ_ONCE(charger->otg_enable) ||
	    READ_ONCE(charger->pd_active) == QTI_POWER_SUPPLY_PD_PPS_ACTIVE ||
	    READ_ONCE(ctl->manager->battmngr_noti.mainchg_msg.sw_disable) ||
	    READ_ONCE(charger->chg_feature->vbus_disable))
		return -EBUSY;

	rc = xm_channel_check(ctl, XM_USB, 1);
	if (!rc)
		rc = xm_channel_check(ctl, XM_HIZ, 0);
	if (!rc)
		rc = xm_channel_check(ctl, XM_OTG, 0);
	if (!rc)
		rc = xm_channel_check(ctl, XM_PACK, 1);
	if (!rc)
		rc = xm_channel_check(ctl, XM_MASTER, 1);
	if (!rc)
		rc = xm_channel_check(ctl, XM_SLAVE, 1);
	return rc;
}

/* Keep the pumps blocked until the normal charger policy is restored. */
static int xm_release(struct xm_inhibit *ctl)
{
	int i, rc;

	ctl->active = false;
	for (i = XM_MAIN; i >= XM_MASTER; i--) {
		if (!(ctl->held & BIT(i)))
			continue;
		rc = iio_write_channel_raw(ctl->channels[i], 0);
		if (rc)
			return rc;
		ctl->held &= ~BIT(i);
	}
	return 0;
}

static int xm_acquire(struct xm_inhibit *ctl)
{
	struct iio_channel *chan;
	int rc, i;

	/*
	 * Some providers depend on the manager having probed. Resolve the
	 * channels on first use and retry deferred providers on later calls.
	 */
	for (i = 0; i < XM_COUNT; i++) {
		if (ctl->channels[i])
			continue;
		chan = devm_iio_channel_get(ctl->manager->dev, channel_names[i]);
		if (IS_ERR(chan))
			return PTR_ERR(chan);
		ctl->channels[i] = chan;
	}

	rc = xm_eligible(ctl);
	if (rc)
		return rc;
	for (i = XM_MASTER; i <= XM_MAIN; i++) {
		/* Even an unacknowledged write may need to be undone. */
		ctl->held |= BIT(i);
		rc = iio_write_channel_raw(ctl->channels[i], 1);
		if (rc)
			return rc;
	}
	return 0;
}

enum xm_request { XM_STOP_CHARGING, XM_RESUME_CHARGING, XM_VERIFY };

static int xm_update(struct xm_inhibit *ctl, enum xm_request action)
{
	struct power_supply *batt = ctl->manager->battery.batt_psy;
	bool was_active, was_held, changed;
	int rc = 0, restore;

	scoped_guard(mutex, &ctl->lock) {
		if (ctl->stopping)
			return -ESHUTDOWN;
		was_active = ctl->active;
		was_held = !!ctl->held;
		if (action == XM_STOP_CHARGING && !was_active) {
			if (ctl->held)
				return -EAGAIN;
			rc = xm_acquire(ctl);
			if (rc && !ctl->held)
				return rc;
		}
		if (!ctl->held)
			return 0;
		if (!rc && action != XM_RESUME_CHARGING &&
		    (was_active || action == XM_STOP_CHARGING)) {
			rc = xm_eligible(ctl);
			if (!rc)
				rc = xm_channel_check(ctl, XM_MAIN, 1);
			ctl->active = !rc;
		} else {
			ctl->active = false;
		}

		if (!ctl->active) {
			restore = xm_release(ctl);
			if (restore)
				rc = restore;
		}
		if (ctl->held)
			mod_delayed_work(system_wq, &ctl->check, 5 * HZ);
		else
			cancel_delayed_work(&ctl->check);
		WRITE_ONCE(ctl->manager->battery.charge_inhibited, ctl->active);
		changed = was_active != ctl->active || was_held != !!ctl->held;
	}
	if (changed) {
		sysfs_notify(&batt->dev.kobj, NULL, "battery_charging_enabled");
		power_supply_changed(batt);
	}
	return rc;
}

static void xm_check_work(struct work_struct *work)
{
	struct xm_inhibit *ctl = container_of(to_delayed_work(work), struct xm_inhibit, check);
	int rc = xm_update(ctl, XM_VERIFY);

	if (rc && rc != -ESHUTDOWN && rc != -EBUSY)
		dev_warn_ratelimited(ctl->manager->dev, "Charge inhibit check failed: %d\n", rc);
}

void xm_inhibit_event(struct xm_battmngr *manager)
{
	struct xm_inhibit *ctl = manager->inhibit;

	if (!ctl)
		return;
	guard(mutex)(&ctl->lock);
	if (ctl->held && !ctl->stopping)
		mod_delayed_work(system_wq, &ctl->check, 0);
}

static int xm_get_enabled(struct xm_inhibit *ctl)
{
	guard(mutex)(&ctl->lock);
	if (ctl->stopping)
		return -ESHUTDOWN;
	if (ctl->held && !ctl->active)
		return -EAGAIN;
	return !ctl->active;
}

static ssize_t xm_store(struct xm_inhibit *ctl, const char *buf, size_t count, bool inverse)
{
	bool enable;
	int rc;

	if (kstrtobool(buf, &enable))
		return -EINVAL;
	if (inverse)
		enable = !enable;
	rc = xm_update(ctl, enable ? XM_RESUME_CHARGING : XM_STOP_CHARGING);
	return rc < 0 ? rc : count;
}

static struct xm_inhibit *battery_ctl(struct device *dev)
{
	struct xm_battery *battery = power_supply_get_drvdata(dev_get_drvdata(dev));

	return container_of(battery, struct xm_battmngr, battery)->inhibit;
}

static ssize_t battery_charging_enabled_show(struct device *dev,
					     struct device_attribute *attr, char *buf)
{
	int enabled = xm_get_enabled(battery_ctl(dev));

	return enabled < 0 ? enabled : sysfs_emit(buf, "%d\n", enabled);
}

static ssize_t battery_charging_enabled_store(struct device *dev, struct device_attribute *attr,
					      const char *buf, size_t count)
{
	return xm_store(battery_ctl(dev), buf, count, false);
}
static DEVICE_ATTR_RW(battery_charging_enabled);

static struct xm_inhibit *class_ctl(const struct class *class)
{
	return container_of_const(class, struct xm_battmngr, battmngr_class)->inhibit;
}

static ssize_t charging_enabled_show(const struct class *class, const struct class_attribute *attr,
				     char *buf)
{
	int enabled = xm_get_enabled(class_ctl(class));

	return enabled < 0 ? enabled : sysfs_emit(buf, "%d\n", enabled);
}

static ssize_t charging_enabled_store(const struct class *class, const struct class_attribute *attr,
				      const char *buf, size_t count)
{
	return xm_store(class_ctl(class), buf, count, false);
}
static CLASS_ATTR_RW(charging_enabled);

static ssize_t bypass_charge_show(const struct class *class, const struct class_attribute *attr,
				  char *buf)
{
	int enabled = xm_get_enabled(class_ctl(class));

	return enabled < 0 ? enabled : sysfs_emit(buf, "%d\n", !enabled);
}

static ssize_t bypass_charge_store(const struct class *class, const struct class_attribute *attr,
				   const char *buf, size_t count)
{
	return xm_store(class_ctl(class), buf, count, true);
}
static CLASS_ATTR_RW(bypass_charge);

void xm_inhibit_stop(struct xm_battmngr *manager)
{
	struct xm_inhibit *ctl = manager->inhibit;
	int rc;

	if (!ctl)
		return;
	scoped_guard(mutex, &ctl->lock) {
		ctl->stopping = true;
		rc = xm_release(ctl);
		WRITE_ONCE(manager->battery.charge_inhibited, false);
	}
	cancel_delayed_work_sync(&ctl->check);
	if (rc)
		dev_warn(manager->dev, "Failed to release charge inhibit: %d\n", rc);
}

void xm_inhibit_exit(struct xm_battmngr *manager)
{
	if (!manager->inhibit)
		return;
	device_remove_file(&manager->battery.batt_psy->dev, &dev_attr_battery_charging_enabled);
	class_remove_file(&manager->battmngr_class, &class_attr_charging_enabled);
	class_remove_file(&manager->battmngr_class, &class_attr_bypass_charge);
	xm_inhibit_stop(manager);
}

int xm_inhibit_init(struct xm_battmngr *manager)
{
	struct xm_inhibit *ctl;
	int rc;

	if (!device_property_read_bool(manager->dev, "xiaomi,usb-charge-inhibit"))
		return 0;
	ctl = devm_kzalloc(manager->dev, sizeof(*ctl), GFP_KERNEL);
	if (!ctl)
		return -ENOMEM;
	mutex_init(&ctl->lock);
	INIT_DELAYED_WORK(&ctl->check, xm_check_work);
	ctl->manager = manager;
	manager->inhibit = ctl;
	rc = class_create_file(&manager->battmngr_class, &class_attr_bypass_charge);
	if (rc)
		return rc;
	rc = class_create_file(&manager->battmngr_class, &class_attr_charging_enabled);
	if (rc)
		goto remove_bypass;
	rc = device_create_file(&manager->battery.batt_psy->dev, &dev_attr_battery_charging_enabled);
	if (!rc)
		return 0;
	class_remove_file(&manager->battmngr_class, &class_attr_charging_enabled);
remove_bypass:
	class_remove_file(&manager->battmngr_class, &class_attr_bypass_charge);
	xm_inhibit_stop(manager);
	return rc;
}
