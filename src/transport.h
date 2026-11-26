#ifndef NIIM_TRANSPORT_H
#define NIIM_TRANSPORT_H

#include <stddef.h>
#include <sys/types.h>

struct transport {
    int fd;
    int is_bluetooth;
};

/* Finds a single /dev/ttyUSB* or /dev/ttyACM* device. */
int serial_autodetect(char *path, size_t pathsz, char *err, size_t errsz);

int transport_open_serial(struct transport *t, const char *path, char *err,
                          size_t errsz);
int transport_open_bluetooth(struct transport *t, const char *mac, char *err,
                             size_t errsz);
void transport_close(struct transport *t);

/* Returns 0 when everything was written, -1 on error. */
int transport_write_all(struct transport *t, const void *buf, size_t len);

/* Returns number of bytes read, 0 on timeout, -1 on error. */
ssize_t transport_read(struct transport *t, void *buf, size_t len);

/*
 * Sends a line to the printer's USB service console (available while the
 * printer is off, in charge mode) and prints the reply to stdout.
 * eol: 0 = CRLF, 1 = CR, 2 = LF, 3 = no terminator.
 * Returns the number of reply bytes received, or -1 on error.
 */
ssize_t transport_console_command(struct transport *t, const char *cmd, int eol,
                                  char *err, size_t errsz);

#endif
