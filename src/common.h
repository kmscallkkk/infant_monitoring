#ifndef COMMON_H
#define COMMON_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <errno.h>
#include <time.h>
#include <pthread.h>
#include <signal.h>
#include <unistd.h>
#include <sys/time.h>

// ============================================================================
// 로깅 시스템
// ============================================================================

typedef enum {
    LOG_DEBUG = 0,
    LOG_INFO = 1,
    LOG_WARN = 2,
    LOG_ERROR = 3,
    LOG_CRITICAL = 4
} log_level_t;

extern log_level_t g_log_level;
extern pthread_mutex_t g_log_mutex;

#define LOG(level, ...) do { \
    if (level >= g_log_level) { \
        pthread_mutex_lock(&g_log_mutex); \
        time_t now = time(NULL); \
        char time_buf[64]; \
        strftime(time_buf, sizeof(time_buf), "%Y-%m-%d %H:%M:%S", localtime(&now)); \
        const char* level_str[] = {"DEBUG", "INFO", "WARN", "ERROR", "CRITICAL"}; \
        fprintf(stderr, "[%s] [%s] ", time_buf, level_str[level]); \
        fprintf(stderr, __VA_ARGS__); \
        fprintf(stderr, "\n"); \
        pthread_mutex_unlock(&g_log_mutex); \
    } \
} while(0)

// ============================================================================
// 상태 코드 정의
// ============================================================================

typedef enum {
    STATE_SLEEP = 0,      // 수면 중
    STATE_SAFE = 1,       // 안전
    STATE_CRYING = 2,     // 울음
    STATE_DANGER = 3      // 위험
} baby_state_t;

typedef enum {
    SENSOR_OK = 0,
    SENSOR_ERROR = -1,
    SENSOR_DISCONNECTED = -2,
    SENSOR_INVALID_DATA = -3
} sensor_status_t;

// ============================================================================
// 설정 구조체
// ============================================================================

typedef struct {
    // 서버 설정
    char server_ip[16];
    int server_port;
    int cry_detection_port;
    
    // 센서 임계값
    struct {
        float temp_min;
        float temp_max;
        float humidity_min;
        float humidity_max;
    } environment;
    
    struct {
        float body_temp_min;
        float body_temp_max;
    } body;
    
    struct {
        int sleep_min;
        int normal_min;
        int normal_max;
    } heart_rate;
    
    struct {
        int pressure_threshold;
        float distance_threshold;
    } safety;
    
    // 파일 경로
    char white_noise_path[256];
    char model_path[256];
    
    // 하드웨어 설정
    int audio_card;
    
} config_t;

// ============================================================================
// 스레드 안전 큐 (메시지 전달용)
// ============================================================================

typedef struct queue_node {
    void* data;
    struct queue_node* next;
} queue_node_t;

typedef struct {
    queue_node_t* head;
    queue_node_t* tail;
    int size;
    int max_size;
    pthread_mutex_t mutex;
    pthread_cond_t cond_not_empty;
    pthread_cond_t cond_not_full;
    bool closed;
} thread_safe_queue_t;

// 큐 함수들
thread_safe_queue_t* queue_create(int max_size);
void queue_destroy(thread_safe_queue_t* queue);
bool queue_push(thread_safe_queue_t* queue, void* data, int timeout_ms);
void* queue_pop(thread_safe_queue_t* queue, int timeout_ms);
void queue_close(thread_safe_queue_t* queue);

// ============================================================================
// 메시지 구조체 (스레드 간 통신)
// ============================================================================

typedef enum {
    MSG_SENSOR_DATA,
    MSG_STATE_CHANGE,
    MSG_ALERT,
    MSG_SHUTDOWN
} message_type_t;

typedef struct {
    message_type_t type;
    baby_state_t state;
    char message[256];
    time_t timestamp;
} system_message_t;

// ============================================================================
// 유틸리티 함수
// ============================================================================

// 설정 파일 로드
config_t* config_load(const char* filename);
void config_free(config_t* config);

// 안전한 문자열 복사
void safe_strncpy(char* dest, const char* src, size_t size);

// 타임아웃 계산
struct timespec timespec_add_ms(struct timespec ts, int ms);

// 재연결 유틸리티
typedef struct {
    int retry_count;
    int max_retries;
    int base_delay_ms;
    int max_delay_ms;
} retry_config_t;

int retry_with_backoff(int (*func)(void*), void* arg, retry_config_t* config);

#endif // COMMON_H