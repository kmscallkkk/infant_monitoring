#ifndef SAFETY_MONITOR_H
#define SAFETY_MONITOR_H

#include "common.h"
#include "sensors.h"

typedef struct
{
    // 센서 컨텍스트
    pressure_context_t pressure;
    ultrasonic_context_t ultrasonic;

    // 메시지 큐
    thread_safe_queue_t *msg_queue;

    // 설정
    config_t *config;

    // 상태
    volatile bool running;
    pthread_t thread;

    // 압력 감지 상태
    struct
    {
        int danger_count;
        bool alert_sent;
    } pressure_state;

} safety_monitor_t;

safety_monitor_t *safety_monitor_create(config_t *config, thread_safe_queue_t *msg_queue);
void safety_monitor_destroy(safety_monitor_t *monitor);

int safety_monitor_start(safety_monitor_t *monitor);
void safety_monitor_stop(safety_monitor_t *monitor);

#endif // SAFETY_MONITOR_H