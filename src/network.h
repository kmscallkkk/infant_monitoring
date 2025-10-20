#ifndef NETWORK_H
#define NETWORK_H

#include "common.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/types.h>
#include <netinet/tcp.h>

// ============================================================================
// 네트워크 컨텍스트
// ============================================================================

typedef struct
{
    int sockfd;
    struct sockaddr_in server_addr;
    pthread_mutex_t send_mutex;
    bool connected;
    bool should_reconnect;
    char server_ip[16];
    int server_port;

    // 재연결 설정
    int reconnect_attempts;
    int max_reconnect_attempts;
    int reconnect_delay_ms;
} network_client_t;

typedef struct
{
    int listen_fd;
    int client_fd;
    struct sockaddr_in server_addr;
    struct sockaddr_in client_addr;
    pthread_mutex_t accept_mutex;
    bool listening;
    int port;
} network_server_t;

// ============================================================================
// 클라이언트 함수
// ============================================================================

network_client_t *network_client_create(const char *server_ip, int port);
void network_client_destroy(network_client_t *client);

int network_client_connect(network_client_t *client);
void network_client_disconnect(network_client_t *client);

int network_client_send(network_client_t *client, const void *data, size_t len);
int network_client_send_message(network_client_t *client, baby_state_t state, const char *message);

bool network_client_is_connected(network_client_t *client);

// 자동 재연결 루프 (별도 스레드에서 실행)
void *network_client_reconnect_loop(void *arg);

// ============================================================================
// 서버 함수
// ============================================================================

network_server_t *network_server_create(int port);
void network_server_destroy(network_server_t *server);

int network_server_start(network_server_t *server);
void network_server_stop(network_server_t *server);

int network_server_accept(network_server_t *server, int timeout_ms);
int network_server_recv(network_server_t *server, void *buffer, size_t len, int timeout_ms);

#endif // NETWORK_H