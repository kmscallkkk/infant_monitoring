#ifndef HEALTH_MONITOR_H
#define HEALTH_MONITOR_H

#include "common.h"
#include "sensors.h"

// ============================================================================
// 건강 모니터링 컨텍스트
// ============================================================================

typedef struct
{
    // 센서 컨텍스트
    dht_context_t dht;
    ir_temp_context_t ir_temp;
    heart_rate_context_t heart_rate;

    // 메시지 큐 (메인으로 알림 전송)
    thread_safe_queue_t *msg_queue;

    // 설정
    config_t *config;

    // 상태
    volatile bool running;
    pthread_t thread;

    // 심박수 분석용
    struct
    {
        int samples[10];
        int sample_count;
        int last_bpm;
        bool sleeping;
    } heart_analysis;

} health_monitor_t;

// ============================================================================
// 함수
// ============================================================================

health_monitor_t *health_monitor_create(config_t *config, thread_safe_queue_t *msg_queue);
void health_monitor_destroy(health_monitor_t *monitor);

int health_monitor_start(health_monitor_t *monitor);
void health_monitor_stop(health_monitor_t *monitor);

#endif // HEALTH_MONITOR_H