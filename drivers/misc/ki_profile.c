// SPDX-License-Identifier: GPL-2.0
/*
 * Ki-Kernel CPU Profile Driver for POCO X3 Pro (vayu / bhima - SM8150)
 * Exposes /sys/kernel/ki_profile/mode & /proc/ki_profile:
 *   0: Battery Saver
 *   1: Balanced (Default)
 *   2: Performance / Turbo Gaming
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/string.h>
#include <linux/sched.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/mm.h>
#include <linux/workqueue.h>
#include <linux/thermal.h>
#include <linux/power_supply.h>
#include <linux/notifier.h>
#include <linux/msm_drm_notify.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/ki_profile.h>

/* Profile chosen by the user (sysfs "mode") */
int current_profile_mode = KI_PROFILE_BALANCED;
EXPORT_SYMBOL_GPL(current_profile_mode);
static DEFINE_MUTEX(ki_profile_mutex);
static DEFINE_SPINLOCK(ki_guard_lock);

/* Profile actually applied right now (differs while screen is off) */
static int ki_active_mode = -1;

int ki_get_active_profile(void)
{
	int mode = READ_ONCE(ki_active_mode);
	if (mode < 0)
		return READ_ONCE(current_profile_mode);
	return mode;
}
EXPORT_SYMBOL_GPL(ki_get_active_profile);

/*
 * Screen-off Auto Battery:
 * Screen off  -> immediately tear down GPU perf, thermal bypass, and Wi-Fi LL;
 *                after KI_SCREEN_OFF_DELAY_MS switch to Battery profile.
 * Screen on   -> restore the user's profile immediately (via early DRM blank).
 * The delay avoids flapping from proximity-sensor blanking during calls.
 */
#define KI_SCREEN_OFF_DELAY_MS	5000
static bool ki_screen_off_battery = true;
static int ki_user_thermal_throttle = -1; /* -1 = follow profile, 0 = disabled, 1 = enabled */
static int ki_user_wifi_low_latency = -1; /* -1 = auto (Performance + screen on), 0 = off, 1 = always on while screen on */
static bool ki_wifi_low_latency_active;
static DEFINE_MUTEX(ki_wifi_cb_mutex);
static void (*ki_wifi_ll_cb)(bool enable);
static bool ki_screen_on = true;
static bool ki_battery_armed;
static struct delayed_work ki_screen_work;
static struct work_struct ki_screen_off_work;

static const char * const profile_names[] = {
	[KI_PROFILE_BATTERY] = "battery",
	[KI_PROFILE_BALANCED] = "balanced",
	[KI_PROFILE_PERFORMANCE] = "performance",
};

extern int watermark_scale_factor;
extern int sysctl_compact_unevictable_allowed;
extern int sysctl_vfs_cache_pressure;

/*
 * Thermal Auto-Guard (when thermal_throttle is disabled):
 * Thermal bypass stays active for max FPS, but throttling is re-armed when
 * CPU/GPU die >= 85C, body (quiet_therm) >= 46C, or battery >= 45C.
 * Released again once die <= 75C, body <= 42C, and battery <= 41C.
 * Polls every 2s while screen is on and thermal bypass is active.
 */
#define KI_GUARD_POLL_MS	2000
#define KI_GUARD_DIE_HOT	85000 /* 85.0°C */
#define KI_GUARD_DIE_COOL	75000 /* 75.0°C */
#define KI_GUARD_SKIN_HOT	46000 /* 46.0°C */
#define KI_GUARD_SKIN_COOL	42000 /* 42.0°C */
#define KI_GUARD_BATT_HOT	45000 /* 45.0°C */
#define KI_GUARD_BATT_COOL	41000 /* 41.0°C */

static const char * const ki_guard_die_zones[] = {
	"cpu-1-0-usr", "cpu-1-1-usr", "cpu-1-2-usr", "cpu-1-3-usr",
	"cpu-1-4-usr", "cpu-1-5-usr", "cpu-1-6-usr", "cpu-1-7-usr",
	"gpuss-0-usr", "gpuss-1-usr",
};

static struct thermal_zone_device *ki_guard_die_tz[ARRAY_SIZE(ki_guard_die_zones)];
static struct thermal_zone_device *ki_guard_skin_tz;
static bool ki_guard_resolved;
static bool ki_guard_tripped;
static bool ki_guard_parked;
static struct delayed_work ki_guard_work;

bool ki_thermal_throttle_enabled = true;
EXPORT_SYMBOL_GPL(ki_thermal_throttle_enabled);

static void ki_guard_resolve_zones(void)
{
	struct thermal_zone_device *tz;
	int i, valid_count = 0;
	const int total_zones = ARRAY_SIZE(ki_guard_die_zones) + 1;

	for (i = 0; i < ARRAY_SIZE(ki_guard_die_zones); i++) {
		if (!ki_guard_die_tz[i]) {
			tz = thermal_zone_get_zone_by_name(ki_guard_die_zones[i]);
			ki_guard_die_tz[i] = IS_ERR(tz) ? NULL : tz;
		}
		if (ki_guard_die_tz[i])
			valid_count++;
	}

	if (!ki_guard_skin_tz) {
		tz = thermal_zone_get_zone_by_name("quiet_therm");
		ki_guard_skin_tz = IS_ERR(tz) ? NULL : tz;
	}
	if (ki_guard_skin_tz)
		valid_count++;

	/* Only mark resolved if all expected thermal zones are found */
	if (valid_count == total_zones)
		ki_guard_resolved = true;
}

static int ki_guard_read(struct thermal_zone_device *tz)
{
	int temp;

	if (!tz || thermal_zone_get_temp(tz, &temp))
		return INT_MIN;
	return temp;
}

static int ki_guard_read_batt(void)
{
	struct power_supply *psy = power_supply_get_by_name("battery");
	union power_supply_propval val;
	int ret;

	if (!psy)
		return INT_MIN;
	ret = power_supply_get_property(psy, POWER_SUPPLY_PROP_TEMP, &val);
	power_supply_put(psy);
	if (ret)
		return INT_MIN;
	return val.intval * 100; /* convert tenths of °C to millidegrees C */
}

static void ki_guard_work_fn(struct work_struct *work)
{
	int max_die = INT_MIN;
	int skin = INT_MIN;
	int batt = INT_MIN;
	int i, t;
	bool trip = false;
	bool clear = false;
	unsigned long flags;

	if (!READ_ONCE(ki_screen_on)) {
		spin_lock_irqsave(&ki_guard_lock, flags);
		ki_guard_tripped = false;
		ki_guard_parked = true;
		WRITE_ONCE(ki_thermal_throttle_enabled, true);
		spin_unlock_irqrestore(&ki_guard_lock, flags);
		return;
	}

	if (!ki_guard_resolved)
		ki_guard_resolve_zones();

	for (i = 0; i < ARRAY_SIZE(ki_guard_die_zones); i++) {
		t = ki_guard_read(ki_guard_die_tz[i]);
		if (t > max_die)
			max_die = t;
	}
	skin = ki_guard_read(ki_guard_skin_tz);
	batt = ki_guard_read_batt();

	if (max_die >= KI_GUARD_DIE_HOT || skin >= KI_GUARD_SKIN_HOT || batt >= KI_GUARD_BATT_HOT)
		trip = true;
	else if (max_die <= KI_GUARD_DIE_COOL && skin <= KI_GUARD_SKIN_COOL && batt <= KI_GUARD_BATT_COOL)
		clear = true;

	spin_lock_irqsave(&ki_guard_lock, flags);

	if (!READ_ONCE(ki_screen_on)) {
		ki_guard_tripped = false;
		ki_guard_parked = true;
		WRITE_ONCE(ki_thermal_throttle_enabled, true);
		spin_unlock_irqrestore(&ki_guard_lock, flags);
		return;
	}

	if (trip && !ki_guard_tripped) {
		ki_guard_tripped = true;
		WRITE_ONCE(ki_thermal_throttle_enabled, true);
		pr_info("ki_profile: guard tripped (die=%d skin=%d batt=%d), throttle re-armed\n",
			max_die, skin, batt);
	} else if (clear && ki_guard_tripped) {
		ki_guard_tripped = false;
		WRITE_ONCE(ki_thermal_throttle_enabled, false);
		pr_info("ki_profile: guard cooled (die=%d skin=%d batt=%d), gaming unlocked\n",
			max_die, skin, batt);
	}
	spin_unlock_irqrestore(&ki_guard_lock, flags);

	queue_delayed_work(system_power_efficient_wq, &ki_guard_work,
			   msecs_to_jiffies(KI_GUARD_POLL_MS));
}

/* Representative CPU of each cluster: Silver (0), Gold (4), Prime (7) */
#define KI_NR_CLUSTERS	3
static const unsigned int ki_cluster_cpu[KI_NR_CLUSTERS] = { 0, 4, 7 };
static unsigned int ki_user_max_freq[KI_NR_CLUSTERS]; /* 0 = profile default */

struct ki_cluster_tune {
	unsigned int up_us;		/* sugov up rate limit */
	unsigned int down_us;		/* sugov down rate limit */
	unsigned int hispeed_freq;	/* kHz, 0 = disabled */
	unsigned int hispeed_load;	/* % */
	unsigned int rtg_boost_freq;	/* kHz, 0 = disabled */
	unsigned int floor_freq;	/* kHz, 0 = disabled */
	unsigned int iowait_boost_max;	/* % (0 = disabled, 100 = full) */
	unsigned int max_freq;		/* kHz, 0 = hardware maximum */
};

struct ki_profile_tune {
	struct ki_cluster_tune cl[KI_NR_CLUSTERS];
	bool pl;			/* WALT PL hints */
	bool gpu_perf;			/* kgsl performance mode */
	bool thermal_throttle;
	int sched_boost;
	unsigned int up_migrate, down_migrate;
	unsigned int grp_up_migrate, grp_down_migrate;
	unsigned int window_stats_policy; /* 1 = MAX, 2 = MAX_RECENT_AVG */
	int wmark_scale;
	int vfs_cache_pressure;
};

static const struct ki_profile_tune ki_tunes[KI_PROFILE_MAX] = {
	/*
	 * Battery Saver (Ultra Power Saving):
	 * Fokus hemat baterai maksimal (zero phantom drain).
	 * Tasks dikemas di Silver cluster (up_migrate = 95/85).
	 * Ramp-up santai (up_us: 3ms Silver, 6ms Gold, 12ms Prime),
	 * Drop kilat ke 300MHz idle (down_us: 1000us = 1ms) untuk memangkas konsumsi voltase.
	 * Zero I/O wait boost (0%) untuk mencegah storage burst membangunkan CPU ke jam tinggi.
	 */
	[KI_PROFILE_BATTERY] = {
		.cl = {
			{ .up_us = 3000,  .down_us = 1000, .hispeed_freq = 979200,  .hispeed_load = 95, .iowait_boost_max = 0 },
			{ .up_us = 6000,  .down_us = 1000, .hispeed_freq = 1056000, .hispeed_load = 95, .iowait_boost_max = 0 },
			{ .up_us = 12000, .down_us = 1000, .hispeed_freq = 1171200, .hispeed_load = 98, .iowait_boost_max = 0 },
		},
		.thermal_throttle = true,
		.up_migrate = 95, .down_migrate = 85,
		.grp_up_migrate = 98, .grp_down_migrate = 90,
		.window_stats_policy = 2,
		.wmark_scale = 10, .vfs_cache_pressure = 70,
	},
	/*
	 * Balanced:
	 * Nyaman, super smooth, dan adem untuk harian & gaming santai (sosmed, chat, UI responsif).
	 * Schedutil ramp-up 500us di Silver/Gold (responsif instan bebas micro-stutter) dan
	 * 1500us di Prime agar Prime core 2.96GHz tidak gampang terpicu beban ringan/spike kecil.
	 * Down-rate hold time 10ms (10000us) meng-cover frame interval 120Hz (8.33ms) secara
	 * presisi sehingga tidak pernah stutter/drop clock di tengah render.
	 * Hispeed seimbang: Silver 1.21GHz, Gold 1.65GHz, Prime 1.80GHz pada load 75-85%.
	 * Migrasi seimbang (up_migrate = 80, down_migrate = 70).
	 * iowait_boost_max diredam (25% Silver, 15% Gold, 0% Prime) agar scroll video adem.
	 * Wmark = 20, vfs_cache_pressure = 80.
	 */
	[KI_PROFILE_BALANCED] = {
		.cl = {
			{ .up_us = 500,  .down_us = 10000, .hispeed_freq = 1209600, .hispeed_load = 85, .iowait_boost_max = 25 },
			{ .up_us = 500,  .down_us = 10000, .hispeed_freq = 1651200, .hispeed_load = 75, .iowait_boost_max = 15 },
			{ .up_us = 1500, .down_us = 10000, .hispeed_freq = 1804800, .hispeed_load = 80, .iowait_boost_max = 0 },
		},
		.thermal_throttle = true,
		.up_migrate = 80, .down_migrate = 70,
		.grp_up_migrate = 95, .grp_down_migrate = 85,
		.window_stats_policy = 2,
		.wmark_scale = 20, .vfs_cache_pressure = 80,
	},
	/*
	 * Performance / Gaming Turbo (Optimized):
	 *  - Zero-lag ramp up (up_us: 0), frame-synchronized down hold (8-10ms)
	 *    prevents clock-bouncing while dropping idle fast on scene pauses.
	 *  - Responsive floors (Silver 691M, Gold 1.05G, Prime 1.07G) eliminate idle drain.
	 *  - Efficient gaming hispeeds (Gold 2.15G @ 60% load, Prime 2.65G @ 65% load),
	 *    scaling naturally to 2.42G / 2.96G on heavy sustained spikes.
	 *  - Clean cluster separation (up_migrate 65/50) isolates game threads from background noise.
	 *  - MAX_RECENT_AVG window stats + wmark 20 prevents zRAM stalls & micro-stutters.
	 *  - Thermal bypass active (thermal_throttle = false) to prevent FPS from capping at 30/31 FPS,
	 *    while Thermal Auto-Guard stays vigilant at 46°C skin / 45°C batt / 85°C die.
	 */
	[KI_PROFILE_PERFORMANCE] = {
		.cl = {
			{ .up_us = 0, .down_us = 8000,  .hispeed_freq = 1420800, .hispeed_load = 70, .rtg_boost_freq = 1420800, .floor_freq = 691200, .iowait_boost_max = 100 },
			{ .up_us = 0, .down_us = 10000, .hispeed_freq = 2150400, .hispeed_load = 60, .rtg_boost_freq = 2150400, .floor_freq = 1056000, .iowait_boost_max = 100 },
			{ .up_us = 0, .down_us = 10000, .hispeed_freq = 2649600, .hispeed_load = 65, .rtg_boost_freq = 2649600, .floor_freq = 1075200, .iowait_boost_max = 100 },
		},
		.pl = true,
		.gpu_perf = true,
		.thermal_throttle = false,
		.sched_boost = 0,
		.up_migrate = 65, .down_migrate = 50,
		.grp_up_migrate = 75, .grp_down_migrate = 60,
		.window_stats_policy = 2,
		.wmark_scale = 20, .vfs_cache_pressure = 80,
	},
};

bool ki_wifi_low_latency_enabled(void)
{
	return READ_ONCE(ki_wifi_low_latency_active) && READ_ONCE(ki_screen_on);
}
EXPORT_SYMBOL_GPL(ki_wifi_low_latency_enabled);

static bool ki_wifi_should_enable(int mode, bool screen_on)
{
	int user = READ_ONCE(ki_user_wifi_low_latency);

	if (!screen_on)
		return false;
	if (user >= 0)
		return user != 0;
	return mode == KI_PROFILE_PERFORMANCE;
}

static void ki_wifi_sync_state(int mode, bool screen_on)
{
	bool want = ki_wifi_should_enable(mode, screen_on);
	void (*cb)(bool enable);

	if (want == READ_ONCE(ki_wifi_low_latency_active))
		return;

	WRITE_ONCE(ki_wifi_low_latency_active, want);
	mutex_lock(&ki_wifi_cb_mutex);
	cb = ki_wifi_ll_cb;
	if (cb)
		cb(want);
	mutex_unlock(&ki_wifi_cb_mutex);
}

int ki_wifi_low_latency_register_cb(void (*cb)(bool enable))
{
	bool cur;

	if (!cb)
		return -EINVAL;

	mutex_lock(&ki_wifi_cb_mutex);
	ki_wifi_ll_cb = cb;
	cur = READ_ONCE(ki_wifi_low_latency_active);
	cb(cur);
	mutex_unlock(&ki_wifi_cb_mutex);
	return 0;
}
EXPORT_SYMBOL_GPL(ki_wifi_low_latency_register_cb);

void ki_wifi_low_latency_unregister_cb(void (*cb)(bool enable))
{
	mutex_lock(&ki_wifi_cb_mutex);
	if (ki_wifi_ll_cb == cb)
		ki_wifi_ll_cb = NULL;
	mutex_unlock(&ki_wifi_cb_mutex);
}
EXPORT_SYMBOL_GPL(ki_wifi_low_latency_unregister_cb);

static bool ki_gpu_perf_applied;	/* protected by ki_profile_mutex */

static unsigned int ki_target_max(int i, int mode)
{
	unsigned int cap;
	unsigned int user;
	bool transient;

	if (mode < 0 || mode >= KI_PROFILE_MAX)
		mode = KI_PROFILE_BALANCED;

	cap = ki_tunes[mode].cl[i].max_freq;
	user = READ_ONCE(ki_user_max_freq[i]);
	transient = (mode != READ_ONCE(current_profile_mode));

	if (user && (!transient || !cap || user < cap))
		return user;
	return cap;
}

static bool ki_in_boot_settle;		/* protected by ki_profile_mutex */

static int apply_ki_profile(int mode, bool force)
{
	const struct ki_profile_tune *t;
	unsigned long flags;
	bool screen_on;
	bool busy = false;
	bool enable_gpu_perf;
	bool enable_thermal_throttle;
	int err = 0;
	int i;

	if (!cpu_online(0) || !cpu_online(4) || !cpu_online(7)) {
		pr_debug("ki_profile: cluster policy leaders offline, profile switch deferred\n");
		return -EBUSY;
	}

	if (mode < 0 || mode >= KI_PROFILE_MAX)
		mode = KI_PROFILE_BALANCED;

	t = &ki_tunes[mode];

	/* Configure each CPU cluster */
	for (i = 0; i < KI_NR_CLUSTERS; i++) {
		unsigned int cpu = ki_cluster_cpu[i];
		const struct ki_cluster_tune *c = &t->cl[i];
		int rc = sugov_set_cluster_rate_limits(cpu, c->up_us, c->down_us);
		unsigned int target_max;

		if (rc == -EBUSY) {
			busy = true;
			continue;
		}
		if (rc) {
			pr_warn("ki_profile: cpu%u sugov not ready (%d), cpufreq limits skipped\n",
				cpu, rc);
			err |= BIT(i);
			continue;
		}
		if (sugov_set_cluster_rtg_boost(cpu, c->rtg_boost_freq) ||
		    sugov_set_cluster_hispeed(cpu, c->hispeed_freq, c->hispeed_load) ||
		    sugov_set_cluster_floor(cpu, c->floor_freq) ||
		    sugov_set_cluster_iowait_boost(cpu, c->iowait_boost_max) ||
		    sugov_set_cluster_pl(cpu, t->pl))
			busy = true;

		target_max = ki_target_max(i, mode);
		if (ki_cpufreq_set_limits(cpu, 0, target_max) == -EBUSY)
			busy = true;
	}

	screen_on = READ_ONCE(ki_screen_on);
	enable_gpu_perf = t->gpu_perf && screen_on;
	if (enable_gpu_perf != ki_gpu_perf_applied || force) {
		kgsl_set_performance_mode(enable_gpu_perf);
		ki_gpu_perf_applied = enable_gpu_perf;
	}
	sched_set_updown_migrate(t->up_migrate, t->down_migrate);
	sched_set_group_updown_migrate(t->grp_up_migrate, t->grp_down_migrate);
	sched_set_boost(t->sched_boost);

	sysctl_sched_window_stats_policy = t->window_stats_policy;

	if (READ_ONCE(ki_user_thermal_throttle) >= 0)
		enable_thermal_throttle = (READ_ONCE(ki_user_thermal_throttle) != 0) || !screen_on;
	else
		enable_thermal_throttle = t->thermal_throttle || !screen_on;

	/* Atomic thermal & active mode state switch under spinlock */
	spin_lock_irqsave(&ki_guard_lock, flags);
	WRITE_ONCE(ki_active_mode, mode);
	WRITE_ONCE(ki_thermal_throttle_enabled, enable_thermal_throttle);
	ki_guard_tripped = false;
	ki_guard_parked = false;
	spin_unlock_irqrestore(&ki_guard_lock, flags);

	/* Thermal auto-guard runs only while screen is on and thermal bypass is active */
	if (!enable_thermal_throttle)
		mod_delayed_work(system_highpri_wq, &ki_guard_work, 0);
	else
		cancel_delayed_work(&ki_guard_work);

	ki_wifi_sync_state(mode, screen_on);

	/*
	 * Update VM watermarks & idle floors only on explicit force switch (boot or user sysfs),
	 * never during rapid screen on/off to prevent zone lock contention & SoD.
	 */
	if (force) {
		int user_mode = READ_ONCE(current_profile_mode);
		const struct ki_profile_tune *ut;

		if (user_mode < 0 || user_mode >= KI_PROFILE_MAX)
			user_mode = KI_PROFILE_BALANCED;
		ut = &ki_tunes[user_mode];

		if (ki_cpufreq_reset_idle_floors(user_mode))
			busy = true;
		watermark_scale_factor = ut->wmark_scale;
		sysctl_compact_unevictable_allowed = 0;
		if (!ki_in_boot_settle || sysctl_vfs_cache_pressure == 100)
			sysctl_vfs_cache_pressure = ut->vfs_cache_pressure;
		setup_per_zone_wmarks();
	}

	pr_info("ki_profile: %s profile active\n", profile_names[mode]);
	return busy ? -EBUSY : err;
}

/* Profile that should be applied given user choice, screen state, and power supply */
static int ki_effective_mode(void)
{
	int user_mode = READ_ONCE(current_profile_mode);

	if (user_mode < 0 || user_mode >= KI_PROFILE_MAX)
		user_mode = KI_PROFILE_BALANCED;

	/*
	 * If connected to external power / charging, do NOT throttle to Battery Saver
	 * when screen is off. Android runs background maintenance (dexopt, fstrim) while
	 * charging and needs normal CPU capacity.
	 */
	if (power_supply_is_system_supplied() > 0)
		return user_mode;

	if (READ_ONCE(ki_screen_off_battery) && !READ_ONCE(ki_screen_on) && READ_ONCE(ki_battery_armed))
		return KI_PROFILE_BATTERY;

	return user_mode;
}

static bool ki_force_pending;		/* protected by ki_profile_mutex */
static bool ki_apply_incomplete;	/* protected by ki_profile_mutex */

/* Caller must hold ki_profile_mutex */
static int ki_apply_effective(bool force)
{
	int mode = ki_effective_mode();
	int ret;
	bool screen_on = READ_ONCE(ki_screen_on);
	bool want_thermal_throttle;
	int user_throt = READ_ONCE(ki_user_thermal_throttle);

	if (user_throt >= 0)
		want_thermal_throttle = (user_throt != 0) || !screen_on;
	else
		want_thermal_throttle = ki_tunes[mode].thermal_throttle || !screen_on;

	force |= ki_force_pending;
	if (!force && !ki_apply_incomplete && mode == READ_ONCE(ki_active_mode) &&
	    (ki_tunes[mode].gpu_perf && screen_on) == ki_gpu_perf_applied &&
	    ki_wifi_should_enable(mode, screen_on) == READ_ONCE(ki_wifi_low_latency_active) &&
	    want_thermal_throttle == READ_ONCE(ki_thermal_throttle_enabled) &&
	    !READ_ONCE(ki_guard_parked))
		return 0;

	ret = apply_ki_profile(mode, force);
	ki_force_pending = force && (ret == -EBUSY);
	ki_apply_incomplete = (ret != 0);
	return ret;
}

/* Caller must hold ki_profile_mutex. Runs without touching cpufreq policies. */
static void ki_teardown_screen_off_locked(void)
{
	unsigned long flags;

	if (READ_ONCE(ki_screen_on))
		return;

	if (ki_gpu_perf_applied) {
		kgsl_set_performance_mode(false);
		ki_gpu_perf_applied = false;
	}

	spin_lock_irqsave(&ki_guard_lock, flags);
	if (!READ_ONCE(ki_thermal_throttle_enabled) || ki_guard_tripped) {
		WRITE_ONCE(ki_thermal_throttle_enabled, true);
		ki_guard_tripped = false;
		ki_guard_parked = false;
	}
	spin_unlock_irqrestore(&ki_guard_lock, flags);
	cancel_delayed_work(&ki_guard_work);

	ki_wifi_sync_state(ki_effective_mode(), false);
}

static void ki_screen_off_work_fn(struct work_struct *work)
{
	mutex_lock(&ki_profile_mutex);
	ki_teardown_screen_off_locked();
	mutex_unlock(&ki_profile_mutex);
}

static unsigned int ki_screen_retry;

static void ki_screen_requeue(void)
{
	if (READ_ONCE(ki_screen_on)) {
		if (ki_screen_retry++ < 20)
			queue_delayed_work(system_highpri_wq, &ki_screen_work,
					   msecs_to_jiffies(50));
	} else {
		ki_screen_retry = 0;
	}
}

static void ki_screen_work_fn(struct work_struct *work)
{
	int ret;

	if (!cpu_online(0) || !cpu_online(4) || !cpu_online(7)) {
		if (!READ_ONCE(ki_screen_on)) {
			mutex_lock(&ki_profile_mutex);
			ki_teardown_screen_off_locked();
			mutex_unlock(&ki_profile_mutex);
		}
		ki_screen_requeue();
		return;
	}

	if (!READ_ONCE(ki_screen_on))
		WRITE_ONCE(ki_battery_armed, true);

	mutex_lock(&ki_profile_mutex);
	ret = ki_apply_effective(false);
	mutex_unlock(&ki_profile_mutex);

	if (ret == -EBUSY)
		ki_screen_requeue();
	else
		ki_screen_retry = 0;
}

static int ki_display_notifier_cb(struct notifier_block *nb,
				  unsigned long val, void *data)
{
	struct msm_drm_notifier *evdata = data;
	int blank;

	if (!evdata || !evdata->data || evdata->id != MSM_DRM_PRIMARY_DISPLAY)
		return NOTIFY_OK;

	blank = *(int *)evdata->data;

	/* Early blank: restore profile before panel completes powering on */
	if (val == MSM_DRM_EARLY_EVENT_BLANK && blank == MSM_DRM_BLANK_UNBLANK) {
		if (!READ_ONCE(ki_screen_on)) {
			WRITE_ONCE(ki_screen_on, true);
			WRITE_ONCE(ki_battery_armed, false);
			WRITE_ONCE(ki_screen_retry, 0);
			mod_delayed_work(system_highpri_wq, &ki_screen_work, 0);
		}
		return NOTIFY_OK;
	}

	if (val != MSM_DRM_EVENT_BLANK)
		return NOTIFY_OK;

	switch (blank) {
	case MSM_DRM_BLANK_UNBLANK:
		if (!READ_ONCE(ki_screen_on)) {
			WRITE_ONCE(ki_screen_on, true);
			WRITE_ONCE(ki_battery_armed, false);
			WRITE_ONCE(ki_screen_retry, 0);
			mod_delayed_work(system_highpri_wq, &ki_screen_work, 0);
		}
		break;
	case MSM_DRM_BLANK_LP1:
	case MSM_DRM_BLANK_LP2:
	case MSM_DRM_BLANK_STANDBY:
	case MSM_DRM_BLANK_SUSPEND:
	case MSM_DRM_BLANK_POWERDOWN:
		if (READ_ONCE(ki_screen_on)) {
			WRITE_ONCE(ki_battery_armed, false);
			WRITE_ONCE(ki_screen_on, false);
			queue_work(system_power_efficient_wq, &ki_screen_off_work);
			mod_delayed_work(system_power_efficient_wq, &ki_screen_work,
					 msecs_to_jiffies(KI_SCREEN_OFF_DELAY_MS));
		}
		break;
	default:
		if (!READ_ONCE(ki_screen_on)) {
			WRITE_ONCE(ki_screen_on, true);
			WRITE_ONCE(ki_battery_armed, false);
			WRITE_ONCE(ki_screen_retry, 0);
			mod_delayed_work(system_highpri_wq, &ki_screen_work, 0);
		}
		break;
	}

	return NOTIFY_OK;
}

static struct notifier_block ki_display_nb = {
	.notifier_call = ki_display_notifier_cb,
};

static struct delayed_work ki_psy_work;

static void ki_psy_work_fn(struct work_struct *work)
{
	if (READ_ONCE(ki_screen_on) || !READ_ONCE(ki_screen_off_battery))
		return;

	mutex_lock(&ki_profile_mutex);
	ki_apply_effective(false);
	mutex_unlock(&ki_profile_mutex);
}

static int ki_psy_notifier_cb(struct notifier_block *nb,
			      unsigned long event, void *data)
{
	struct power_supply *psy = data;

	if (READ_ONCE(ki_screen_on) || !READ_ONCE(ki_screen_off_battery))
		return NOTIFY_OK;

	if (event != PSY_EVENT_PROP_CHANGED || !psy || !psy->desc || !psy->desc->name)
		return NOTIFY_OK;

	/*
	 * Only handle USB charger plug/unplug while screen is off and screen_off_battery
	 * is enabled, ignoring periodic battery gauge ADC events.
	 */
	if (strcmp(psy->desc->name, "usb") == 0)
		queue_delayed_work(system_power_efficient_wq, &ki_psy_work, 0);

	return NOTIFY_OK;
}

static struct notifier_block ki_psy_nb = {
	.notifier_call = ki_psy_notifier_cb,
};

static ssize_t mode_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%d\n", READ_ONCE(current_profile_mode));
}

/* Caller must hold ki_profile_mutex */
static void ki_user_set_mode(int val)
{
	if (val == READ_ONCE(current_profile_mode))
		return;
	WRITE_ONCE(current_profile_mode, val);
	if (ki_apply_effective(true) == -EBUSY) {
		WRITE_ONCE(ki_screen_retry, 0);
		queue_delayed_work(system_highpri_wq, &ki_screen_work,
				   msecs_to_jiffies(100));
	}
}

static ssize_t mode_store(struct kobject *kobj, struct kobj_attribute *attr,
			  const char *buf, size_t count)
{
	int val;

	if (kstrtoint(buf, 10, &val))
		return -EINVAL;

	if (val < 0 || val >= KI_PROFILE_MAX)
		return -EINVAL;

	mutex_lock(&ki_profile_mutex);
	ki_user_set_mode(val);
	mutex_unlock(&ki_profile_mutex);

	return count;
}

static ssize_t current_profile_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	int mode = READ_ONCE(current_profile_mode);
	const char *name = "unknown";

	if (mode >= 0 && mode < KI_PROFILE_MAX)
		name = profile_names[mode];

	return scnprintf(buf, PAGE_SIZE, "%s\n", name);
}

static ssize_t available_modes_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "0: Battery Saver\n1: Balanced\n2: Performance/Gaming Turbo\n");
}

static ssize_t active_profile_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	int mode = READ_ONCE(ki_active_mode);

	if (mode < 0 || mode >= KI_PROFILE_MAX)
		return scnprintf(buf, PAGE_SIZE, "unknown\n");
	return scnprintf(buf, PAGE_SIZE, "%s\n", profile_names[mode]);
}

static ssize_t screen_off_battery_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%d\n", READ_ONCE(ki_screen_off_battery) ? 1 : 0);
}

static ssize_t screen_off_battery_store(struct kobject *kobj, struct kobj_attribute *attr,
					const char *buf, size_t count)
{
	bool val;

	if (kstrtobool(buf, &val))
		return -EINVAL;

	mutex_lock(&ki_profile_mutex);
	WRITE_ONCE(ki_screen_off_battery, val);
	ki_apply_effective(false);
	mutex_unlock(&ki_profile_mutex);

	return count;
}

static ssize_t screen_state_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%d\n", READ_ONCE(ki_screen_on) ? 1 : 0);
}

static ssize_t thermal_throttle_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%d\n", READ_ONCE(ki_thermal_throttle_enabled) ? 1 : 0);
}

static ssize_t thermal_throttle_store(struct kobject *kobj, struct kobj_attribute *attr,
				      const char *buf, size_t count)
{
	int val;
	bool want;
	bool bval;
	unsigned long flags;
	bool screen_on;
	char kbuf[16];
	char *trimmed;

	if (count == 0 || count >= sizeof(kbuf))
		return -EINVAL;
	memcpy(kbuf, buf, count);
	kbuf[count] = '\0';
	trimmed = strim(kbuf);

	if (!strcasecmp(trimmed, "auto") || !strcmp(trimmed, "-1")) {
		val = -1;
	} else if (!kstrtobool(trimmed, &bval)) {
		val = bval ? 1 : 0;
	} else {
		return -EINVAL;
	}

	mutex_lock(&ki_profile_mutex);
	WRITE_ONCE(ki_user_thermal_throttle, val);
	screen_on = READ_ONCE(ki_screen_on);
	if (val >= 0)
		want = (val != 0) || !screen_on;
	else
		want = ki_tunes[ki_effective_mode()].thermal_throttle || !screen_on;

	spin_lock_irqsave(&ki_guard_lock, flags);
	WRITE_ONCE(ki_thermal_throttle_enabled, want);
	ki_guard_tripped = false;
	ki_guard_parked = false;
	spin_unlock_irqrestore(&ki_guard_lock, flags);

	if (!want)
		mod_delayed_work(system_highpri_wq, &ki_guard_work, 0);
	else
		cancel_delayed_work(&ki_guard_work);

	mutex_unlock(&ki_profile_mutex);

	pr_info("ki_profile: thermal_throttle user set to %d (active=%d)\n",
		val, READ_ONCE(ki_thermal_throttle_enabled));
	return count;
}

static ssize_t wifi_low_latency_show(struct kobject *kobj,
				     struct kobj_attribute *attr, char *buf)
{
	return scnprintf(buf, PAGE_SIZE, "%d\n", READ_ONCE(ki_user_wifi_low_latency));
}

static ssize_t wifi_low_latency_store(struct kobject *kobj,
				      struct kobj_attribute *attr,
				      const char *buf, size_t count)
{
	int val;
	char *trimmed;
	char kbuf[16];

	if (count == 0 || count >= sizeof(kbuf))
		return -EINVAL;
	memcpy(kbuf, buf, count);
	kbuf[count] = '\0';
	trimmed = strim(kbuf);

	if (!strcasecmp(trimmed, "auto"))
		val = -1;
	else if (kstrtoint(trimmed, 10, &val) || val < -1 || val > 1)
		return -EINVAL;

	mutex_lock(&ki_profile_mutex);
	WRITE_ONCE(ki_user_wifi_low_latency, val);
	ki_wifi_sync_state(ki_effective_mode(), READ_ONCE(ki_screen_on));
	mutex_unlock(&ki_profile_mutex);

	pr_info("ki_profile: wifi_low_latency set to %d (active=%d)\n",
		val, ki_wifi_low_latency_enabled());
	return count;
}

static ssize_t ki_max_freq_store(int i, const char *buf, size_t count)
{
	unsigned int val;
	int ret;

	if (kstrtouint(buf, 10, &val))
		return -EINVAL;

	if (val && val < 300000)	/* below lowest valid SM8150 CPU OPP */
		return -EINVAL;

	mutex_lock(&ki_profile_mutex);
	WRITE_ONCE(ki_user_max_freq[i], val);
	ret = ki_cpufreq_set_limits(ki_cluster_cpu[i], 0,
				    ki_target_max(i, ki_effective_mode()));
	if (ret == -EBUSY) {
		ki_apply_incomplete = true;
		WRITE_ONCE(ki_screen_retry, 0);
		queue_delayed_work(system_highpri_wq, &ki_screen_work,
				   msecs_to_jiffies(100));
	}
	mutex_unlock(&ki_profile_mutex);
	/* value is stored either way; -EBUSY tells the writer retry is queued */
	return ret == -EBUSY ? ret : (ssize_t)count;
}

static ssize_t max_freq_silver_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	unsigned int val = ki_cpufreq_get_max(ki_cluster_cpu[0]);
	return scnprintf(buf, PAGE_SIZE, "%u\n", val);
}

static ssize_t max_freq_silver_store(struct kobject *kobj, struct kobj_attribute *attr,
				     const char *buf, size_t count)
{
	return ki_max_freq_store(0, buf, count);
}

static ssize_t max_freq_gold_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	unsigned int val = ki_cpufreq_get_max(ki_cluster_cpu[1]);
	return scnprintf(buf, PAGE_SIZE, "%u\n", val);
}

static ssize_t max_freq_gold_store(struct kobject *kobj, struct kobj_attribute *attr,
				   const char *buf, size_t count)
{
	return ki_max_freq_store(1, buf, count);
}

static ssize_t max_freq_prime_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	unsigned int val = ki_cpufreq_get_max(ki_cluster_cpu[2]);
	return scnprintf(buf, PAGE_SIZE, "%u\n", val);
}

static ssize_t max_freq_prime_store(struct kobject *kobj, struct kobj_attribute *attr,
				    const char *buf, size_t count)
{
	return ki_max_freq_store(2, buf, count);
}

static ssize_t reapply_store(struct kobject *kobj, struct kobj_attribute *attr,
			     const char *buf, size_t count)
{
	int ret;

	mutex_lock(&ki_profile_mutex);
	ret = ki_apply_effective(true);
	mutex_unlock(&ki_profile_mutex);

	if (ret > 0)		/* bitmask of failed sugov clusters, not byte count */
		ret = -EAGAIN;
	return ret < 0 ? ret : (ssize_t)count;
}

static struct kobj_attribute mode_attr = __ATTR_RW(mode);
static struct kobj_attribute current_profile_attr = __ATTR_RO(current_profile);
static struct kobj_attribute available_modes_attr = __ATTR_RO(available_modes);
static struct kobj_attribute thermal_throttle_attr = __ATTR_RW(thermal_throttle);
static struct kobj_attribute wifi_low_latency_attr = __ATTR_RW(wifi_low_latency);
static struct kobj_attribute active_profile_attr = __ATTR_RO(active_profile);
static struct kobj_attribute screen_off_battery_attr = __ATTR_RW(screen_off_battery);
static struct kobj_attribute max_freq_silver_attr = __ATTR_RW(max_freq_silver);
static struct kobj_attribute max_freq_gold_attr = __ATTR_RW(max_freq_gold);
static struct kobj_attribute max_freq_prime_attr = __ATTR_RW(max_freq_prime);
static struct kobj_attribute screen_state_attr = __ATTR_RO(screen_state);
static struct kobj_attribute reapply_attr = __ATTR_WO(reapply);

/*
 * Userspace control interface via /proc/ki_profile (0644)
 */
static ssize_t ki_profile_proc_read(struct file *file, char __user *buf,
		size_t count, loff_t *ppos)
{
	char kbuf[32];
	int len;
	int mode = READ_ONCE(current_profile_mode);
	const char *name = "unknown";

	if (mode >= 0 && mode < KI_PROFILE_MAX)
		name = profile_names[mode];

	len = scnprintf(kbuf, sizeof(kbuf), "%d (%s)\n", mode, name);
	return simple_read_from_buffer(buf, count, ppos, kbuf, len);
}

static ssize_t ki_profile_proc_write(struct file *file, const char __user *buf,
		size_t count, loff_t *ppos)
{
	char kbuf[32];
	int val = -1;
	char *trimmed;

	if (count == 0 || count >= sizeof(kbuf))
		return -EINVAL;

	if (copy_from_user(kbuf, buf, count))
		return -EFAULT;

	kbuf[count] = '\0';
	trimmed = strim(kbuf);

	if (!strcmp(trimmed, "0") || !strcasecmp(trimmed, "battery"))
		val = KI_PROFILE_BATTERY;
	else if (!strcmp(trimmed, "1") || !strcasecmp(trimmed, "balanced"))
		val = KI_PROFILE_BALANCED;
	else if (!strcmp(trimmed, "2") || !strcasecmp(trimmed, "performance"))
		val = KI_PROFILE_PERFORMANCE;
	else if (!kstrtoint(trimmed, 10, &val)) {
		if (val < 0 || val >= KI_PROFILE_MAX)
			return -EINVAL;
	} else {
		return -EINVAL;
	}

	mutex_lock(&ki_profile_mutex);
	ki_user_set_mode(val);
	mutex_unlock(&ki_profile_mutex);

	return count;
}

static const struct file_operations ki_profile_proc_fops = {
	.owner = THIS_MODULE,
	.read = ki_profile_proc_read,
	.write = ki_profile_proc_write,
	.llseek = default_llseek,
};

static struct attribute *ki_profile_attrs[] = {
	&mode_attr.attr,
	&current_profile_attr.attr,
	&available_modes_attr.attr,
	&thermal_throttle_attr.attr,
	&wifi_low_latency_attr.attr,
	&active_profile_attr.attr,
	&screen_off_battery_attr.attr,
	&max_freq_silver_attr.attr,
	&max_freq_gold_attr.attr,
	&max_freq_prime_attr.attr,
	&screen_state_attr.attr,
	&reapply_attr.attr,
	NULL,
};

static const struct attribute_group ki_profile_attr_group = {
	.attrs = ki_profile_attrs,
};

static struct kobject *ki_profile_kobj;
static struct delayed_work ki_profile_delayed_work;
static int boot_settle_retries;

/*
 * TWRP/OrangeFox have no PowerHAL or top-app boost, so their single-threaded
 * UI stays on a LITTLE core under schedutil and lags.
 */
static struct delayed_work ki_recovery_work;
static int ki_recovery_retries;

static void ki_recovery_work_fn(struct work_struct *work)
{
	int i, err = 0;

	for (i = 0; i < KI_NR_CLUSTERS; i++) {
		unsigned int cpu = ki_cluster_cpu[i];
		unsigned int freq = ki_tunes[KI_PROFILE_BALANCED].cl[i].max_freq;

		if (!freq)
			freq = ki_cpufreq_get_max(cpu);
		if (freq && ki_cpufreq_set_limits(cpu, freq, freq) == -EBUSY)
			err = -EBUSY;
	}

	if (err && ki_recovery_retries++ < 10) {
		schedule_delayed_work(&ki_recovery_work, msecs_to_jiffies(500));
		return;
	}
	pr_info("ki_profile: recovery boot, clusters pinned at Balanced max%s\n",
		err ? " (partial)" : "");
}

static bool __init ki_is_recovery_boot(void)
{
	if (strstr(saved_command_line, "androidboot.mode=recovery"))
		return true;
	return strstr(saved_command_line, "androidboot.slot_suffix=") &&
	       !strstr(saved_command_line, "androidboot.force_normal_boot=1");
}

static void ki_profile_delayed_work_fn(struct work_struct *work)
{
	int err;

	mutex_lock(&ki_profile_mutex);
	ki_in_boot_settle = true;
	err = ki_apply_effective(true);
	ki_in_boot_settle = false;
	mutex_unlock(&ki_profile_mutex);

	if (err && boot_settle_retries < 6) {
		boot_settle_retries++;
		pr_info("ki_profile: sugov limits pending (err=%d), retrying in 5s (%d/6)\n",
			err, boot_settle_retries);
		schedule_delayed_work(&ki_profile_delayed_work, msecs_to_jiffies(5000));
		return;
	}

	if (err) {
		pr_warn("ki_profile: Boot settlement gave up, err=%d\n", err);
	} else {
		int active = ki_get_active_profile();
		const char *active_name = (active >= 0 && active < KI_PROFILE_MAX) ?
					  profile_names[active] : "unknown";

		pr_info("ki_profile: Boot settlement complete, profile %d (%s) active\n",
			active, active_name);
	}
}

static int __init ki_profile_init(void)
{
	int rc;

	/* 1. Initialize all delayed work queues BEFORE creating sysfs */
	INIT_DELAYED_WORK(&ki_guard_work, ki_guard_work_fn);
	INIT_DELAYED_WORK(&ki_screen_work, ki_screen_work_fn);
	INIT_WORK(&ki_screen_off_work, ki_screen_off_work_fn);
	INIT_DELAYED_WORK(&ki_psy_work, ki_psy_work_fn);
	INIT_DELAYED_WORK(&ki_profile_delayed_work, ki_profile_delayed_work_fn);

	/* 2. Create kobject and sysfs group */
	ki_profile_kobj = kobject_create_and_add("ki_profile", kernel_kobj);
	if (!ki_profile_kobj) {
		pr_err("ki_profile: Failed to create kobject\n");
		return -ENOMEM;
	}

	rc = sysfs_create_group(ki_profile_kobj, &ki_profile_attr_group);
	if (rc) {
		pr_err("ki_profile: Failed to create sysfs group\n");
		kobject_put(ki_profile_kobj);
		return rc;
	}

	/* Control interface via /proc/ki_profile (0644: root RW, user RO) */
	if (!proc_create("ki_profile", 0644, NULL, &ki_profile_proc_fops))
		pr_warn("ki_profile: Failed to create /proc/ki_profile entry\n");

	/* Recovery: skip profiles and notifiers, just keep the UI fast */
	if (ki_is_recovery_boot()) {
		INIT_DELAYED_WORK(&ki_recovery_work, ki_recovery_work_fn);
		schedule_delayed_work(&ki_recovery_work, 0);
		return 0;
	}

	/* 3. Apply default profile */
	mutex_lock(&ki_profile_mutex);
	ki_apply_effective(true);
	mutex_unlock(&ki_profile_mutex);

	/* 4. Register MSM DRM display notifier */
	rc = msm_drm_register_client(&ki_display_nb);
	if (rc)
		pr_warn("ki_profile: display notifier register failed (%d), screen-off battery disabled\n",
			rc);

	/* 5. Register Power Supply notifier for charging state changes while screen off */
	rc = power_supply_reg_notifier(&ki_psy_nb);
	if (rc)
		pr_warn("ki_profile: power supply notifier register failed (%d)\n", rc);

	/*
	 * Schedule delayed enforcement after 25 seconds so userspace post_boot
	 * scripts (which overwrite schedutil and migration margins) are overridden
	 * by Ki-Profile.
	 */
	schedule_delayed_work(&ki_profile_delayed_work, msecs_to_jiffies(25000));

	pr_info("ki_profile: Ki-kernel Profile driver initialized (default: Balanced)\n");
	return 0;
}
late_initcall(ki_profile_init);

MODULE_DESCRIPTION("Ki-kernel CPU Profile Driver");
MODULE_LICENSE("GPL v2");
