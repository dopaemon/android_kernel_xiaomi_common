
#include "inc/xm_battmngr_init.h"

struct xm_battmngr *g_battmngr;
EXPORT_SYMBOL(g_battmngr);

static int battmngr_notifier_call(struct notifier_block *nb,
				  unsigned long event, void *data)
{
	struct battmngr_notify *noti_data = data;

	pr_err("%s: event %lu\n", __func__, event);

	switch (event) {
	case BATTMNGR_EVENT_FG:
		battery_process_event_fg(noti_data);
		break;
	case BATTMNGR_EVENT_CP:
		charger_process_event_cp(noti_data);
		break;
	case BATTMNGR_EVENT_MAINCHG:
		charger_process_event_mainchg(noti_data);
		break;
	case BATTMNGR_EVENT_PD:
		charger_process_event_pd(noti_data);
		break;
	default:
		break;
	}

	xm_inhibit_event(container_of(nb, struct xm_battmngr, battmngr_nb));
	return NOTIFY_OK;
}

/* Registered before the child resources, so these outlive their callbacks. */
static void xm_manager_clear(void *data)
{
	struct xm_battmngr *manager = data;

	if (g_battmngr_noti == &manager->battmngr_noti) {
		g_battmngr = NULL;
		g_battmngr_noti = NULL;
		g_battmngr_iio = NULL;
		g_xm_battery = NULL;
		g_xm_charger = NULL;
	}
}

static int xm_battmngr_probe(struct platform_device *pdev)
{
	struct xm_battmngr *battmngr;
	int rc;

	pr_err("%s: Start\n", __func__);

	battmngr = devm_kzalloc(&pdev->dev, sizeof(*battmngr), GFP_KERNEL);
	if (!battmngr)
		return -ENOMEM;

	battmngr->dev = &pdev->dev;
	battmngr->battmngr_iio.dev = &pdev->dev;
	battmngr->battery.dev = &pdev->dev;
	battmngr->charger.dev = &pdev->dev;
	platform_set_drvdata(pdev, battmngr);
	g_battmngr_iio = &battmngr->battmngr_iio;
	g_xm_battery = &battmngr->battery;
	g_xm_charger = &battmngr->charger;
	g_battmngr_noti = &battmngr->battmngr_noti;
	mutex_init(&g_battmngr_noti->notify_lock);
	rc = devm_add_action_or_reset(&pdev->dev, xm_manager_clear, battmngr);
	if (rc)
		return rc;

	rc = xm_battmngr_iio_init(&battmngr->battmngr_iio);
	if (rc < 0) {
		pr_err("xm_battmngr_iio_init failed rc=%d\n", rc);
		return rc;
	}

	rc = xm_battery_init(&battmngr->battery);
	if (rc < 0) {
		pr_err("xm_battery_init failed rc=%d\n", rc);
		return rc;
	}

	/* Both supplies belong to this manager and share its lifetime. */
	battmngr->charger.batt_psy = battmngr->battery.batt_psy;
	rc = xm_charger_init(&battmngr->charger);
	if (rc < 0) {
		pr_err("xm_charger_init failed rc=%d\n", rc);
		return rc;
	}

	battmngr->battery.usb_psy = battmngr->charger.usb_psy;
	rc = battmngr_class_init(battmngr);
	if (rc < 0) {
		xm_charger_deinit();
		pr_err("battmngr_class_init failed rc=%d\n", rc);
		return rc;
	}

	rc = xm_inhibit_init(battmngr);
	if (rc) {
		battmngr_class_exit(battmngr);
		xm_charger_deinit();
		return rc;
	}

	battmngr->battmngr_nb.notifier_call = battmngr_notifier_call;
	rc = battmngr_notifier_register(&battmngr->battmngr_nb);
	if (rc < 0) {
		xm_inhibit_exit(battmngr);
		battmngr_class_exit(battmngr);
		xm_charger_deinit();
		return rc;
	}

	g_battmngr = battmngr;
	pr_err("%s: End\n", __func__);

	return 0;
}

static int xm_battmngr_remove(struct platform_device *pdev)
{
	struct xm_battmngr *battmngr = platform_get_drvdata(pdev);

	g_battmngr = NULL;
	battmngr_notifier_unregister(&battmngr->battmngr_nb);
	xm_inhibit_exit(battmngr);
	battmngr_class_exit(battmngr);
	xm_charger_deinit();

	return 0;
}

static void xm_battmngr_shutdown(struct platform_device *pdev)
{
	xm_inhibit_stop(platform_get_drvdata(pdev));
}

static const struct of_device_id match_table[] = {
	{ .compatible = "xiaomi,battmngr" },
	{},
};

static struct platform_driver xm_battmngr_driver = {
	.driver = {
		.owner = THIS_MODULE,
		.name = "xm_battmngr",
		.of_match_table = match_table,
	},
	.probe = xm_battmngr_probe,
	.remove = xm_battmngr_remove,
	.shutdown = xm_battmngr_shutdown,
};

static int __init xm_battmngr_init(void)
{
	return platform_driver_register(&xm_battmngr_driver);
}
postcore_initcall(xm_battmngr_init);

static void __exit xm_battmngr_exit(void)
{
	platform_driver_unregister(&xm_battmngr_driver);
}
module_exit(xm_battmngr_exit);

MODULE_DESCRIPTION("Xiaomi Battery Management");
MODULE_AUTHOR("getian@xiaomi.com");
MODULE_LICENSE("GPL v2");
