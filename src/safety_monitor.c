#include "safety_monitor.h"

// ============================================================================
// 내부 함수
// ============================================================================

static void send_alert(safety_monitor_t *monitor, const char *message)
{
    system_message_t *msg = malloc(sizeof(system_message_t));
    if (!msg)
        return;

    msg->type = MSG_ALERT;
    msg->state = STATE_DANGER;
    safe_strncpy(msg->message, message, sizeof(msg->message));
    msg->timestamp = time(NULL);

    if (!queue_push(monitor->msg_queue, msg, 1000))
    {
        free(msg);
        LOG(LOG_ERROR, "Safety: Failed to send alert message");
    }
}

static void check_pressure(safety_monitor_t *monitor)
{
    pressure_data_t data;
    sensor_status_t status = pressure_read(&monitor->pressure, &data);

    if (status != SENSOR_OK)
    {
        LOG(LOG_WARN, "Pressure: Sensor read failed");
        return;
    }

    if (data.pressure > monitor->config->safety.pressure_threshold)
    {
        monitor->pressure_state.danger_count++;

        // 1초 이상 (10회 * 100ms) 지속되면 알림
        if (monitor->pressure_state.danger_count >= 10 &&
            !monitor->pressure_state.alert_sent)
        {

            send_alert(monitor, "아기가 엎드린 것 같아요");
            monitor->pressure_state.alert_sent = true;
            LOG(LOG_WARN, "Pressure: Baby prone position detected!");
        }
    }
    else
    {
        // 정상으로 돌아옴
        if (monitor->pressure_state.danger_count > 0)
        {
            LOG(LOG_INFO, "Pressure: Returned to normal");
        }
        monitor->pressure_state.danger_count = 0;
        monitor->pressure_state.alert_sent = false;
    }

    LOG(LOG_DEBUG, "Pressure: %d (threshold: %d)",
        data.pressure, monitor->config->safety.pressure_threshold);
}

static void check_distance(safety_monitor_t *monitor)
{
    ultrasonic_data_t data;
    sensor_status_t status = ultrasonic_read(&monitor->ultrasonic, &data);

    if (status != SENSOR_OK)
    {
        LOG(LOG_WARN, "Ultrasonic: Sensor read failed");
        return;
    }

    if (data.distance_cm < monitor->config->safety.distance_threshold)
    {
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "아이가 부딪힐 것 같아요 (거리: %.1fcm)",
                 data.distance_cm);
        send_alert(monitor, msg);

        LOG(LOG_WARN, "Distance: Collision warning! (%.1fcm)", data.distance_cm);
    }

    LOG(LOG_DEBUG, "Distance: %.1fcm", data.distance_cm);
}

// ============================================================================
// 메인 스레드 함수
// ============================================================================

static void *safety_monitor_thread(void *arg)
{
    safety_monitor_t *monitor = (safety_monitor_t *)arg;

    LOG(LOG_INFO, "Safety monitor thread started");

    while (monitor->running)
    {
        check_pressure(monitor);
        check_distance(monitor);

        usleep(100000); // 100ms
    }

    LOG(LOG_INFO, "Safety monitor thread stopped");
    return NULL;
}

// ============================================================================
// 공개 함수
// ============================================================================

safety_monitor_t *safety_monitor_create(config_t *config, thread_safe_queue_t *msg_queue)
{
    safety_monitor_t *monitor = calloc(1, sizeof(safety_monitor_t));
    if (!monitor)
        return NULL;

    monitor->config = config;
    monitor->msg_queue = msg_queue;
    monitor->running = false;

    // 센서 초기화
    if (pressure_init(&monitor->pressure) != 0)
    {
        LOG(LOG_ERROR, "Safety: Failed to initialize pressure sensor");
        free(monitor);
        return NULL;
    }

    if (ultrasonic_init(&monitor->ultrasonic) != 0)
    {
        LOG(LOG_ERROR, "Safety: Failed to initialize ultrasonic sensor");
        pressure_cleanup(&monitor->pressure);
        free(monitor);
        return NULL;
    }

    LOG(LOG_INFO, "Safety monitor created");
    return monitor;
}

void safety_monitor_destroy(safety_monitor_t *monitor)
{
    if (!monitor)
        return;

    if (monitor->running)
    {
        safety_monitor_stop(monitor);
    }

    ultrasonic_cleanup(&monitor->ultrasonic);
    pressure_cleanup(&monitor->pressure);

    free(monitor);
    LOG(LOG_INFO, "Safety monitor destroyed");
}

int safety_monitor_start(safety_monitor_t *monitor)
{
    if (monitor->running)
    {
        LOG(LOG_WARN, "Safety: Already running");
        return 0;
    }

    monitor->running = true;

    if (pthread_create(&monitor->thread, NULL, safety_monitor_thread, monitor) != 0)
    {
        LOG(LOG_ERROR, "Safety: Failed to create thread");
        monitor->running = false;
        return -1;
    }

    LOG(LOG_INFO, "Safety monitor started");
    return 0;
}

void safety_monitor_stop(safety_monitor_t *monitor)
{
    if (!monitor->running)
        return;

    LOG(LOG_INFO, "Stopping safety monitor...");
    monitor->running = false;

    pthread_join(monitor->thread, NULL);

    LOG(LOG_INFO, "Safety monitor stopped");
}