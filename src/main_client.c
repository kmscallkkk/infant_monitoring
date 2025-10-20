#include "common.h"
#include "network.h"
#include "health_monitor.h"
#include "safety_monitor.h"
#include "activity_support.h"
#include <pigpio.h>
#include <sys/wait.h>

// ============================================================================
// 전역 변수
// ============================================================================

typedef struct
{
    config_t *config;

    // 네트워크
    network_client_t *network;
    pthread_t network_thread;

    // 모니터링 스레드
    health_monitor_t *health;
    safety_monitor_t *safety;
    activity_support_t *activity;

    // 울음 감지 프로세스
    pid_t cry_detector_pid;

    // 메시지 큐
    thread_safe_queue_t *msg_queue;

    // 종료 플래그
    volatile sig_atomic_t should_shutdown;

} baby_monitor_system_t;

static baby_monitor_system_t *g_system = NULL;

// ============================================================================
// 시그널 핸들러
// ============================================================================

static void signal_handler(int signum)
{
    if (g_system)
    {
        LOG(LOG_INFO, "Received signal %d, initiating shutdown", signum);
        g_system->should_shutdown = 1;
    }
}

// ============================================================================
// 울음 감지 프로세스 관리
// ============================================================================

static int start_cry_detector(baby_monitor_system_t *sys)
{
    pid_t pid = fork();

    if (pid < 0)
    {
        LOG(LOG_ERROR, "Failed to fork cry detector process");
        return -1;
    }

    if (pid == 0)
    {
        // 자식 프로세스
        execl("/usr/bin/python3", "python3", "cry_detector.py", NULL);

        // execl 실패 시
        LOG(LOG_ERROR, "Failed to exec cry detector");
        exit(1);
    }

    // 부모 프로세스
    sys->cry_detector_pid = pid;
    LOG(LOG_INFO, "Cry detector started (PID: %d)", pid);

    return 0;
}

static void stop_cry_detector(baby_monitor_system_t *sys)
{
    if (sys->cry_detector_pid <= 0)
        return;

    LOG(LOG_INFO, "Stopping cry detector...");

    // SIGTERM 전송
    kill(sys->cry_detector_pid, SIGTERM);

    // 5초 대기
    int status;
    for (int i = 0; i < 50; i++)
    {
        if (waitpid(sys->cry_detector_pid, &status, WNOHANG) > 0)
        {
            LOG(LOG_INFO, "Cry detector stopped gracefully");
            sys->cry_detector_pid = -1;
            return;
        }
        usleep(100000);
    }

    // 강제 종료
    LOG(LOG_WARN, "Cry detector not responding, forcing shutdown");
    kill(sys->cry_detector_pid, SIGKILL);
    waitpid(sys->cry_detector_pid, &status, 0);
    sys->cry_detector_pid = -1;
}

// ============================================================================
// 메시지 처리
// ============================================================================

static void *message_processor_thread(void *arg)
{
    baby_monitor_system_t *sys = (baby_monitor_system_t *)arg;

    LOG(LOG_INFO, "Message processor started");

    while (!sys->should_shutdown)
    {
        system_message_t *msg = queue_pop(sys->msg_queue, 1000);

        if (!msg)
            continue;

        // 메시지 처리
        switch (msg->type)
        {
        case MSG_ALERT:
        case MSG_STATE_CHANGE:
            // 서버로 전송
            if (network_client_is_connected(sys->network))
            {
                network_client_send_message(sys->network, msg->state, msg->message);
                LOG(LOG_INFO, "Sent to server: [%d] %s", msg->state, msg->message);
            }
            else
            {
                LOG(LOG_WARN, "Not connected, message dropped: %s", msg->message);
            }
            break;

        case MSG_SHUTDOWN:
            LOG(LOG_INFO, "Shutdown message received");
            sys->should_shutdown = 1;
            break;

        default:
            LOG(LOG_WARN, "Unknown message type: %d", msg->type);
            break;
        }

        free(msg);
    }

    LOG(LOG_INFO, "Message processor stopped");
    return NULL;
}

// ============================================================================
// 시스템 초기화 및 종료
// ============================================================================

static baby_monitor_system_t *system_create(const char *config_file)
{
    baby_monitor_system_t *sys = calloc(1, sizeof(baby_monitor_system_t));
    if (!sys)
    {
        LOG(LOG_ERROR, "Failed to allocate system");
        return NULL;
    }

    // 설정 로드
    sys->config = config_load(config_file);
    if (!sys->config)
    {
        LOG(LOG_ERROR, "Failed to load configuration");
        free(sys);
        return NULL;
    }

    // pigpio 초기화
    if (gpioInitialise() < 0)
    {
        LOG(LOG_ERROR, "Failed to initialize pigpio");
        config_free(sys->config);
        free(sys);
        return NULL;
    }

    // 메시지 큐 생성
    sys->msg_queue = queue_create(100);
    if (!sys->msg_queue)
    {
        LOG(LOG_ERROR, "Failed to create message queue");
        gpioTerminate();
        config_free(sys->config);
        free(sys);
        return NULL;
    }

    // 네트워크 클라이언트 생성
    sys->network = network_client_create(
        sys->config->server_ip,
        sys->config->server_port);
    if (!sys->network)
    {
        LOG(LOG_ERROR, "Failed to create network client");
        queue_destroy(sys->msg_queue);
        gpioTerminate();
        config_free(sys->config);
        free(sys);
        return NULL;
    }

    // 건강 모니터 생성
    sys->health = health_monitor_create(sys->config, sys->msg_queue);
    if (!sys->health)
    {
        LOG(LOG_ERROR, "Failed to create health monitor");
        network_client_destroy(sys->network);
        queue_destroy(sys->msg_queue);
        gpioTerminate();
        config_free(sys->config);
        free(sys);
        return NULL;
    }

    // 안전 모니터 생성
    sys->safety = safety_monitor_create(sys->config, sys->msg_queue);
    if (!sys->safety)
    {
        LOG(LOG_ERROR, "Failed to create safety monitor");
        health_monitor_destroy(sys->health);
        network_client_destroy(sys->network);
        queue_destroy(sys->msg_queue);
        gpioTerminate();
        config_free(sys->config);
        free(sys);
        return NULL;
    }

    // 활동 지원 생성
    sys->activity = activity_support_create(sys->config, sys->msg_queue);
    if (!sys->activity)
    {
        LOG(LOG_ERROR, "Failed to create activity support");
        safety_monitor_destroy(sys->safety);
        health_monitor_destroy(sys->health);
        network_client_destroy(sys->network);
        queue_destroy(sys->msg_queue);
        gpioTerminate();
        config_free(sys->config);
        free(sys);
        return NULL;
    }

    sys->cry_detector_pid = -1;
    sys->should_shutdown = 0;

    LOG(LOG_INFO, "System created successfully");
    return sys;
}

static void system_destroy(baby_monitor_system_t *sys)
{
    if (!sys)
        return;

    LOG(LOG_INFO, "Destroying system...");

    // 울음 감지 중지
    if (sys->cry_detector_pid > 0)
    {
        stop_cry_detector(sys);
    }

    // 활동 지원 중지
    if (sys->activity)
    {
        activity_support_destroy(sys->activity);
    }

    // 안전 모니터 중지
    if (sys->safety)
    {
        safety_monitor_destroy(sys->safety);
    }

    // 건강 모니터 중지
    if (sys->health)
    {
        health_monitor_destroy(sys->health);
    }

    // 네트워크 종료
    if (sys->network)
    {
        network_client_destroy(sys->network);
    }

    // 메시지 큐 정리
    if (sys->msg_queue)
    {
        queue_close(sys->msg_queue);

        // 남은 메시지 제거
        system_message_t *msg;
        while ((msg = queue_pop(sys->msg_queue, 0)) != NULL)
        {
            free(msg);
        }

        queue_destroy(sys->msg_queue);
    }

    // pigpio 종료
    gpioTerminate();

    // 설정 해제
    if (sys->config)
    {
        config_free(sys->config);
    }

    free(sys);

    LOG(LOG_INFO, "System destroyed");
}

static int system_start(baby_monitor_system_t *sys)
{
    LOG(LOG_INFO, "Starting system...");

    // 네트워크 재연결 스레드 시작
    if (pthread_create(&sys->network_thread, NULL,
                       network_client_reconnect_loop, sys->network) != 0)
    {
        LOG(LOG_ERROR, "Failed to create network thread");
        return -1;
    }

    // 초기 연결 시도
    network_client_connect(sys->network);

    // 울음 감지 시작
    if (start_cry_detector(sys) != 0)
    {
        LOG(LOG_WARN, "Failed to start cry detector, continuing without it");
    }

    // 건강 모니터 시작
    if (health_monitor_start(sys->health) != 0)
    {
        LOG(LOG_ERROR, "Failed to start health monitor");
        return -1;
    }

    // 안전 모니터 시작
    if (safety_monitor_start(sys->safety) != 0)
    {
        LOG(LOG_ERROR, "Failed to start safety monitor");
        health_monitor_stop(sys->health);
        return -1;
    }

    // 활동 지원 시작
    if (activity_support_start(sys->activity) != 0)
    {
        LOG(LOG_ERROR, "Failed to start activity support");
        safety_monitor_stop(sys->safety);
        health_monitor_stop(sys->health);
        return -1;
    }

    LOG(LOG_INFO, "System started successfully");
    return 0;
}

static void system_stop(baby_monitor_system_t *sys)
{
    LOG(LOG_INFO, "Stopping system...");

    sys->should_shutdown = 1;

    // 스레드 종료 대기는 각 destroy 함수에서 처리

    LOG(LOG_INFO, "System stopped");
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
    printf("  Baby Monitoring System - Client\n");
    printf("==================================================\n\n");

    // 로그 레벨 설정
    g_log_level = LOG_INFO;

    // 시스템 생성
    g_system = system_create(config_file);
    if (!g_system)
    {
        fprintf(stderr, "Failed to create system\n");
        return 1;
    }

    // 시그널 핸들러 등록
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    // 시스템 시작
    if (system_start(g_system) != 0)
    {
        fprintf(stderr, "Failed to start system\n");
        system_destroy(g_system);
        return 1;
    }

    // 메시지 프로세서 스레드 시작
    pthread_t msg_thread;
    pthread_create(&msg_thread, NULL, message_processor_thread, g_system);

    // 메인 루프 (상태 모니터링)
    LOG(LOG_INFO, "System running... Press Ctrl+C to stop");

    time_t last_status = time(NULL);

    while (!g_system->should_shutdown)
    {
        sleep(1);

        // 주기적 상태 출력 (60초마다)
        time_t now = time(NULL);
        if (now - last_status >= 60)
        {
            LOG(LOG_INFO, "Status: Health=%s, Safety=%s, Activity=%s, Network=%s",
                g_system->health->running ? "OK" : "STOPPED",
                g_system->safety->running ? "OK" : "STOPPED",
                g_system->activity->running ? "OK" : "STOPPED",
                network_client_is_connected(g_system->network) ? "CONNECTED" : "DISCONNECTED");
            last_status = now;
        }

        // 울음 감지 프로세스 체크
        if (g_system->cry_detector_pid > 0)
        {
            int status;
            pid_t result = waitpid(g_system->cry_detector_pid, &status, WNOHANG);
            if (result > 0)
            {
                LOG(LOG_WARN, "Cry detector process exited, restarting...");
                g_system->cry_detector_pid = -1;
                sleep(2);
                start_cry_detector(g_system);
            }
        }
    }

    // 종료 처리
    LOG(LOG_INFO, "Shutting down...");

    system_stop(g_system);

    // 메시지 프로세서 종료
    pthread_join(msg_thread, NULL);

    // 네트워크 스레드 종료
    g_system->network->should_reconnect = false;
    pthread_join(g_system->network_thread, NULL);

    // 시스템 정리
    system_destroy(g_system);
    g_system = NULL;

    LOG(LOG_INFO, "Shutdown complete");

    printf("\n==================================================\n");
    printf("  Baby Monitoring System Stopped\n");
    printf("==================================================\n");

    return 0;
}