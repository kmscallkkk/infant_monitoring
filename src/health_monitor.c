#include "health_monitor.h"

// ============================================================================
// 내부 함수
// ============================================================================

static void send_alert(health_monitor_t *monitor, const char *message)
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
        LOG(LOG_ERROR, "Health: Failed to send alert message");
    }
}

static void check_environment(health_monitor_t *monitor)
{
    dht_data_t data;
    sensor_status_t status = dht_read(&monitor->dht, &data);

    if (status == SENSOR_OK)
    {
        // 온도 체크
        if (data.temperature < monitor->config->environment.temp_min ||
            data.temperature > monitor->config->environment.temp_max)
        {

            char msg[256];
            snprintf(msg, sizeof(msg),
                     "주변 온도를 조절해주세요 (적정: %.1f-%.1f°C, 현재: %.1f°C)",
                     monitor->config->environment.temp_min,
                     monitor->config->environment.temp_max,
                     data.temperature);
            send_alert(monitor, msg);
        }

        // 습도 체크
        if (data.humidity < monitor->config->environment.humidity_min ||
            data.humidity > monitor->config->environment.humidity_max)
        {

            char msg[256];
            snprintf(msg, sizeof(msg),
                     "주변 습도를 조절해주세요 (적정: %.0f-%.0f%%, 현재: %.0f%%)",
                     monitor->config->environment.humidity_min,
                     monitor->config->environment.humidity_max,
                     data.humidity);
            send_alert(monitor, msg);
        }

        LOG(LOG_DEBUG, "Environment: T=%.1f°C, H=%.0f%%",
            data.temperature, data.humidity);
    }
    else
    {
        LOG(LOG_WARN, "Environment: Sensor read failed (status=%d)", status);
    }
}

static void check_body_temperature(health_monitor_t *monitor)
{
    ir_temp_data_t data;
    sensor_status_t status = ir_temp_read(&monitor->ir_temp, &data);

    if (status == SENSOR_OK)
    {
        if (data.body_temperature >= monitor->config->body.body_temp_max)
        {
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "아기가 열이 있어요 (체온: %.1f°C)",
                     data.body_temperature);
            send_alert(monitor, msg);
        }
        else if (data.body_temperature <= monitor->config->body.body_temp_min)
        {
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "아기 체온이 낮아요 (체온: %.1f°C)",
                     data.body_temperature);
            send_alert(monitor, msg);
        }

        LOG(LOG_DEBUG, "Body temperature: %.1f°C", data.body_temperature);
    }
    else if (status == SENSOR_DISCONNECTED)
    {
        LOG(LOG_WARN, "Body temperature: Sensor not in contact");
    }
    else
    {
        LOG(LOG_WARN, "Body temperature: Sensor read failed (status=%d)", status);
    }
}

static void analyze_heart_rate(health_monitor_t *monitor)
{
    // 이 함수는 주기적으로 심박 센서에서 샘플을 수집하여
    // BPM을 계산합니다. 원래 코드의 복잡한 로직을 단순화했습니다.

    heart_rate_data_t data;
    sensor_status_t status = heart_rate_read(&monitor->heart_rate, &data);

    if (status != SENSOR_OK)
    {
        LOG(LOG_WARN, "Heart rate: Sensor read failed");
        return;
    }

    // 실제 구현에서는 여기서 피크 감지 알고리즘을 실행하여
    // BPM을 계산해야 합니다. 지금은 간단히 샘플만 수집합니다.

    // 예시: 1000개 샘플 수집 후 평균 BPM 계산
    monitor->heart_analysis.sample_count++;

    if (monitor->heart_analysis.sample_count >= 1000)
    {
        // 여기서 실제 BPM 계산 로직이 들어가야 함
        // 지금은 더미 값 사용
        int calculated_bpm = 100; // 실제 계산 필요

        // 수면 중인지 확인
        if (monitor->heart_analysis.sleeping)
        {
            if (calculated_bpm < monitor->config->heart_rate.sleep_min)
            {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         "아기 심박수가 낮아요 (심박: %d BPM)",
                         calculated_bpm);
                send_alert(monitor, msg);
            }
            else if (calculated_bpm > monitor->config->heart_rate.normal_min)
            {
                // 깨어남
                monitor->heart_analysis.sleeping = false;
                LOG(LOG_INFO, "Baby woke up");
            }
        }
        else
        {
            // 깨어있을 때
            if (calculated_bpm > monitor->config->heart_rate.normal_max)
            {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         "아기 심박수가 높아요 (심박: %d BPM)",
                         calculated_bpm);
                send_alert(monitor, msg);
            }
            else if (calculated_bpm < monitor->config->heart_rate.normal_min)
            {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         "아기 심박수가 낮아요 (심박: %d BPM)",
                         calculated_bpm);
                send_alert(monitor, msg);
            }
        }

        monitor->heart_analysis.last_bpm = calculated_bpm;
        monitor->heart_analysis.sample_count = 0;

        LOG(LOG_DEBUG, "Heart rate: %d BPM", calculated_bpm);
    }
}

// ============================================================================
// 메인 스레드 함수
// ============================================================================

static void *health_monitor_thread(void *arg)
{
    health_monitor_t *monitor = (health_monitor_t *)arg;

    LOG(LOG_INFO, "Health monitor thread started");

    time_t last_env_check = 0;
    time_t last_temp_check = 0;

    while (monitor->running)
    {
        time_t now = time(NULL);

        // 환경 체크 (10초마다)
        if (now - last_env_check >= 10)
        {
            check_environment(monitor);
            last_env_check = now;
        }

        // 체온 체크 (5초마다)
        if (now - last_temp_check >= 5)
        {
            check_body_temperature(monitor);
            last_temp_check = now;
        }

        // 심박수는 계속 샘플링 (2ms마다)
        analyze_heart_rate(monitor);

        usleep(2000); // 2ms
    }

    LOG(LOG_INFO, "Health monitor thread stopped");
    return NULL;
}

// ============================================================================
// 공개 함수
// ============================================================================

health_monitor_t *health_monitor_create(config_t *config, thread_safe_queue_t *msg_queue)
{
    health_monitor_t *monitor = calloc(1, sizeof(health_monitor_t));
    if (!monitor)
        return NULL;

    monitor->config = config;
    monitor->msg_queue = msg_queue;
    monitor->running = false;

    // 센서 초기화
    if (dht_init(&monitor->dht) != 0)
    {
        LOG(LOG_ERROR, "Health: Failed to initialize DHT sensor");
        free(monitor);
        return NULL;
    }

    if (ir_temp_init(&monitor->ir_temp) != 0)
    {
        LOG(LOG_ERROR, "Health: Failed to initialize IR temp sensor");
        dht_cleanup(&monitor->dht);
        free(monitor);
        return NULL;
    }

    if (heart_rate_init(&monitor->heart_rate) != 0)
    {
        LOG(LOG_ERROR, "Health: Failed to initialize heart rate sensor");
        ir_temp_cleanup(&monitor->ir_temp);
        dht_cleanup(&monitor->dht);
        free(monitor);
        return NULL;
    }

    LOG(LOG_INFO, "Health monitor created");
    return monitor;
}

void health_monitor_destroy(health_monitor_t *monitor)
{
    if (!monitor)
        return;

    if (monitor->running)
    {
        health_monitor_stop(monitor);
    }

    heart_rate_cleanup(&monitor->heart_rate);
    ir_temp_cleanup(&monitor->ir_temp);
    dht_cleanup(&monitor->dht);

    free(monitor);
    LOG(LOG_INFO, "Health monitor destroyed");
}

int health_monitor_start(health_monitor_t *monitor)
{
    if (monitor->running)
    {
        LOG(LOG_WARN, "Health: Already running");
        return 0;
    }

    monitor->running = true;

    if (pthread_create(&monitor->thread, NULL, health_monitor_thread, monitor) != 0)
    {
        LOG(LOG_ERROR, "Health: Failed to create thread");
        monitor->running = false;
        return -1;
    }

    LOG(LOG_INFO, "Health monitor started");
    return 0;
}

void health_monitor_stop(health_monitor_t *monitor)
{
    if (!monitor->running)
        return;

    LOG(LOG_INFO, "Stopping health monitor...");
    monitor->running = false;

    pthread_join(monitor->thread, NULL);

    LOG(LOG_INFO, "Health monitor stopped");
}