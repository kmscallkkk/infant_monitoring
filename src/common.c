#include "common.h"
#include <math.h>

// 전역 로그 레벨 및 뮤텍스
log_level_t g_log_level = LOG_INFO;
pthread_mutex_t g_log_mutex = PTHREAD_MUTEX_INITIALIZER;

// ============================================================================
// 큐 구현
// ============================================================================

thread_safe_queue_t *queue_create(int max_size)
{
    thread_safe_queue_t *queue = calloc(1, sizeof(thread_safe_queue_t));
    if (!queue)
        return NULL;

    queue->max_size = max_size;
    pthread_mutex_init(&queue->mutex, NULL);
    pthread_cond_init(&queue->cond_not_empty, NULL);
    pthread_cond_init(&queue->cond_not_full, NULL);

    return queue;
}

void queue_destroy(thread_safe_queue_t *queue)
{
    if (!queue)
        return;

    pthread_mutex_lock(&queue->mutex);

    queue_node_t *node = queue->head;
    while (node)
    {
        queue_node_t *next = node->next;
        free(node->data);
        free(node);
        node = next;
    }

    pthread_mutex_unlock(&queue->mutex);

    pthread_mutex_destroy(&queue->mutex);
    pthread_cond_destroy(&queue->cond_not_empty);
    pthread_cond_destroy(&queue->cond_not_full);

    free(queue);
}

bool queue_push(thread_safe_queue_t *queue, void *data, int timeout_ms)
{
    pthread_mutex_lock(&queue->mutex);

    if (queue->closed)
    {
        pthread_mutex_unlock(&queue->mutex);
        return false;
    }

    // 큐가 가득 찬 경우 대기
    if (timeout_ms >= 0)
    {
        struct timespec ts = timespec_add_ms((struct timespec){0}, timeout_ms);
        while (queue->size >= queue->max_size && !queue->closed)
        {
            if (pthread_cond_timedwait(&queue->cond_not_full, &queue->mutex, &ts) != 0)
            {
                pthread_mutex_unlock(&queue->mutex);
                return false;
            }
        }
    }

    if (queue->closed)
    {
        pthread_mutex_unlock(&queue->mutex);
        return false;
    }

    queue_node_t *node = malloc(sizeof(queue_node_t));
    if (!node)
    {
        pthread_mutex_unlock(&queue->mutex);
        return false;
    }

    node->data = data;
    node->next = NULL;

    if (queue->tail)
    {
        queue->tail->next = node;
    }
    else
    {
        queue->head = node;
    }
    queue->tail = node;
    queue->size++;

    pthread_cond_signal(&queue->cond_not_empty);
    pthread_mutex_unlock(&queue->mutex);

    return true;
}

void *queue_pop(thread_safe_queue_t *queue, int timeout_ms)
{
    pthread_mutex_lock(&queue->mutex);

    if (timeout_ms >= 0)
    {
        struct timespec ts = timespec_add_ms((struct timespec){0}, timeout_ms);
        while (queue->size == 0 && !queue->closed)
        {
            if (pthread_cond_timedwait(&queue->cond_not_empty, &queue->mutex, &ts) != 0)
            {
                pthread_mutex_unlock(&queue->mutex);
                return NULL;
            }
        }
    }
    else
    {
        while (queue->size == 0 && !queue->closed)
        {
            pthread_cond_wait(&queue->cond_not_empty, &queue->mutex);
        }
    }

    if (queue->size == 0)
    {
        pthread_mutex_unlock(&queue->mutex);
        return NULL;
    }

    queue_node_t *node = queue->head;
    void *data = node->data;

    queue->head = node->next;
    if (!queue->head)
    {
        queue->tail = NULL;
    }
    queue->size--;

    free(node);

    pthread_cond_signal(&queue->cond_not_full);
    pthread_mutex_unlock(&queue->mutex);

    return data;
}

void queue_close(thread_safe_queue_t *queue)
{
    pthread_mutex_lock(&queue->mutex);
    queue->closed = true;
    pthread_cond_broadcast(&queue->cond_not_empty);
    pthread_cond_broadcast(&queue->cond_not_full);
    pthread_mutex_unlock(&queue->mutex);
}

// ============================================================================
// 설정 파일 로드 (간단한 key=value 형식)
// ============================================================================

config_t *config_load(const char *filename)
{
    config_t *config = calloc(1, sizeof(config_t));
    if (!config)
        return NULL;

    // 기본값 설정
    strcpy(config->server_ip, "192.168.1.2");
    config->server_port = 8081;
    config->cry_detection_port = 8080;

    config->environment.temp_min = 22.0;
    config->environment.temp_max = 24.0;
    config->environment.humidity_min = 50.0;
    config->environment.humidity_max = 60.0;

    config->body.body_temp_min = 36.5;
    config->body.body_temp_max = 38.0;

    config->heart_rate.sleep_min = 60;
    config->heart_rate.normal_min = 100;
    config->heart_rate.normal_max = 160;

    config->safety.pressure_threshold = 900;
    config->safety.distance_threshold = 20.0;

    strcpy(config->white_noise_path, "/home/pi/white_noise.mp3");
    strcpy(config->model_path, "baby_cry_model.keras");

    config->audio_card = 2;

    // 파일이 있으면 읽기
    FILE *fp = fopen(filename, "r");
    if (fp)
    {
        char line[256];
        while (fgets(line, sizeof(line), fp))
        {
            char key[64], value[192];
            if (sscanf(line, "%63[^=]=%191s", key, value) == 2)
            {
                // 간단한 파싱 (실제로는 더 정교하게)
                if (strcmp(key, "server_ip") == 0)
                {
                    safe_strncpy(config->server_ip, value, sizeof(config->server_ip));
                }
                else if (strcmp(key, "server_port") == 0)
                {
                    config->server_port = atoi(value);
                }
                // ... 다른 설정들
            }
        }
        fclose(fp);
        LOG(LOG_INFO, "Configuration loaded from %s", filename);
    }
    else
    {
        LOG(LOG_WARN, "Configuration file not found, using defaults");
    }

    return config;
}

void config_free(config_t *config)
{
    free(config);
}

// ============================================================================
// 유틸리티 함수
// ============================================================================

void safe_strncpy(char *dest, const char *src, size_t size)
{
    if (size == 0)
        return;
    strncpy(dest, src, size - 1);
    dest[size - 1] = '\0';
}

struct timespec timespec_add_ms(struct timespec ts, int ms)
{
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (ms % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000)
    {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000;
    }
    return ts;
}

int retry_with_backoff(int (*func)(void *), void *arg, retry_config_t *config)
{
    int delay = config->base_delay_ms;

    for (int i = 0; i < config->max_retries; i++)
    {
        int result = func(arg);
        if (result == 0)
        {
            return 0;
        }

        LOG(LOG_WARN, "Retry %d/%d failed, waiting %dms",
            i + 1, config->max_retries, delay);

        usleep(delay * 1000);

        delay = delay * 2;
        if (delay > config->max_delay_ms)
        {
            delay = config->max_delay_ms;
        }
    }

    return -1;
}