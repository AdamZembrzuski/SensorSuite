/*
 * sense_service.c — AZSensorSuite firmware, GATT service
 *
 * Copyright (c) 2026 Adam Zembrzuski
 * SPDX-License-Identifier: TAPR-OHL-1.0
 */

/**
 * @file sense_service.c
 * @brief GATT service declaration and characteristic handlers.
 */

#include <zephyr/kernel.h>
#include <zephyr/types.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/bluetooth/gatt.h>
#include <errno.h>

#include "sense_service.h"
#include "time_service.h"

LOG_MODULE_REGISTER(sense_service);

#define COUNT_NOTIFY_QUEUE_SIZE  16
#define COUNT_NOTIFY_MAX_RETRIES 3
#define COUNT_NOTIFY_RETRY_MS    50

/* ════════════════════════════════════════════════════════════════
 * State
 * ════════════════════════════════════════════════════════════════ */

static uint32_t object_count = 0;
static int32_t  temperature  = 0;
static uint32_t humidity     = 0;
static int64_t  timestamp    = 0;
static uint8_t  cmnd_ret     = 0;

static struct sense_cb sense_cb;
static const struct bt_gatt_attr *count_attr;

struct count_notification {
    struct bt_conn *conn;
    uint32_t count;
};

K_MSGQ_DEFINE(count_notifications, sizeof(struct count_notification),
              COUNT_NOTIFY_QUEUE_SIZE, __alignof__(struct count_notification));

static void count_notify_work_handler(struct k_work *work);
K_WORK_DELAYABLE_DEFINE(count_notify_work, count_notify_work_handler);

/* ════════════════════════════════════════════════════════════════
 * CCC handlers
 * ════════════════════════════════════════════════════════════════ */

static void sense_ccc_cfg_changed(const struct bt_gatt_attr *attr, uint16_t value)
{
    ARG_UNUSED(attr);
    ARG_UNUSED(value);
}

/* ════════════════════════════════════════════════════════════════
 * Characteristic read/write handlers
 * ════════════════════════════════════════════════════════════════ */

static ssize_t count_cb(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                        void *buf, uint16_t len, uint16_t offset)
{
    const uint32_t *value = attr->user_data;

    if (sense_cb.count_cb) {
        object_count = sense_cb.count_cb();
        return bt_gatt_attr_read(conn, attr, buf, len, offset, value, sizeof(*value));
    }

    return BT_GATT_ERR(BT_ATT_ERR_UNLIKELY);
}

static ssize_t temp_cb(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                       void *buf, uint16_t len, uint16_t offset)
{
    const int32_t *value = attr->user_data;

    if (sense_cb.temp_cb) {
        temperature = sense_cb.temp_cb();
        return bt_gatt_attr_read(conn, attr, buf, len, offset, value, sizeof(*value));
    }

    return BT_GATT_ERR(BT_ATT_ERR_UNLIKELY);
}

static ssize_t humid_cb(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                        void *buf, uint16_t len, uint16_t offset)
{
    const uint32_t *value = attr->user_data;

    if (sense_cb.humid_cb) {
        humidity = sense_cb.humid_cb();
        return bt_gatt_attr_read(conn, attr, buf, len, offset, value, sizeof(*value));
    }

    return BT_GATT_ERR(BT_ATT_ERR_UNLIKELY);
}

static ssize_t time_read_cb(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                            void *buf, uint16_t len, uint16_t offset)
{
    return bt_gatt_attr_read(conn, attr, buf, len, offset, attr->user_data, sizeof(uint64_t));
}

static ssize_t time_read_curr_cb(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                                 void *buf, uint16_t len, uint16_t offset)
{
    int64_t now_ms = get_current_timestamp();
    return bt_gatt_attr_read(conn, attr, buf, len, offset, &now_ms, sizeof(now_ms));
}

static ssize_t time_write_cb(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                             const void *buf, uint16_t len, uint16_t offset, uint8_t flags)
{
    if (len != sizeof(int64_t)) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
    }

    if (offset != 0) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
    }

    int64_t val = sys_get_le64(buf);

    if (val <= 0) {
        return BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED);
    }

    set_real_time(val);

    int64_t *stored_time = attr->user_data;
    *stored_time = val;

    return len;
}

static ssize_t cmnd_read_cb(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                            void *buf, uint16_t len, uint16_t offset)
{
    return bt_gatt_attr_read(conn, attr, buf, len, offset, attr->user_data, sizeof(uint8_t));
}

static ssize_t cmnd_cb(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                       const void *buf, uint16_t len, uint16_t offset, uint8_t flags)
{
    if (len != 1U) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
    }

    if (offset != 0) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
    }

    if (sense_cb.cmnd_cb) {
        uint8_t *storage = attr->user_data;
        *storage = sense_cb.cmnd_cb(*((uint8_t *)buf));
    }

    return len;
}

/* ════════════════════════════════════════════════════════════════
 * Service declaration
 * ════════════════════════════════════════════════════════════════ */

BT_GATT_SERVICE_DEFINE(sense_service_svc,
    BT_GATT_PRIMARY_SERVICE(BT_SERVICE_UUID),

    BT_GATT_CHARACTERISTIC(BT_COUNT_UUID,
        BT_GATT_CHRC_READ | BT_GATT_CHRC_NOTIFY,
        BT_GATT_PERM_READ, count_cb, NULL, &object_count),
    BT_GATT_CCC(sense_ccc_cfg_changed, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),

    BT_GATT_CHARACTERISTIC(BT_TEMP_UUID,
        BT_GATT_CHRC_READ | BT_GATT_CHRC_NOTIFY,
        BT_GATT_PERM_READ, temp_cb, NULL, &temperature),
    BT_GATT_CCC(sense_ccc_cfg_changed, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),

    BT_GATT_CHARACTERISTIC(BT_HUMIDITY_UUID,
        BT_GATT_CHRC_READ | BT_GATT_CHRC_NOTIFY,
        BT_GATT_PERM_READ, humid_cb, NULL, &humidity),
    BT_GATT_CCC(sense_ccc_cfg_changed, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),

    BT_GATT_CHARACTERISTIC(BT_BULK_UUID,
        BT_GATT_CHRC_NOTIFY,
        0, NULL, NULL, NULL),
    BT_GATT_CCC(sense_ccc_cfg_changed, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),

    BT_GATT_CHARACTERISTIC(BT_CURR_TIMESTAMP_UUID,
        BT_GATT_CHRC_READ,
        BT_GATT_PERM_READ, time_read_curr_cb, NULL, NULL),

    BT_GATT_CHARACTERISTIC(BT_BASE_TIMESTAMP_UUID,
        BT_GATT_CHRC_WRITE | BT_GATT_CHRC_READ,
        BT_GATT_PERM_WRITE_ENCRYPT | BT_GATT_PERM_READ_ENCRYPT,
        time_read_cb, time_write_cb, &timestamp),

    BT_GATT_CHARACTERISTIC(BT_COMMAND_UUID,
        BT_GATT_CHRC_WRITE | BT_GATT_CHRC_READ,
        BT_GATT_PERM_WRITE_ENCRYPT | BT_GATT_PERM_READ_ENCRYPT,
        cmnd_read_cb, cmnd_cb, &cmnd_ret),
);

/* ════════════════════════════════════════════════════════════════
 * Count notifications
 * ════════════════════════════════════════════════════════════════ */

static void count_notify_work_handler(struct k_work *work)
{
    ARG_UNUSED(work);

    /* Only this work item owns the notification currently being sent. */
    static struct count_notification pending;
    static uint8_t retries;

    if (!pending.conn && k_msgq_get(&count_notifications, &pending, K_NO_WAIT)) {
        return;
    }

    if (bt_gatt_is_subscribed(pending.conn, count_attr, BT_GATT_CCC_NOTIFY)) {
        uint32_t value = sys_cpu_to_le32(pending.count);
        int err = bt_gatt_notify(pending.conn, count_attr, &value, sizeof(value));
        if ((err == -ENOMEM || err == -EAGAIN) && retries < COUNT_NOTIFY_MAX_RETRIES) {
            retries++;
            k_work_reschedule(&count_notify_work, K_MSEC(COUNT_NOTIFY_RETRY_MS));
            return;
        }
        if (err && err != -ENOTCONN) {
            LOG_WRN("Count notification failed: %d", err);
        }
    }

    bt_conn_unref(pending.conn);
    pending.conn = NULL;
    retries = 0;

    if (k_msgq_num_used_get(&count_notifications) > 0) {
        k_work_schedule(&count_notify_work, K_NO_WAIT);
    }
}

/* ════════════════════════════════════════════════════════════════
 * Public API
 * ════════════════════════════════════════════════════════════════ */

int sense_service_init(struct sense_cb *callbacks)
{
    if (callbacks == NULL) {
        return -EINVAL;
    }

    sense_cb = *callbacks;
    count_attr = bt_gatt_find_by_uuid(sense_service_svc.attrs, sense_service_svc.attr_count,
                                     BT_COUNT_UUID);
    return count_attr ? 0 : -ENOENT;
}

int sense_service_object_count_notify(struct bt_conn *conn, uint32_t object_count)
{
    if (!bt_gatt_is_subscribed(conn, count_attr, BT_GATT_CCC_NOTIFY)) {
        return -EACCES;
    }

    struct count_notification notification = {
        .conn = bt_conn_ref(conn),
        .count = object_count,
    };
    int err = k_msgq_put(&count_notifications, &notification, K_NO_WAIT);
    if (err) {
        bt_conn_unref(notification.conn);
        return err;
    }

    k_work_schedule(&count_notify_work, K_NO_WAIT);
    return 0;
}

void sense_service_clear_count_notifications(void)
{
    struct count_notification notification;
    while (k_msgq_get(&count_notifications, &notification, K_NO_WAIT) == 0) {
        bt_conn_unref(notification.conn);
    }
    /* Release any in-flight retry for the disconnected peer promptly. */
    k_work_reschedule(&count_notify_work, K_NO_WAIT);
}
