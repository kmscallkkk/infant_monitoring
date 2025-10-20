#include "sensors.h"
#include <wiringPi.h>
#include <wiringPiI2C.h>
#include <wiringPiSPI.h>

// 파일 상단에 추가
#include <sys/time.h>

// health_monitor.c 에서 누락된 정의
#define DANGER_h 3
#define SAFE_h 1
// GPIO 핀 정의
#define DHT_PIN 4
#define TRIG_PIN 23
#define ECHO_PIN 24
#define I2C_ADDR 0x5a
#define SPI_CHANNEL 0
#define SPI_SPEED 1000000

// ============================================================================
// DHT11 센서
// ============================================================================

int dht_init(dht_context_t *ctx)
{
    if (wiringPiSetupGpio() == -1)
    {
        LOG(LOG_ERROR, "DHT: WiringPi setup failed");
        return -1;
    }

    pinMode(DHT_PIN, OUTPUT);
    digitalWrite(DHT_PIN, HIGH);

    ctx->initialized = true;
    LOG(LOG_INFO, "DHT sensor initialized");
    return 0;
}

void dht_cleanup(dht_context_t *ctx)
{
    ctx->initialized = false;
}

sensor_status_t dht_read(dht_context_t *ctx, dht_data_t *data)
{
    if (!ctx->initialized)
    {
        return SENSOR_DISCONNECTED;
    }

    uint8_t dht_data[5] = {0};
    uint8_t last_state = HIGH;
    uint8_t counter = 0;
    uint8_t j = 0;

    // 시작 신호
    pinMode(DHT_PIN, OUTPUT);
    digitalWrite(DHT_PIN, LOW);
    delay(18);
    digitalWrite(DHT_PIN, HIGH);
    delayMicroseconds(30);
    pinMode(DHT_PIN, INPUT);

    // 데이터 읽기
    for (int i = 0; i < 85 && j < 40; i++)
    {
        counter = 0;
        while (digitalRead(DHT_PIN) == last_state)
        {
            counter++;
            delayMicroseconds(1);
            if (counter == 255)
                break;
        }
        last_state = digitalRead(DHT_PIN);

        if (counter == 255)
            break;

        if ((i >= 4) && (i % 2 == 0))
        {
            dht_data[j / 8] <<= 1;
            if (counter > 50)
            {
                dht_data[j / 8] |= 1;
            }
            j++;
        }
    }

    // 체크섬 검증
    if (j >= 40 &&
        dht_data[4] == ((dht_data[0] + dht_data[1] + dht_data[2] + dht_data[3]) & 0xFF))
    {

        data->humidity = dht_data[0] + dht_data[1] * 0.1;
        data->temperature = dht_data[2] + dht_data[3] * 0.1;
        data->timestamp = time(NULL);
        data->status = SENSOR_OK;

        // 합리적인 범위 체크
        if (data->humidity < 0 || data->humidity > 100 ||
            data->temperature < -40 || data->temperature > 80)
        {
            LOG(LOG_WARN, "DHT: Invalid data range (T=%.1f, H=%.1f)",
                data->temperature, data->humidity);
            return SENSOR_INVALID_DATA;
        }

        return SENSOR_OK;
    }

    LOG(LOG_WARN, "DHT: Checksum failed");
    return SENSOR_ERROR;
}

// ============================================================================
// 적외선 온도 센서
// ============================================================================

int ir_temp_init(ir_temp_context_t *ctx)
{
    pthread_mutex_init(&ctx->mutex, NULL);

    ctx->i2c_fd = wiringPiI2CSetup(I2C_ADDR);
    if (ctx->i2c_fd < 0)
    {
        LOG(LOG_ERROR, "IR Temp: I2C setup failed");
        pthread_mutex_destroy(&ctx->mutex);
        return -1;
    }

    ctx->initialized = true;
    LOG(LOG_INFO, "IR temperature sensor initialized");
    return 0;
}

void ir_temp_cleanup(ir_temp_context_t *ctx)
{
    if (!ctx->initialized)
        return;

    pthread_mutex_lock(&ctx->mutex);

    if (ctx->i2c_fd >= 0)
    {
        close(ctx->i2c_fd);
        ctx->i2c_fd = -1;
    }

    ctx->initialized = false;
    pthread_mutex_unlock(&ctx->mutex);
    pthread_mutex_destroy(&ctx->mutex);
}

sensor_status_t ir_temp_read(ir_temp_context_t *ctx, ir_temp_data_t *data)
{
    if (!ctx->initialized)
    {
        return SENSOR_DISCONNECTED;
    }

    pthread_mutex_lock(&ctx->mutex);

    const int samples = 5;
    float sum = 0;
    int valid_samples = 0;

    for (int i = 0; i < samples; i++)
    {
        if (wiringPiI2CWriteReg8(ctx->i2c_fd, 0x07, 1) == -1)
        {
            LOG(LOG_WARN, "IR Temp: Write failed on sample %d", i);
            usleep(100000);
            continue;
        }

        usleep(5000);

        int raw_temp = wiringPiI2CReadReg16(ctx->i2c_fd, 0x07);
        if (raw_temp < 0)
        {
            LOG(LOG_WARN, "IR Temp: Read failed on sample %d", i);
            usleep(100000);
            continue;
        }

        float temp = (raw_temp * 0.02) - 273.15;

        // 합리적인 범위 체크 (0-50도)
        if (temp >= 0 && temp <= 50)
        {
            sum += temp;
            valid_samples++;
        }

        usleep(100000);
    }

    pthread_mutex_unlock(&ctx->mutex);

    if (valid_samples == 0)
    {
        LOG(LOG_ERROR, "IR Temp: No valid samples");
        return SENSOR_ERROR;
    }

    data->body_temperature = sum / valid_samples;
    data->timestamp = time(NULL);
    data->status = SENSOR_OK;

    // 센서 접촉 확인 (28도 이하면 접촉 안됨)
    if (data->body_temperature < 28)
    {
        LOG(LOG_WARN, "IR Temp: Sensor not in contact (%.1f°C)",
            data->body_temperature);
        return SENSOR_DISCONNECTED;
    }

    return SENSOR_OK;
}

// ============================================================================
// 심박 센서 (MCP3004 ADC 사용)
// ============================================================================

int heart_rate_init(heart_rate_context_t *ctx)
{
    pthread_mutex_init(&ctx->mutex, NULL);

    if (wiringPiSPISetup(SPI_CHANNEL, SPI_SPEED) == -1)
    {
        LOG(LOG_ERROR, "Heart Rate: SPI setup failed");
        pthread_mutex_destroy(&ctx->mutex);
        return -1;
    }

    ctx->spi_fd = SPI_CHANNEL;
    ctx->initialized = true;

    LOG(LOG_INFO, "Heart rate sensor initialized");
    return 0;
}

void heart_rate_cleanup(heart_rate_context_t *ctx)
{
    if (!ctx->initialized)
        return;

    pthread_mutex_lock(&ctx->mutex);
    ctx->initialized = false;
    pthread_mutex_unlock(&ctx->mutex);
    pthread_mutex_destroy(&ctx->mutex);
}

static int read_adc_channel(heart_rate_context_t *ctx, int channel)
{
    unsigned char buffer[3];
    buffer[0] = 1;
    buffer[1] = (8 + channel) << 4;
    buffer[2] = 0;

    pthread_mutex_lock(&ctx->mutex);
    wiringPiSPIDataRW(ctx->spi_fd, buffer, 3);
    pthread_mutex_unlock(&ctx->mutex);

    int result = ((buffer[1] & 3) << 8) + buffer[2];
    return result;
}

sensor_status_t heart_rate_read(heart_rate_context_t *ctx, heart_rate_data_t *data)
{
    if (!ctx->initialized)
    {
        return SENSOR_DISCONNECTED;
    }

    // 이것은 단일 샘플입니다
    // 실제 BPM 계산은 별도의 분석 스레드에서 수행
    int signal = read_adc_channel(ctx, 0);

    // 신호 품질 추정 (간단한 버전)
    data->signal_quality = (signal > 100 && signal < 900) ? 80 : 20;
    data->timestamp = time(NULL);
    data->status = SENSOR_OK;

    return SENSOR_OK;
}

// ============================================================================
// 압력 센서
// ============================================================================

int pressure_init(pressure_context_t *ctx)
{
    pthread_mutex_init(&ctx->mutex, NULL);
    ctx->spi_fd = SPI_CHANNEL; // 심박 센서와 같은 SPI 사용
    ctx->initialized = true;

    LOG(LOG_INFO, "Pressure sensor initialized");
    return 0;
}

void pressure_cleanup(pressure_context_t *ctx)
{
    if (!ctx->initialized)
        return;

    pthread_mutex_lock(&ctx->mutex);
    ctx->initialized = false;
    pthread_mutex_unlock(&ctx->mutex);
    pthread_mutex_destroy(&ctx->mutex);
}

sensor_status_t pressure_read(pressure_context_t *ctx, pressure_data_t *data)
{
    if (!ctx->initialized)
    {
        return SENSOR_DISCONNECTED;
    }

    unsigned char buffer[3];
    buffer[0] = 1;
    buffer[1] = (8 + 1) << 4; // 채널 1
    buffer[2] = 0;

    pthread_mutex_lock(&ctx->mutex);
    wiringPiSPIDataRW(ctx->spi_fd, buffer, 3);
    pthread_mutex_unlock(&ctx->mutex);

    data->pressure = ((buffer[1] & 3) << 8) + buffer[2];
    data->timestamp = time(NULL);
    data->status = SENSOR_OK;

    return SENSOR_OK;
}

// ============================================================================
// 초음파 센서
// ============================================================================

int ultrasonic_init(ultrasonic_context_t *ctx)
{
    pinMode(TRIG_PIN, OUTPUT);
    pinMode(ECHO_PIN, INPUT);

    digitalWrite(TRIG_PIN, LOW);
    delay(100);

    ctx->initialized = true;
    LOG(LOG_INFO, "Ultrasonic sensor initialized");
    return 0;
}

void ultrasonic_cleanup(ultrasonic_context_t *ctx)
{
    ctx->initialized = false;
}

sensor_status_t ultrasonic_read(ultrasonic_context_t *ctx, ultrasonic_data_t *data)
{
    if (!ctx->initialized)
    {
        return SENSOR_DISCONNECTED;
    }

    // 트리거
    digitalWrite(TRIG_PIN, HIGH);
    delayMicroseconds(10);
    digitalWrite(TRIG_PIN, LOW);

    // 에코 대기 (타임아웃 포함)
    int timeout = 30000; // 30ms
    int count = 0;

    while (digitalRead(ECHO_PIN) == LOW && count < timeout)
    {
        delayMicroseconds(1);
        count++;
    }

    if (count >= timeout)
    {
        LOG(LOG_WARN, "Ultrasonic: Echo start timeout");
        return SENSOR_ERROR;
    }

    long start_time = micros();
    count = 0;

    while (digitalRead(ECHO_PIN) == HIGH && count < timeout)
    {
        delayMicroseconds(1);
        count++;
    }

    if (count >= timeout)
    {
        LOG(LOG_WARN, "Ultrasonic: Echo end timeout");
        return SENSOR_ERROR;
    }

    long travel_time = micros() - start_time;

    data->distance_cm = travel_time / 58.0;
    data->timestamp = time(NULL);
    data->status = SENSOR_OK;

    // 합리적인 범위 체크 (2-400cm)
    if (data->distance_cm < 2 || data->distance_cm > 400)
    {
        LOG(LOG_WARN, "Ultrasonic: Invalid distance %.1f cm", data->distance_cm);
        return SENSOR_INVALID_DATA;
    }

    return SENSOR_OK;
}