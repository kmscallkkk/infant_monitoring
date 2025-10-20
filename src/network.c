#include "network.h"
#include <fcntl.h>
#include <poll.h>

// ============================================================================
// 클라이언트 구현
// ============================================================================

network_client_t *network_client_create(const char *server_ip, int port)
{
    network_client_t *client = calloc(1, sizeof(network_client_t));
    if (!client)
        return NULL;

    safe_strncpy(client->server_ip, server_ip, sizeof(client->server_ip));
    client->server_port = port;
    client->sockfd = -1;
    client->connected = false;
    client->should_reconnect = true;
    client->max_reconnect_attempts = 10;
    client->reconnect_delay_ms = 1000;

    pthread_mutex_init(&client->send_mutex, NULL);

    return client;
}

void network_client_destroy(network_client_t *client)
{
    if (!client)
        return;

    client->should_reconnect = false;
    network_client_disconnect(client);
    pthread_mutex_destroy(&client->send_mutex);
    free(client);
}

int network_client_connect(network_client_t *client)
{
    if (client->connected)
    {
        return 0;
    }

    // 소켓 생성
    client->sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (client->sockfd < 0)
    {
        LOG(LOG_ERROR, "Network: Socket creation failed: %s", strerror(errno));
        return -1;
    }

    // Non-blocking 설정
    int flags = fcntl(client->sockfd, F_GETFL, 0);
    fcntl(client->sockfd, F_SETFL, flags | O_NONBLOCK);

    // 서버 주소 설정
    memset(&client->server_addr, 0, sizeof(client->server_addr));
    client->server_addr.sin_family = AF_INET;
    client->server_addr.sin_port = htons(client->server_port);

    if (inet_pton(AF_INET, client->server_ip, &client->server_addr.sin_addr) <= 0)
    {
        LOG(LOG_ERROR, "Network: Invalid server IP address: %s", client->server_ip);
        close(client->sockfd);
        client->sockfd = -1;
        return -1;
    }

    // 연결 시도
    int ret = connect(client->sockfd,
                      (struct sockaddr *)&client->server_addr,
                      sizeof(client->server_addr));

    if (ret < 0 && errno != EINPROGRESS)
    {
        LOG(LOG_ERROR, "Network: Connect failed: %s", strerror(errno));
        close(client->sockfd);
        client->sockfd = -1;
        return -1;
    }

    // 연결 완료 대기 (타임아웃 5초)
    struct pollfd pfd;
    pfd.fd = client->sockfd;
    pfd.events = POLLOUT;

    ret = poll(&pfd, 1, 5000);
    if (ret <= 0)
    {
        LOG(LOG_ERROR, "Network: Connect timeout");
        close(client->sockfd);
        client->sockfd = -1;
        return -1;
    }

    // 연결 상태 확인
    int error = 0;
    socklen_t len = sizeof(error);
    if (getsockopt(client->sockfd, SOL_SOCKET, SO_ERROR, &error, &len) < 0 || error != 0)
    {
        LOG(LOG_ERROR, "Network: Connect failed: %s", strerror(error));
        close(client->sockfd);
        client->sockfd = -1;
        return -1;
    }

    // Blocking 모드로 복구
    flags = fcntl(client->sockfd, F_GETFL, 0);
    fcntl(client->sockfd, F_SETFL, flags & ~O_NONBLOCK);

    // SO_KEEPALIVE 설정
    int keepalive = 1;
    setsockopt(client->sockfd, SOL_SOCKET, SO_KEEPALIVE, &keepalive, sizeof(keepalive));

    // TCP_NODELAY 설정 (Nagle 알고리즘 비활성화)
    int nodelay = 1;
    setsockopt(client->sockfd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));

    client->connected = true;
    client->reconnect_attempts = 0;

    LOG(LOG_INFO, "Network: Connected to %s:%d", client->server_ip, client->server_port);
    return 0;
}

void network_client_disconnect(network_client_t *client)
{
    pthread_mutex_lock(&client->send_mutex);

    if (client->sockfd >= 0)
    {
        shutdown(client->sockfd, SHUT_RDWR);
        close(client->sockfd);
        client->sockfd = -1;
    }

    client->connected = false;

    pthread_mutex_unlock(&client->send_mutex);

    LOG(LOG_INFO, "Network: Disconnected");
}

int network_client_send(network_client_t *client, const void *data, size_t len)
{
    if (!client->connected || client->sockfd < 0)
    {
        LOG(LOG_WARN, "Network: Not connected, cannot send");
        return -1;
    }

    pthread_mutex_lock(&client->send_mutex);

    ssize_t sent = 0;
    ssize_t total_sent = 0;

    while (total_sent < len)
    {
        sent = send(client->sockfd,
                    (char *)data + total_sent,
                    len - total_sent,
                    MSG_NOSIGNAL);

        if (sent < 0)
        {
            if (errno == EINTR)
            {
                continue; // 인터럽트, 재시도
            }

            LOG(LOG_ERROR, "Network: Send failed: %s", strerror(errno));
            client->connected = false;
            pthread_mutex_unlock(&client->send_mutex);
            return -1;
        }

        if (sent == 0)
        {
            LOG(LOG_WARN, "Network: Connection closed by peer");
            client->connected = false;
            pthread_mutex_unlock(&client->send_mutex);
            return -1;
        }

        total_sent += sent;
    }

    pthread_mutex_unlock(&client->send_mutex);
    return 0;
}

int network_client_send_message(network_client_t *client, baby_state_t state, const char *message)
{
    char buffer[512];
    int len = snprintf(buffer, sizeof(buffer), "%d %s", state, message ? message : "");

    if (len < 0 || len >= sizeof(buffer))
    {
        LOG(LOG_ERROR, "Network: Message too long");
        return -1;
    }

    return network_client_send(client, buffer, len);
}

bool network_client_is_connected(network_client_t *client)
{
    return client->connected;
}

void *network_client_reconnect_loop(void *arg)
{
    network_client_t *client = (network_client_t *)arg;

    LOG(LOG_INFO, "Network: Reconnect loop started");

    while (client->should_reconnect)
    {
        if (!client->connected)
        {
            LOG(LOG_INFO, "Network: Attempting to reconnect... (attempt %d/%d)",
                client->reconnect_attempts + 1,
                client->max_reconnect_attempts);

            if (network_client_connect(client) == 0)
            {
                LOG(LOG_INFO, "Network: Reconnected successfully");
                client->reconnect_attempts = 0;
            }
            else
            {
                client->reconnect_attempts++;

                if (client->reconnect_attempts >= client->max_reconnect_attempts)
                {
                    LOG(LOG_ERROR, "Network: Max reconnect attempts reached");
                    // 잠시 대기 후 재시도 카운터 리셋
                    sleep(30);
                    client->reconnect_attempts = 0;
                }
                else
                {
                    // 지수 백오프
                    int delay = client->reconnect_delay_ms * (1 << client->reconnect_attempts);
                    if (delay > 60000)
                        delay = 60000; // 최대 60초

                    usleep(delay * 1000);
                }
            }
        }
        else
        {
            // 연결되어 있으면 1초마다 체크
            sleep(1);
        }
    }

    LOG(LOG_INFO, "Network: Reconnect loop stopped");
    return NULL;
}

// ============================================================================
// 서버 구현
// ============================================================================

network_server_t *network_server_create(int port)
{
    network_server_t *server = calloc(1, sizeof(network_server_t));
    if (!server)
        return NULL;

    server->port = port;
    server->listen_fd = -1;
    server->client_fd = -1;
    server->listening = false;

    pthread_mutex_init(&server->accept_mutex, NULL);

    return server;
}

void network_server_destroy(network_server_t *server)
{
    if (!server)
        return;

    network_server_stop(server);
    pthread_mutex_destroy(&server->accept_mutex);
    free(server);
}

int network_server_start(network_server_t *server)
{
    if (server->listening)
    {
        LOG(LOG_WARN, "Server: Already listening");
        return 0;
    }

    // 소켓 생성
    server->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server->listen_fd < 0)
    {
        LOG(LOG_ERROR, "Server: Socket creation failed: %s", strerror(errno));
        return -1;
    }

    // SO_REUSEADDR 설정
    int opt = 1;
    if (setsockopt(server->listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0)
    {
        LOG(LOG_WARN, "Server: setsockopt SO_REUSEADDR failed");
    }

    // 주소 설정
    memset(&server->server_addr, 0, sizeof(server->server_addr));
    server->server_addr.sin_family = AF_INET;
    server->server_addr.sin_addr.s_addr = INADDR_ANY;
    server->server_addr.sin_port = htons(server->port);

    // 바인드
    if (bind(server->listen_fd,
             (struct sockaddr *)&server->server_addr,
             sizeof(server->server_addr)) < 0)
    {
        LOG(LOG_ERROR, "Server: Bind failed: %s", strerror(errno));
        close(server->listen_fd);
        server->listen_fd = -1;
        return -1;
    }

    // 리슨
    if (listen(server->listen_fd, 5) < 0)
    {
        LOG(LOG_ERROR, "Server: Listen failed: %s", strerror(errno));
        close(server->listen_fd);
        server->listen_fd = -1;
        return -1;
    }

    server->listening = true;
    LOG(LOG_INFO, "Server: Listening on port %d", server->port);

    return 0;
}

void network_server_stop(network_server_t *server)
{
    pthread_mutex_lock(&server->accept_mutex);

    if (server->client_fd >= 0)
    {
        shutdown(server->client_fd, SHUT_RDWR);
        close(server->client_fd);
        server->client_fd = -1;
    }

    if (server->listen_fd >= 0)
    {
        close(server->listen_fd);
        server->listen_fd = -1;
    }

    server->listening = false;

    pthread_mutex_unlock(&server->accept_mutex);

    LOG(LOG_INFO, "Server: Stopped");
}

int network_server_accept(network_server_t *server, int timeout_ms)
{
    if (!server->listening)
    {
        LOG(LOG_ERROR, "Server: Not listening");
        return -1;
    }

    pthread_mutex_lock(&server->accept_mutex);

    // 이미 클라이언트가 연결되어 있으면 닫기
    if (server->client_fd >= 0)
    {
        close(server->client_fd);
        server->client_fd = -1;
    }

    // 타임아웃 설정
    if (timeout_ms >= 0)
    {
        struct pollfd pfd;
        pfd.fd = server->listen_fd;
        pfd.events = POLLIN;

        int ret = poll(&pfd, 1, timeout_ms);
        if (ret <= 0)
        {
            pthread_mutex_unlock(&server->accept_mutex);
            return (ret == 0) ? -2 : -1; // -2: timeout, -1: error
        }
    }

    // Accept
    socklen_t addr_len = sizeof(server->client_addr);
    server->client_fd = accept(server->listen_fd,
                               (struct sockaddr *)&server->client_addr,
                               &addr_len);

    if (server->client_fd < 0)
    {
        LOG(LOG_ERROR, "Server: Accept failed: %s", strerror(errno));
        pthread_mutex_unlock(&server->accept_mutex);
        return -1;
    }

    char client_ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &server->client_addr.sin_addr, client_ip, sizeof(client_ip));

    LOG(LOG_INFO, "Server: Client connected from %s:%d",
        client_ip, ntohs(server->client_addr.sin_port));

    pthread_mutex_unlock(&server->accept_mutex);
    return 0;
}

int network_server_recv(network_server_t *server, void *buffer, size_t len, int timeout_ms)
{
    if (server->client_fd < 0)
    {
        LOG(LOG_ERROR, "Server: No client connected");
        return -1;
    }

    // 타임아웃 설정
    if (timeout_ms >= 0)
    {
        struct pollfd pfd;
        pfd.fd = server->client_fd;
        pfd.events = POLLIN;

        int ret = poll(&pfd, 1, timeout_ms);
        if (ret <= 0)
        {
            return (ret == 0) ? 0 : -1; // 0: timeout, -1: error
        }
    }

    ssize_t received = recv(server->client_fd, buffer, len, 0);

    if (received < 0)
    {
        LOG(LOG_ERROR, "Server: Recv failed: %s", strerror(errno));
        return -1;
    }

    if (received == 0)
    {
        LOG(LOG_INFO, "Server: Client disconnected");
        close(server->client_fd);
        server->client_fd = -1;
        return -1;
    }

    return received;
}