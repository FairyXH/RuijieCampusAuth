#include "control.h"

#include "json.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static int valid_command(const char *command)
{
    return str_eq(command, "auth") || str_eq(command, "logoff") ||
           str_eq(command, "pause") || str_eq(command, "resume") ||
           str_eq(command, "reload");
}

/* ---- queue --------------------------------------------------------- */

control_queue *control_queue_new(int wake_fd)
{
    control_queue *queue = xcalloc(1, sizeof *queue);

    queue->wake_fd = wake_fd;
    pthread_mutex_init(&queue->mutex, NULL);
    return queue;
}

void control_queue_free(control_queue *queue)
{
    if (!queue)
        return;
    pthread_mutex_destroy(&queue->mutex);
    free(queue);
}

int control_queue_push(control_queue *queue, const char *command)
{
    int ok = 0;

    pthread_mutex_lock(&queue->mutex);
    if (queue->count < 8) {
        snprintf(queue->commands[queue->tail], sizeof queue->commands[0],
                 "%s", command);
        queue->tail = (queue->tail + 1) % 8;
        queue->count++;
        ok = 1;
    }
    pthread_mutex_unlock(&queue->mutex);
    if (ok && queue->wake_fd >= 0) {
        char byte = 1;

        if (write(queue->wake_fd, &byte, 1) < 0) {
            /* The pipe only wakes the loop; a full pipe already has a
             * pending wakeup. */
        }
    }
    return ok;
}

int control_queue_pop(control_queue *queue, char *out, size_t cap)
{
    int ok = 0;

    pthread_mutex_lock(&queue->mutex);
    if (queue->count > 0) {
        snprintf(out, cap, "%s", queue->commands[queue->head]);
        queue->head = (queue->head + 1) % 8;
        queue->count--;
        ok = 1;
    }
    pthread_mutex_unlock(&queue->mutex);
    return ok;
}

/* ---- server -------------------------------------------------------- */

static void set_socket_timeout(int fd)
{
    struct timeval tv;

    tv.tv_sec = 5;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}

static void handle_connection(int fd, control_queue *queue)
{
    char buffer[4096];
    ssize_t got;
    char err[128];
    jval *root;
    char *command = NULL;
    int ok = 0;
    const char *error = NULL;
    sbuf response;

    set_socket_timeout(fd);
    got = recv(fd, buffer, sizeof buffer - 1, 0);
    if (got <= 0) {
        got = 0;
    }
    buffer[got] = '\0';
    root = got > 0 ? json_parse(buffer, (size_t)got, err, sizeof err) : NULL;
    if (!root) {
        error = "请求无效";
    } else if (!json_get_string(root, "command", &command)) {
        error = "未知命令";
    } else if (!valid_command(command)) {
        error = "未知命令";
    } else if (!control_queue_push(queue, command)) {
        error = "守护进程忙";
    } else {
        ok = 1;
    }
    sbuf_init(&response);
    if (ok) {
        sbuf_add(&response, "{\"ok\":true}");
    } else {
        sbuf_add(&response, "{\"ok\":false,\"error\":");
        json_escape_into(&response, error ? error : "", strlen(error ? error : ""));
        sbuf_add(&response, "}");
    }
    sbuf_addc(&response, '\n');
    {
        size_t sent = 0;

        while (sent < response.len) {
            ssize_t n = send(fd, response.data + sent, response.len - sent,
                             MSG_NOSIGNAL);

            if (n <= 0)
                break;
            sent += (size_t)n;
        }
    }
    sbuf_free(&response);
    json_free(root);
    close(fd);
}

static void *serve_thread(void *arg)
{
    control_server *server = arg;

    for (;;) {
        struct pollfd fds[2];
        int ready;

        fds[0].fd = server->listen_fd;
        fds[0].events = POLLIN;
        fds[1].fd = server->stop_fd;
        fds[1].events = POLLIN;
        ready = poll(fds, 2, -1);
        if (ready < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (fds[1].revents & POLLIN)
            break;
        if (fds[0].revents & POLLIN) {
            int client = accept(server->listen_fd, NULL, NULL);

            if (client < 0) {
                if (errno == EINTR || errno == ECONNABORTED)
                    continue;
                if (errno == EMFILE || errno == ENFILE)
                    continue;
                break;
            }
            handle_connection(client, server->queue);
        }
    }
    return NULL;
}

int control_serve_start(control_server *server, const char *path,
                        control_queue *queue, logger *log)
{
    struct sockaddr_un address;
    int pipefd[2];

    memset(server, 0, sizeof *server);
    server->listen_fd = -1;
    server->stop_fd = -1;
    server->queue = queue;
    server->log = log;
    if (pipe(pipefd) != 0)
        return -1;
    server->stop_fd = pipefd[0];
    if (mkdir_parents(path, 0755) != 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }
    server->listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (server->listen_fd < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }
    memset(&address, 0, sizeof address);
    address.sun_family = AF_UNIX;
    snprintf(address.sun_path, sizeof address.sun_path, "%s", path);
    unlink(path);
    if (bind(server->listen_fd, (struct sockaddr *)&address,
             sizeof address) != 0 ||
        chmod(path, 0600) != 0 || listen(server->listen_fd, 16) != 0) {
        close(server->listen_fd);
        server->listen_fd = -1;
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }
    server->stop_write_fd = pipefd[1];
    if (pthread_create(&server->thread, NULL, serve_thread, server) != 0) {
        close(server->listen_fd);
        server->listen_fd = -1;
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }
    server->running = 1;
    return 0;
}

void control_serve_stop(control_server *server)
{
    if (!server->running)
        return;
    {
        char byte = 1;

        if (write(server->stop_write_fd, &byte, 1) < 0) {
            /* already stopping */
        }
    }
    pthread_join(server->thread, NULL);
    close(server->stop_write_fd);
    close(server->stop_fd);
    if (server->listen_fd >= 0)
        close(server->listen_fd);
    server->listen_fd = -1;
    server->running = 0;
}

/* ---- client -------------------------------------------------------- */

static int errno_text(int code, char *out, size_t cap)
{
    snprintf(out, cap, "%s", go_errno_text(code));
    return 1;
}

int control_send(const char *path, const char *command, char *err,
                 size_t errcap)
{
    struct sockaddr_un address;
    int fd;
    int flags;
    sbuf request;
    struct pollfd pfd;
    int ready;
    socklen_t length;
    int code;

    if (!valid_command(command)) {
        set_error(err, errcap, "未知命令: %s", command);
        return -1;
    }
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        set_error(err, errcap, "守护进程未运行: socket: %s", go_errno_text(errno));
        return -1;
    }
    memset(&address, 0, sizeof address);
    address.sun_family = AF_UNIX;
    snprintf(address.sun_path, sizeof address.sun_path, "%s",
             path ? path : CONTROL_DEFAULT_SOCKET);
    flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    if (connect(fd, (struct sockaddr *)&address, sizeof address) != 0 &&
        errno != EINPROGRESS && errno != EAGAIN) {
        char text[64];

        errno_text(errno, text, sizeof text);
        set_error(err, errcap, "守护进程未运行: dial unix %s: connect: %s",
                  address.sun_path, text);
        close(fd);
        return -1;
    }
    pfd.fd = fd;
    pfd.events = POLLOUT;
    ready = poll(&pfd, 1, 3000);
    if (ready <= 0) {
        set_error(err, errcap,
                  "守护进程未运行: dial unix %s: i/o timeout",
                  address.sun_path);
        close(fd);
        return -1;
    }
    length = sizeof code;
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &code, &length) != 0)
        code = errno;
    if (code != 0) {
        char text[64];

        errno_text(code, text, sizeof text);
        set_error(err, errcap, "守护进程未运行: dial unix %s: connect: %s",
                  address.sun_path, text);
        close(fd);
        return -1;
    }
    fcntl(fd, F_SETFL, flags);
    set_socket_timeout(fd);

    sbuf_init(&request);
    sbuf_add(&request, "{\"command\":");
    json_escape_into(&request, command, strlen(command));
    sbuf_add(&request, "}\n");
    if (send(fd, request.data, request.len, MSG_NOSIGNAL) !=
        (ssize_t)request.len) {
        set_error(err, errcap, "写入控制套接字失败: %s", go_errno_text(errno));
        sbuf_free(&request);
        close(fd);
        return -1;
    }
    sbuf_free(&request);

    {
        char buffer[4096];
        ssize_t got;
        char parse_err[128];
        jval *root;
        int ok = 0;
        char *message = NULL;

        got = recv(fd, buffer, sizeof buffer - 1, 0);
        close(fd);
        if (got <= 0) {
            set_error(err, errcap, "读取控制套接字响应失败: %s", go_errno_text(errno));
            return -1;
        }
        buffer[got] = '\0';
        root = json_parse(buffer, (size_t)got, parse_err, sizeof parse_err);
        if (!root) {
            set_error(err, errcap, "解析控制响应失败: %s", parse_err);
            return -1;
        }
        if (json_get_bool(root, "ok", &ok) && ok) {
            json_free(root);
            return 0;
        }
        if (json_get_string(root, "error", &message) && message && *message)
            set_error(err, errcap, "%s", message);
        else
            set_error(err, errcap, "命令被拒绝");
        json_free(root);
        return -1;
    }
}

int control_queue_pending(control_queue *queue)
{
    int count;

    if (!queue)
        return 0;
    pthread_mutex_lock(&queue->mutex);
    count = queue->count;
    pthread_mutex_unlock(&queue->mutex);
    return count;
}

void control_queue_rearm(control_queue *queue)
{
    char byte = 1;

    if (!queue)
        return;
    if (queue->wake_fd >= 0 && control_queue_pending(queue) > 0) {
        if (write(queue->wake_fd, &byte, 1) < 0) {
            /* the pipe already has a pending wakeup */
        }
    }
}
