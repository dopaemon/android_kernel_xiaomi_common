
#include <linux/battmngr/xm_charger_core.h>

static int xm_charger_fcc_vote_callback(struct votable *votable, void *data,
					int value, const char *client)
{
	int ret = 0;

	charger_err("%s: vote FCC = %d, sw_disable = %d\n", __func__, value,
		    g_battmngr_noti->mainchg_msg.sw_disable);

	if (g_battmngr_noti->mainchg_msg.sw_disable)
		value = MAIN_MIN_FCC;

	ret = xm_battmngr_write_iio_prop(g_battmngr_iio, MAIN_CHG,
					 MAIN_CHARGER_CURRENT, value / 1000);
	if (ret) {
		charger_err("%s: failed to set FCC\n", __func__);
		return ret;
	}

	return ret;
}

static int xm_charger_fv_vote_callback(struct votable *votable, void *data,
				       int value, const char *client)
{
	int ret = 0;

	charger_err("%s: vote FV = %d\n", __func__, value);
	ret = xm_battmngr_write_iio_prop(g_battmngr_iio, MAIN_CHG,
					 MAIN_CHARGER_VOLTAGE_TERM,
					 value / 1000);
	if (ret) {
		charger_err("%s: failed to set FV\n", __func__);
		return ret;
	}

	return ret;
}

static int xm_charger_icl_vote_callback(struct votable *votable, void *data,
					int value, const char *client)
{
	int ret = 0;

	charger_err("%s: vote ICL = %d\n", __func__, value);
	ret = xm_battmngr_write_iio_prop(g_battmngr_iio, MAIN_CHG,
					 MAIN_CHARGER_INPUT_CURRENT_SETTLED,
					 value / 1000);
	if (ret) {
		charger_err("%s: failed to set ICL\n", __func__);
		return ret;
	}

	return ret;
}

static int xm_charger_awake_vote_callback(struct votable *votable, void *data,
					  int awake, const char *client)
{
	struct xm_charger *charger = data;

	if (awake)
		pm_stay_awake(charger->dev);
	else
		pm_relax(charger->dev);

	return 0;
}

static int xm_charger_input_suspend_vote_callback(struct votable *votable,
						  void *data, int value,
						  const char *client)
{
	int ret = 0;

	charger_err("%s: vote INPUT_SUSPEND = %d\n", __func__, value);
	ret = xm_battmngr_write_iio_prop(g_battmngr_iio, MAIN_CHG,
					 MAIN_CHARGER_ENABLED, !value);
	if (ret) {
		charger_err("%s: failed to set INPUT_SUSPEND\n", __func__);
		return ret;
	}

	return ret;
}

static int xm_charger_smart_batt_vote_callback(struct votable *votable,
					       void *data, int value,
					       const char *client)
{
	int ret = 0;

	charger_err("%s: vote SMART_BATT = %d\n", __func__, value);

	return ret;
}

static void xm_charger_release_votes(void *data)
{
	struct xm_charger *charger = data;

	destroy_votable(charger->smart_batt_votable);
	destroy_votable(charger->input_suspend_votable);
	destroy_votable(charger->awake_votable);
	destroy_votable(charger->usb_icl_votable);
	destroy_votable(charger->fv_votable);
	destroy_votable(charger->fcc_votable);
}

int xm_charger_create_votable(struct xm_charger *charger)
{
	struct votable *v;
	int rc;

	rc = devm_add_action_or_reset(charger->dev, xm_charger_release_votes, charger);
	if (rc)
		return rc;

	v = create_votable("FCC", VOTE_MIN, xm_charger_fcc_vote_callback, charger);
	if (IS_ERR(v))
		return PTR_ERR(v);
	charger->fcc_votable = v;

	v = create_votable("FV", VOTE_MIN, xm_charger_fv_vote_callback, charger);
	if (IS_ERR(v))
		return PTR_ERR(v);
	charger->fv_votable = v;

	v = create_votable("ICL", VOTE_MIN, xm_charger_icl_vote_callback, charger);
	if (IS_ERR(v))
		return PTR_ERR(v);
	charger->usb_icl_votable = v;

	v = create_votable("AWAKE", VOTE_SET_ANY, xm_charger_awake_vote_callback, charger);
	if (IS_ERR(v))
		return PTR_ERR(v);
	charger->awake_votable = v;

	v = create_votable("INPUT_SUSPEND", VOTE_SET_ANY,
			   xm_charger_input_suspend_vote_callback, charger);
	if (IS_ERR(v))
		return PTR_ERR(v);
	charger->input_suspend_votable = v;

	v = create_votable("SMART_BATT", VOTE_MIN, xm_charger_smart_batt_vote_callback, charger);
	if (IS_ERR(v))
		return PTR_ERR(v);
	charger->smart_batt_votable = v;
	return 0;
}
