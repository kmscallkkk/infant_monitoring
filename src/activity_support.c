#include "activity_support.h"
#include <sys/wait.h>

#define DEBOUNCE_MS 300

// ============================================================================
// 내부 함수
// ============================================================================

static void start_music(activity_support_t *support)
{
    if (support->music_playing)
    {
        return;
    }

    char command[512];
    snprintf(command, sizeof(command),
             "aplay -D sysdefault:CARD=%d %s &",
             support->config->audio_card,
             support->config->white_noise_path);

    FILE *pipe = popen(command, "r");
    if (pipe)
    {
        // PID 읽기 시도
        if (fscanf(pipe, "%d", &support->music_pid) != 1)
        {
            support->music_pid = -1;
        }
        pclose(pipe);

        support->music_playing = true;
        LOG(LOG_INFO, "Activity: White noise started");
    }
    else
    {
        LOG(LOG_ERROR, "Activity: Failed to start white noise");
    }
}

static void stop_music(activity_support_t *support)
{
    if (!support->music_playing)
    {
        return;
    }

    // aplay 프로세스 종료
    system("pkill -9 aplay");

    if (support->music_pid > 0)
    {
        kill(support->music_pid, SIGTERM);
        waitpid(support->music_pid, NULL, WNOHANG);
        support->music_pid = -1;
    }

    support->music_playing = false;
    LOG(LOG_INFO, "Activity: White noise stopped");
}

static void *motor_control_thread(void *arg)
{
    activity_support_t *support = (activity_support_t *)arg;

    LOG(LOG_INFO, "Activity: Motor control thread started");

    int positions[] = {700, 1500};
    int current_pos = 1500;
    int target_idx = 0;

    while (support->motor_should_run)
    {
        int target_pos = positions[target_idx];

        // 목표 위치로 부드럽게 이동
        while (current_pos != target_pos && support->motor_should_run)
        {
            if (current_pos < target_pos)
            {
                current_pos += 100;
                if (current_pos > target_pos)
                    current_pos = target_pos;
            }
            else
            {
                current_pos -= 100;
                if (current_pos < target_pos)
                    current_pos = target_pos;
            }

            gpioServo(MOTOR_PIN, current_pos);
            usleep(20000); // 20ms
        }

        // 위치에서 잠시 대기
        usleep(500000); // 500ms

        // 다음 위치로
        target_idx = (target_idx + 1) % 2;
    }

    // 중립 위치로 복귀
    gpioServo(MOTOR_PIN, 1500);

    LOG(LOG_INFO, "Activity: Motor control thread stopped");
    return NULL;
}

static void start_motor(activity_support_t *support)
{
    if (support->motor_active)
    {
        return;
    }

    support->motor_should_run = true;
    support->motor_active = true;

    if (pthread_create(&support->motor_thread, NULL, motor_control_thread, support) != 0)
    {
        LOG(LOG_ERROR, "Activity: Failed to create motor thread");
        support->motor_active = false;
        support->motor_should_run = false;
        return;
    }

    LOG(LOG_INFO, "Activity: Motor started");
}

static void stop_motor(activity_support_t *support)
{
    if (!support->motor_active)
    {
        return;
    }

    LOG(LOG_INFO, "Activity: Stopping motor...");
    support->motor_should_run = false;

    pthread_join(support->motor_thread, NULL);

    support->motor_active = false;
    LOG(LOG_INFO, "Activity: Motor stopped");
}

static void toggle_activity(activity_support_t *support)
{
    if (support->motor_active || support->music_playing)
    {
        // 끄기
        stop_motor(support);
        stop_music(support);

        // 상태 메시지 전송
        system_message_t *msg = malloc(sizeof(system_message_t));
        if (msg)
        {
            msg->type = MSG_STATE_CHANGE;
            msg->state = STATE_SAFE;
            safe_strncpy(msg->message, "활동 지원 종료", sizeof(msg->message));
            msg->timestamp = time(NULL);
            queue_push(support->msg_queue, msg, 1000);
        }
    }
    else
    {
        // 켜기
        start_motor(support);
        start_music(support);

        // 상태 메시지 전송
        system_message_t *msg = malloc(sizeof(system_message_t));
        if (msg)
        {
            msg->type = MSG_STATE_CHANGE;
            msg->state = STATE_SAFE;
            safe_strncpy(msg->message, "활동 지원 시작", sizeof(msg->message));
            msg->timestamp = time(NULL);
            queue_push(support->msg_queue, msg, 1000);
        }
    }
}

// ============================================================================
// 메인 스레드 함수
// ============================================================================

static void *activity_support_thread(void *arg)
{
    activity_support_t *support = (activity_support_t *)arg;

    LOG(LOG_INFO, "Activity support thread started");

    while (support->running)
    {
        int button_state = gpioRead(BUTTON_PIN);

        // 버튼이 눌렸는지 확인 (디바운싱 포함)
        if (button_state == 0 && support->last_button_state == 1)
        {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);

            long elapsed_ms = (now.tv_sec - support->last_button_time.tv_sec) * 1000 +
                              (now.tv_nsec - support->last_button_time.tv_nsec) / 1000000;

            if (elapsed_ms > DEBOUNCE_MS)
            {
                LOG(LOG_INFO, "Activity: Button pressed");
                toggle_activity(support);
                support->last_button_time = now;
            }
        }

        support->last_button_state = button_state;

        usleep(10000); // 10ms
    }

    // 종료 시 모든 활동 정지
    if (support->motor_active)
    {
        stop_motor(support);
    }
    if (support->music_playing)
    {
        stop_music(support);
    }

    LOG(LOG_INFO, "Activity support thread stopped");
    return NULL;
}

// ============================================================================
// 공개 함수
// ============================================================================

activity_support_t *activity_support_create(config_t *config, thread_safe_queue_t *msg_queue)
{
    activity_support_t *support = calloc(1, sizeof(activity_support_t));
    if (!support)
        return NULL;

    support->config = config;
    support->msg_queue = msg_queue;
    support->running = false;
    support->motor_active = false;
    support->music_playing = false;
    support->music_pid = -1;
    support->last_button_state = 1; // HIGH (not pressed)

    clock_gettime(CLOCK_MONOTONIC, &support->last_button_time);

    // GPIO 설정
    gpioSetMode(BUTTON_PIN, PI_INPUT);
    gpioSetPullUpDown(BUTTON_PIN, PI_PUD_UP);
    gpioSetMode(MOTOR_PIN, PI_OUTPUT);

    LOG(LOG_INFO, "Activity support created");
    return support;
}

void activity_support_destroy(activity_support_t *support)
{
    if (!support)
        return;

    if (support->running)
    {
        activity_support_stop(support);
    }

    free(support);
    LOG(LOG_INFO, "Activity support destroyed");
}

int activity_support_start(activity_support_t *support)
{
    if (support->running)
    {
        LOG(LOG_WARN, "Activity: Already running");
        return 0;
    }

    support->running = true;

    if (pthread_create(&support->thread, NULL, activity_support_thread, support) != 0)
    {
        LOG(LOG_ERROR, "Activity: Failed to create thread");
        support->running = false;
        return -1;
    }

    LOG(LOG_INFO, "Activity support started");
    return 0;
}

void activity_support_stop(activity_support_t *support)
{
    if (!support->running)
        return;

    LOG(LOG_INFO, "Stopping activity support...");
    support->running = false;

    pthread_join(support->thread, NULL);

    LOG(LOG_INFO, "Activity support stopped");
}