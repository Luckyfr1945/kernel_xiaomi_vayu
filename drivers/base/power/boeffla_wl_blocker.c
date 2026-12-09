// SPDX-License-Identifier: GPL-2.0
/*
 * Boeffla Wakelock Blocker
 *
 * Implements a generic sysfs interface to block selected wakelocks
 * from keeping the device awake, significantly boosting deep sleep time.
 * Fully compatible with NKM (N0Kontzzz Kernel Manager), FKM (Franco Kernel Manager),
 * EXKM, and SmartPack-Kernel Manager.
 *
 * Author: andip71 (original design)
 * Hardened & modernized for Linux 4.19 / Android SM8250
 */

#include <linux/module.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/device.h>
#include <linux/miscdevice.h>
#include <linux/printk.h>
#include <linux/string.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include "boeffla_wl_blocker.h"

#define DRIVER_VERSION "1.1.0"

/* Default blocked wakelocks (safe non-critical wakeups to reduce idle battery drain) */
#define DEFAULT_BLOCKED_WAKELOCKS "wlan_pno_wl;wlan_extscan_wl;netlink;scan_wake_lock;hal_bluetooth_lock"

static char list_wl[LENGTH_LIST_WL] = {0};
static char list_wl_default[LENGTH_LIST_WL_DEFAULT] = {0};
static char list_wl_search[LENGTH_LIST_WL_SEARCH] = {0};

static DEFINE_SPINLOCK(wl_blocker_lock);

static bool wl_blocker_active = false;
static bool wl_blocker_debug = false;

/*
 * Critical wakeups that MUST NEVER be blocked to preserve 100% reliable
 * alarms, phone calls, WhatsApp/VoIP calls, FCM push notifications,
 * power key / fingerprint wakeups, display wakeups, and background media/audio streaming.
 */
static bool is_critical_wakelock(const char *name)
{
	if (!name)
		return true;

	if (strstr(name, "alarmtimer") ||
	    strstr(name, "alarm") ||
	    strstr(name, "rtc") ||
	    strstr(name, "event") ||
	    strstr(name, "gpio_keys") ||
	    strstr(name, "fingerprint") ||
	    strstr(name, "fp_wakelock") ||
	    strstr(name, "fpc") ||
	    strstr(name, "qcom_rx_wakelock") ||
	    strstr(name, "IPA_WS") ||
	    strstr(name, "IPA_CLIENT") ||
	    strstr(name, "wlan_wake") ||
	    strstr(name, "wlan_ctrl_wake") ||
	    strstr(name, "wlan_rx_wake") ||
	    strstr(name, "AudioMix") ||
	    strstr(name, "audio") ||
	    strstr(name, "Audio") ||
	    strstr(name, "sound") ||
	    strstr(name, "media") ||
	    strstr(name, "wlan_wow_wl") ||
	    strstr(name, "netmgr_wl") ||
	    strstr(name, "msm_drm") ||
	    strstr(name, "display"))
		return true;

	return false;
}

static void build_search_string(const char *list1, const char *list2)
{
	unsigned long flags;

	spin_lock_irqsave(&wl_blocker_lock, flags);

	snprintf(list_wl_search, sizeof(list_wl_search), ";%s;%s;", list1, list2);

	/* Set flag if search string contains actual entries beyond delimiters */
	if (strlen(list_wl_search) > 4)
		wl_blocker_active = true;
	else
		wl_blocker_active = false;

	spin_unlock_irqrestore(&wl_blocker_lock, flags);

	/* Relax any matching wakelocks currently active */
	boeffla_wl_blocker_relax_blocked();
}

bool is_wakelock_blocked(const char *name)
{
	char search_pattern[128];
	unsigned long flags;
	bool blocked = false;

	if (!wl_blocker_active || !name)
		return false;

	/* Never block system-critical wakeups */
	if (is_critical_wakelock(name))
		return false;

	if (snprintf(search_pattern, sizeof(search_pattern), ";%s;", name) >= sizeof(search_pattern))
		return false;

	spin_lock_irqsave(&wl_blocker_lock, flags);
	if (strstr(list_wl_search, search_pattern))
		blocked = true;
	spin_unlock_irqrestore(&wl_blocker_lock, flags);

	if (blocked && unlikely(wl_blocker_debug))
		pr_info("boeffla_wl_blocker: blocked %s\n", name);

	return blocked;
}
EXPORT_SYMBOL_GPL(is_wakelock_blocked);

/* sysfs shared helpers */
static ssize_t wl_blocker_list_read(char *buf)
{
	unsigned long flags;
	ssize_t ret;

	spin_lock_irqsave(&wl_blocker_lock, flags);
	ret = sprintf(buf, "%s\n", list_wl);
	spin_unlock_irqrestore(&wl_blocker_lock, flags);

	return ret;
}

static ssize_t wl_blocker_list_write(const char *buf, size_t count)
{
	unsigned long flags;
	size_t len = count;

	if (len >= LENGTH_LIST_WL)
		return -EINVAL;

	spin_lock_irqsave(&wl_blocker_lock, flags);
	if (sysfs_streq(buf, "1") || sysfs_streq(buf, "on") || sysfs_streq(buf, "enable")) {
		strncpy(list_wl, DEFAULT_BLOCKED_WAKELOCKS, sizeof(list_wl) - 1);
		list_wl[sizeof(list_wl) - 1] = '\0';
	} else if (sysfs_streq(buf, "0") || sysfs_streq(buf, "off") || sysfs_streq(buf, "disable")) {
		list_wl[0] = '\0';
	} else {
		strncpy(list_wl, buf, len);
		list_wl[len] = '\0';
		if (len > 0 && list_wl[len - 1] == '\n')
			list_wl[len - 1] = '\0';
	}
	spin_unlock_irqrestore(&wl_blocker_lock, flags);

	build_search_string(list_wl, list_wl_default);

	return count;
}

static ssize_t wl_enabled_read(char *buf)
{
	return sprintf(buf, "%u\n", wl_blocker_active ? 1 : 0);
}

static ssize_t wl_enabled_write(const char *buf, size_t count)
{
	unsigned int val;
	unsigned long flags;

	if (kstrtouint(buf, 0, &val))
		return -EINVAL;

	spin_lock_irqsave(&wl_blocker_lock, flags);
	if (val) {
		strncpy(list_wl, DEFAULT_BLOCKED_WAKELOCKS, sizeof(list_wl) - 1);
		list_wl[sizeof(list_wl) - 1] = '\0';
	} else {
		list_wl[0] = '\0';
	}
	spin_unlock_irqrestore(&wl_blocker_lock, flags);

	build_search_string(list_wl, list_wl_default);
	return count;
}

static ssize_t wl_default_read(char *buf)
{
	unsigned long flags;
	ssize_t ret;

	spin_lock_irqsave(&wl_blocker_lock, flags);
	ret = sprintf(buf, "%s\n", list_wl_default);
	spin_unlock_irqrestore(&wl_blocker_lock, flags);

	return ret;
}

static ssize_t wl_default_write(const char *buf, size_t count)
{
	unsigned long flags;
	size_t len = count;

	if (len >= LENGTH_LIST_WL_DEFAULT)
		return -EINVAL;

	spin_lock_irqsave(&wl_blocker_lock, flags);
	strncpy(list_wl_default, buf, len);
	list_wl_default[len] = '\0';

	if (len > 0 && list_wl_default[len - 1] == '\n')
		list_wl_default[len - 1] = '\0';
	spin_unlock_irqrestore(&wl_blocker_lock, flags);

	build_search_string(list_wl, list_wl_default);

	return count;
}

static ssize_t wl_version_read(char *buf)
{
	return sprintf(buf, "%s\n", DRIVER_VERSION);
}

static ssize_t wl_debug_read(char *buf)
{
	return sprintf(buf, "%u\n", wl_blocker_debug ? 1 : 0);
}

static ssize_t wl_debug_write(const char *buf, size_t count)
{
	unsigned int val;

	if (kstrtouint(buf, 0, &val))
		return -EINVAL;

	wl_blocker_debug = !!val;
	return count;
}

/* sysfs: device attributes (/sys/devices/virtual/misc/boeffla_wakelock_blocker/) */
static ssize_t wakelock_blocker_show(struct device *dev,
				     struct device_attribute *attr, char *buf)
{
	return wl_blocker_list_read(buf);
}

static ssize_t wakelock_blocker_store(struct device *dev,
				      struct device_attribute *attr,
				      const char *buf, size_t count)
{
	return wl_blocker_list_write(buf, count);
}
static DEVICE_ATTR_RW(wakelock_blocker);

static ssize_t enabled_show(struct device *dev,
			    struct device_attribute *attr, char *buf)
{
	return wl_enabled_read(buf);
}

static ssize_t enabled_store(struct device *dev,
			     struct device_attribute *attr,
			     const char *buf, size_t count)
{
	return wl_enabled_write(buf, count);
}
static DEVICE_ATTR_RW(enabled);

static ssize_t wakelock_blocker_default_show(struct device *dev,
					     struct device_attribute *attr,
					     char *buf)
{
	return wl_default_read(buf);
}

static ssize_t wakelock_blocker_default_store(struct device *dev,
					      struct device_attribute *attr,
					      const char *buf, size_t count)
{
	return wl_default_write(buf, count);
}
static DEVICE_ATTR_RW(wakelock_blocker_default);

static struct device_attribute dev_attr_default_wakelocks = {
	.attr = { .name = "default_wakelocks", .mode = 0644 },
	.show = wakelock_blocker_default_show,
	.store = wakelock_blocker_default_store,
};

static ssize_t version_show(struct device *dev,
			    struct device_attribute *attr, char *buf)
{
	return wl_version_read(buf);
}
static DEVICE_ATTR_RO(version);

static ssize_t debug_show(struct device *dev,
			  struct device_attribute *attr, char *buf)
{
	return wl_debug_read(buf);
}

static ssize_t debug_store(struct device *dev,
			   struct device_attribute *attr,
			   const char *buf, size_t count)
{
	return wl_debug_write(buf, count);
}
static DEVICE_ATTR_RW(debug);

static struct attribute *boeffla_wl_blocker_attrs[] = {
	&dev_attr_enabled.attr,
	&dev_attr_wakelock_blocker.attr,
	&dev_attr_wakelock_blocker_default.attr,
	&dev_attr_default_wakelocks.attr,
	&dev_attr_version.attr,
	&dev_attr_debug.attr,
	NULL,
};

static const struct attribute_group boeffla_wl_blocker_group = {
	.attrs = boeffla_wl_blocker_attrs,
};

/* sysfs: kobject attributes (/sys/kernel/wakelock_blocker/) */
static ssize_t kobj_enabled_show(struct kobject *kobj,
				 struct kobj_attribute *attr, char *buf)
{
	return wl_enabled_read(buf);
}

static ssize_t kobj_enabled_store(struct kobject *kobj,
				  struct kobj_attribute *attr,
				  const char *buf, size_t count)
{
	return wl_enabled_write(buf, count);
}

static ssize_t kobj_wakelock_blocker_show(struct kobject *kobj,
					  struct kobj_attribute *attr, char *buf)
{
	return wl_blocker_list_read(buf);
}

static ssize_t kobj_wakelock_blocker_store(struct kobject *kobj,
					   struct kobj_attribute *attr,
					   const char *buf, size_t count)
{
	return wl_blocker_list_write(buf, count);
}

static ssize_t kobj_default_show(struct kobject *kobj,
				 struct kobj_attribute *attr, char *buf)
{
	return wl_default_read(buf);
}

static ssize_t kobj_default_store(struct kobject *kobj,
				  struct kobj_attribute *attr,
				  const char *buf, size_t count)
{
	return wl_default_write(buf, count);
}

static ssize_t kobj_version_show(struct kobject *kobj,
				 struct kobj_attribute *attr, char *buf)
{
	return wl_version_read(buf);
}

static ssize_t kobj_debug_show(struct kobject *kobj,
			       struct kobj_attribute *attr, char *buf)
{
	return wl_debug_read(buf);
}

static ssize_t kobj_debug_store(struct kobject *kobj,
				struct kobj_attribute *attr,
				const char *buf, size_t count)
{
	return wl_debug_write(buf, count);
}

static struct kobj_attribute kobj_attr_enabled =
	__ATTR(enabled, 0644, kobj_enabled_show, kobj_enabled_store);
static struct kobj_attribute kobj_attr_wakelock_blocker =
	__ATTR(wakelock_blocker, 0644, kobj_wakelock_blocker_show, kobj_wakelock_blocker_store);
static struct kobj_attribute kobj_attr_wakelock_blocker_default =
	__ATTR(wakelock_blocker_default, 0644, kobj_default_show, kobj_default_store);
static struct kobj_attribute kobj_attr_default_wakelocks =
	__ATTR(default_wakelocks, 0644, kobj_default_show, kobj_default_store);
static struct kobj_attribute kobj_attr_version =
	__ATTR(version, 0444, kobj_version_show, NULL);
static struct kobj_attribute kobj_attr_debug =
	__ATTR(debug, 0644, kobj_debug_show, kobj_debug_store);

static struct attribute *wl_blocker_kobj_attrs[] = {
	&kobj_attr_enabled.attr,
	&kobj_attr_wakelock_blocker.attr,
	&kobj_attr_wakelock_blocker_default.attr,
	&kobj_attr_default_wakelocks.attr,
	&kobj_attr_version.attr,
	&kobj_attr_debug.attr,
	NULL,
};

static const struct attribute_group wl_blocker_kobj_group = {
	.attrs = wl_blocker_kobj_attrs,
};

static struct miscdevice boeffla_wl_blocker_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "boeffla_wakelock_blocker",
};

static struct kobject *wl_blocker_kobj;

static int __init boeffla_wl_blocker_init(void)
{
	int ret;

	ret = misc_register(&boeffla_wl_blocker_device);
	if (ret) {
		pr_err("boeffla_wl_blocker: misc_register failed (%d)\n", ret);
		return ret;
	}

	ret = sysfs_create_group(&boeffla_wl_blocker_device.this_device->kobj,
				 &boeffla_wl_blocker_group);
	if (ret) {
		pr_err("boeffla_wl_blocker: sysfs_create_group failed (%d)\n", ret);
		misc_deregister(&boeffla_wl_blocker_device);
		return ret;
	}

	/* Also expose cleanly under /sys/kernel/wakelock_blocker/ */
	wl_blocker_kobj = kobject_create_and_add("wakelock_blocker", kernel_kobj);
	if (wl_blocker_kobj) {
		ret = sysfs_create_group(wl_blocker_kobj, &wl_blocker_kobj_group);
		if (ret) {
			pr_warn("boeffla_wl_blocker: kobj sysfs_create_group failed (%d)\n", ret);
			kobject_put(wl_blocker_kobj);
			wl_blocker_kobj = NULL;
		}
	}

	/* Default: OFF initially */
	list_wl[0] = '\0';
	list_wl_default[0] = '\0';
	build_search_string(list_wl, list_wl_default);

	pr_info("boeffla_wl_blocker: v%s registered successfully\n", DRIVER_VERSION);
	return 0;
}
late_initcall(boeffla_wl_blocker_init);

MODULE_AUTHOR("andip71");
MODULE_DESCRIPTION("Boeffla generic wakelock blocker");
MODULE_LICENSE("GPL v2");
