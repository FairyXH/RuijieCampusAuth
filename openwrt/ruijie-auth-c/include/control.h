/*
 * Control socket: a direct port of internal/control (Go).
 *
 * A Unix stream socket at /var/run/ruijie-auth.sock speaks one JSON request
 * per connection ({"command":"auth"}) and replies {"ok":true} or
 * {"ok":false,"error":"..."}.
 */
#ifndef RUIJIE_CONTROL_H
#define RUIJIE_CONTROL_H

#include "logging.h"

#include <pthread.h>

#define CONTROL_DEFAULT_SOCKET "/var/run/ruijie-auth.sock"

typedef struct {
    char commands[8][24];
    int head;
    int tail;
    int count;
    int wake_fd;
    pthread_mutex_t mutex;
} control_queue;

control_queue *control_queue_new(int wake_fd);
void control_queue_free(control_queue *queue);
/* Non-blocking push: returns 1 when queued, 0 when the queue is full. */
int control_queue_push(control_queue *queue, const char *command);
/* Non-blocking pop: returns 1 when a command was dequeued. */
int control_queue_pop(control_queue *queue, char *out, size_t cap);
/* Number of queued commands (used to re-arm the wake pipe). */
int control_queue_pending(control_queue *queue);
/* Re-signals the wake pipe when commands remain queued. */
void control_queue_rearm(control_queue *queue);

typedef struct {
    int listen_fd;
    int stop_fd;
    int stop_write_fd;
    pthread_t thread;
    int running;
    control_queue *queue;
    logger *log;
} control_server;

int control_serve_start(control_server *server, const char *path,
                        control_queue *queue, logger *log);
void control_serve_stop(control_server *server);

/* Ask the daemon to run one command. */
int control_send(const char *path, const char *command, char *err,
                 size_t errcap);

#endif /* RUIJIE_CONTROL_H */
