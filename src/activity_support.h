#ifndef ACTIVITY_SUPPORT_H
#define ACTIVITY_SUPPORT_H

#include "common.h"
#include <pigpio.h>

// GPIO 핀 정의
#define BUTTON_PIN 17
#define MOTOR_PIN 18

typedef struct
{
    config_t *config;
    thread_safe_queue_t *msg_queue;

    volatile bool running;
    pthread_t thread;

    // 상태
    bool motor_active;
    bool music_playing;
    pid_t music_pid;

    // 모터 제어
    pthread_t motor_thread;
    volatile bool motor_should_run;

    // 버튼 디바운싱
    int last_button_state;
    struct timespec last_button_time;

} activity_support_t;

activity_support_t *activity_support_create(config_t *config, thread_safe_queue_t *msg_queue);
void activity_support_destroy(activity_support_t *support);

int activity_support_start(activity_support_t *support);
void activity_support_stop(activity_support_t *support);

#endif // ACTIVITY_SUPPORT_H