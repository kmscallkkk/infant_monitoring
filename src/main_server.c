#include "common.h"
#include "network.h"
#include <pigpio.h>

// GPIO 핀 정의
#define BLUE_LED 4
#define GREEN_LED 17
#define YELLOW_LED 27
#define RED_LED 22
#define MOTOR 26
#define BUTTON 20

// ============================================================================
// 서버 시스템 구조체
// ============================================================================

typedef struct
{
    config_t *config;
    network_server_t *network;

    // 현재 상태
    baby_state_t current_state;
    char current_message[256];
    time_t last_update;

    // 버튼 상태
    int last_button_state;
    bool alert_acknowledged;

    // 스레드
    pthread_t button_thread;
    pthread_t led_thread;
    pthread_t status_writer_thread;

    volatile bool running;

} server_system_t;

static server_system_t *g_server = NULL;

// ============================================================================
// GPIO 제어
// ============================================================================

static void turn_off_all_leds(void)
{
    gpioWrite(BLUE_LED, 0);
    gpioWrite(GREEN_LED, 0);
    gpioWrite(YELLOW_LED, 0);
    gpioWrite(RED_LED, 0);
    gpioWrite(MOTOR, 0);
}

static void set_state_leds(baby_state_t state, bool alert_ack)
{
    turn_off_all_leds();

    switch (state)
    {
    case STATE_SLEEP:
        gpioWrite(BLUE_LED, 1);
        break;

    case STATE_SAFE:
        gpioWrite(GREEN_LED, 1);
        break;

    case STATE_CRYING:
        if (!alert_ack)
        {
            gpioWrite(YELLOW_LED, 1);
        }
        else
        {
            gpioWrite(GREEN_LED, 1);
        }
        break;

    case STATE_DANGER:
        if (!alert_ack)
        {
            gpioWrite(RED_LED, 1);
        }
        else
        {
            gpioWrite(GREEN_LED, 1);
        }
        break;
    }
}

static void vibrate_motor(int duration_ms, int pattern)
{
    // pattern: 0=continuous, 1=slow pulse, 2=fast pulse

    if (pattern == 0)
    {
        gpioWrite(MOTOR, 1);
        usleep(duration_ms * 1000);
        gpioWrite(MOTOR, 0);
    }
    else
    {
        int pulse_ms = (pattern == 1) ? 500 : 200;
        int iterations = duration_ms / (pulse_ms * 2);

        for (int i = 0; i < iterations && g_server->running; i++)
        {
            gpioWrite(MOTOR, 1);
            usleep(pulse_ms * 1000);
            gpioWrite(MOTOR, 0);
            usleep(pulse_ms * 1000);
        }
    }
}

// ============================================================================
// 상태 파일 작성
// ============================================================================

static void write_status_file(server_system_t *server)
{
    FILE *fp = fopen("baby_status.txt", "w");
    if (!fp)
    {
        LOG(LOG_ERROR, "Failed to open status file");
        return;
    }

    // 현재 시간
    char time_buf[64];
    struct tm *tm_info = localtime(&server->last_update);
    strftime(time_buf, sizeof(time_buf), "%H:%M:%S", tm_info);

    // 상태 문자열
    const char *state_str[] = {
        "수면 중",
        "안전",
        "울고 있음",
        "위험"};

    fprintf(fp, "측정 시간: %s (새로고침하여 업데이트)\n", time_buf);
    fprintf(fp, "아기 상태: %s\n", state_str[server->current_state]);

    if (strlen(server->current_message) > 0)
    {
        fprintf(fp, "상세 정보: %s\n", server->current_message);
    }

    fprintf(fp, "\n");

    fclose(fp);
}

static void *status_writer_thread_func(void *arg)
{
    server_system_t *server = (server_system_t *)arg;

    while (server->running)
    {
        write_status_file(server);
        sleep(1);
    }

    return NULL;
}

// ============================================================================
// 버튼 처리 스레드
// ============================================================================

static void *button_thread_func(void *arg)
{
    server_system_t *server = (server_system_t *)arg;

    LOG(LOG_INFO, "Button thread started");

    while (server->running)
    {
        int button_state = gpioRead(BUTTON);

        // 버튼 눌림 감지 (디바운싱)
        if (button_state == 0 && server->last_button_state == 1)
        {
            LOG(LOG_INFO, "Button pressed - acknowledging alert");

            server->alert_acknowledged = true;
            set_state_leds(server->current_state, true);
            gpioWrite(MOTOR, 0);

            usleep(300000); // 디바운싱
        }

        server->last_button_state = button_state;
        usleep(10000); // 10ms
    }

    LOG(LOG_INFO, "Button thread stopped");
    return NULL;
}

// ============================================================================
// LED/모터 제어 스레드
// ============================================================================

static void *led_thread_func(void *arg)
{
    server_system_t *server = (server_system_t *)arg;

    LOG(LOG_INFO, "LED control thread started");

    while (server->running)
    {
        if (!server->alert_acknowledged)
        {
            if (server->current_state == STATE_CRYING)
            {
                // 노란 LED + 느린 진동
                vibrate_motor(200, 1);
            }
            else if (server->current_state == STATE_DANGER)
            {
                // 빨간 LED + 빠른 진동
                vibrate_motor(500, 2);
            }
        }

        usleep(100000); // 100ms
    }

    LOG(LOG_INFO, "LED control thread stopped");
    return NULL;
}

// ============================================================================
// 메시지 수신 및 처리
// ============================================================================

static void handle_client_message(server_system_t *server, const char *message)
{
    int state_code;
    char msg_text[256] = {0};

    // 메시지 파싱 "state message"
    if (sscanf(message, "%d %255[^\n]", &state_code, msg_text) < 1)
    {
        LOG(LOG_WARN, "Invalid message format: %s", message);
        return;
    }

    baby_state_t new_state = (baby_state_t)state_code;

    // 상태 변경 확인
    if (new_state != server->current_state)
    {
        LOG(LOG_INFO, "State changed: %d -> %d", server->current_state, new_state);

        server->current_state = new_state;
        server->alert_acknowledged = false; // 새 알림은 확인 필요
    }

    // 메시지 업데이트
    if (strlen(msg_text) > 0)
    {
        safe_strncpy(server->current_message, msg_text, sizeof(server->current_message));
    }
    else
    {
        server->current_message[0] = '\0';
    }

    server->last_update = time(NULL);

    // LED 상태 업데이트
    set_state_leds(server->current_state, server->alert_acknowledged);

    LOG(LOG_INFO, "Message: [%d] %s", state_code, msg_text);
}

// ============================================================================
// 시그널 핸들러
// ============================================================================

static void signal_handler(int signum)
{
    if (g_server)
    {
        LOG(LOG_INFO, "Received signal %d, shutting down", signum);
        g_server->running = false;
    }
}

// ============================================================================
// 시스템 초기화 및 종료
// ============================================================================

static server_system_t *server_create(const char *config_file)
{
    server_system_t *server = calloc(1, sizeof(server_system_t));
    if (!server)
        return NULL;

    // 설정 로드
    server->config = config_load(config_file);
    if (!server->config)
    {
        free(server);
        return NULL;
    }

    // pigpio 초기화
    if (gpioInitialise() < 0)
    {
        LOG(LOG_ERROR, "Failed to initialize pigpio");
        config_free(server->config);
        free(server);
        return NULL;
    }

    // GPIO 설정
    gpioSetMode(BLUE_LED, PI_OUTPUT);
    gpioSetMode(GREEN_LED, PI_OUTPUT);
    gpioSetMode(YELLOW_LED, PI_OUTPUT);
    gpioSetMode(RED_LED, PI_OUTPUT);
    gpioSetMode(MOTOR, PI_OUTPUT);
    gpioSetMode(BUTTON, PI_INPUT);
    gpioSetPullUpDown(BUTTON, PI_PUD_UP);

    turn_off_all_leds();

    // 네트워크 서버 생성
    server->network = network_server_create(server->config->server_port);
    if (!server->network)
    {
        LOG(LOG_ERROR, "Failed to create network server");
        gpioTerminate();
        config_free(server->config);
        free(server);
        return NULL;
    }

    server->current_state = STATE_SAFE;
    server->last_button_state = 1;
    server->alert_acknowledged = true;
    server->running = false;

    LOG(LOG_INFO, "Server created successfully");
    return server;
}

static void server_destroy(server_system_t *server)
{
    if (!server)
        return;

    LOG(LOG_INFO, "Destroying server...");

    turn_off_all_leds();

    if (server->network)
    {
        network_server_destroy(server->network);
    }

    gpioTerminate();

    if (server->config)
    {
        config_free(server->config);
    }

    free(server);

    LOG(LOG_INFO, "Server destroyed");
}

static int server_start(server_system_t *server)
{
    LOG(LOG_INFO, "Starting server...");

    // 네트워크 서버 시작
    if (network_server_start(server->network) != 0)
    {
        LOG(LOG_ERROR, "Failed to start network server");
        return -1;
    }

    server->running = true;

    // 버튼 스레드 시작
    if (pthread_create(&server->button_thread, NULL, button_thread_func, server) != 0)
    {
        LOG(LOG_ERROR, "Failed to create button thread");
        server->running = false;
        return -1;
    }

    // LED 제어 스레드 시작
    if (pthread_create(&server->led_thread, NULL, led_thread_func, server) != 0)
    {
        LOG(LOG_ERROR, "Failed to create LED thread");
        server->running = false;
        pthread_join(server->button_thread, NULL);
        return -1;
    }

    // 상태 파일 작성 스레드 시작
    if (pthread_create(&server->status_writer_thread, NULL,
                       status_writer_thread_func, server) != 0)
    {
        LOG(LOG_ERROR, "Failed to create status writer thread");
        server->running = false;
        pthread_join(server->led_thread, NULL);
        pthread_join(server->button_thread, NULL);
        return -1;
    }

    // 초기 상태 파일 작성
    write_status_file(server);

    // 초기 LED 상태
    set_state_leds(STATE_SAFE, true);

    LOG(LOG_INFO, "Server started successfully");
    return 0;
}

static void server_stop(server_system_t *server)
{
    LOG(LOG_INFO, "Stopping server...");

    server->running = false;

    // 스레드 종료 대기
    pthread_join(server->status_writer_thread, NULL);
    pthread_join(server->led_thread, NULL);
    pthread_join(server->button_thread, NULL);

    network_server_stop(server->network);

    LOG(LOG_INFO, "Server stopped");
}

// ============================================================================
// 메인 함수
// ============================================================================

int main(int argc, char *argv[])
{
    const char *config_file = "config.txt";

    if (argc > 1)
    {
        config_file = argv[1];
    }

    printf("==================================================\n");
    printf("  Baby Monitoring System - Server\n");
    printf("==================================================\n\n");

    // 로그 레벨 설정
    g_log_level = LOG_INFO;

    // 서버 생성
    g_server = server_create(config_file);
    if (!g_server)
    {
        fprintf(stderr, "Failed to create server\n");
        return 1;
    }

    // 시그널 핸들러 등록
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    // 서버 시작
    if (server_start(g_server) != 0)
    {
        fprintf(stderr, "Failed to start server\n");
        server_destroy(g_server);
        return 1;
    }

    LOG(LOG_INFO, "Server ready, waiting for client connection...");

    // 메인 루프
    while (g_server->running)
    {
        // 클라이언트 연결 대기
        if (network_server_accept(g_server->network, 1000) == 0)
        {
            LOG(LOG_INFO, "Client connected");

            // 메시지 수신 루프
            char buffer[512];
            while (g_server->running)
            {
                int received = network_server_recv(g_server->network, buffer,
                                                   sizeof(buffer) - 1, 1000);

                if (received > 0)
                {
                    buffer[received] = '\0';
                    handle_client_message(g_server, buffer);
                }
                else if (received < 0)
                {
                    LOG(LOG_INFO, "Client disconnected");
                    break;
                }
            }
        }
    }

    // 종료 처리
    LOG(LOG_INFO, "Shutting down...");

    server_stop(g_server);
    server_destroy(g_server);
    g_server = NULL;

    LOG(LOG_INFO, "Shutdown complete");

    printf("\n==================================================\n");
    printf("  Baby Monitoring System Server Stopped\n");
    printf("==================================================\n");

    return 0;
}