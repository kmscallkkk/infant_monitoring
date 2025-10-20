#ifndef SENSORS_H
#define SENSORS_H

#include "common.h"

// ============================================================================
// 센서 데이터 구조체
// ============================================================================

typedef struct
{
    float temperature;
    float humidity;
    sensor_status_t status;
    time_t timestamp;
} dht_data_t;

typedef struct
{
    float body_temperature;
    sensor_status_t status;
    time_t timestamp;
} ir_temp_data_t;

typedef struct
{
    int bpm;
    int signal_quality; // 0-100
    sensor_status_t status;
    time_t timestamp;
} heart_rate_data_t;

typedef struct
{
    int pressure;
    sensor_status_t status;
    time_t timestamp;
} pressure_data_t;

typedef struct
{
    float distance_cm;
    sensor_status_t status;
    time_t timestamp;
} ultrasonic_data_t;

// ============================================================================
// 센서 컨텍스트 (각 센서는 독립적인 리소스 보유)
// ============================================================================

typedef struct
{
    pthread_mutex_t mutex;
    int i2c_fd;
    bool initialized;
} ir_temp_context_t;

typedef struct
{
    pthread_mutex_t mutex;
    int spi_fd;
    bool initialized;
} heart_rate_context_t;

typedef struct
{
    pthread_mutex_t mutex;
    int spi_fd;
    bool initialized;
} pressure_context_t;

typedef struct
{
    bool initialized;
} dht_context_t;

typedef struct
{
    bool initialized;
} ultrasonic_context_t;

// ============================================================================
// 센서 초기화/종료 함수
// ============================================================================

int dht_init(dht_context_t *ctx);
void dht_cleanup(dht_context_t *ctx);
sensor_status_t dht_read(dht_context_t *ctx, dht_data_t *data);

int ir_temp_init(ir_temp_context_t *ctx);
void ir_temp_cleanup(ir_temp_context_t *ctx);
sensor_status_t ir_temp_read(ir_temp_context_t *ctx, ir_temp_data_t *data);

int heart_rate_init(heart_rate_context_t *ctx);
void heart_rate_cleanup(heart_rate_context_t *ctx);
sensor_status_t heart_rate_read(heart_rate_context_t *ctx, heart_rate_data_t *data);

int pressure_init(pressure_context_t *ctx);
void pressure_cleanup(pressure_context_t *ctx);
sensor_status_t pressure_read(pressure_context_t *ctx, pressure_data_t *data);

int ultrasonic_init(ultrasonic_context_t *ctx);
void ultrasonic_cleanup(ultrasonic_context_t *ctx);
sensor_status_t ultrasonic_read(ultrasonic_context_t *ctx, ultrasonic_data_t *data);

#endif // SENSORS_H