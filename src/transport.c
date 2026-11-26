#include "transport.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#include <sys/socket.h>
#include <sys/time.h>

#ifndef AF_BLUETOOTH
#define AF_BLUETOOTH 31
#endif

#define BTPROTO_RFCOMM 3

/* Linux UAPI layout, no bluez headers needed */
struct sockaddr_rc {
    sa_family_t rc_family;
    uint8_t rc_bdaddr[6];
    uint8_t rc_channel;
};

static int name_matches(const char *name)
{
    return strncmp(name, "ttyUSB", 6) == 0 || strncmp(name, "ttyACM", 6) == 0;
}

int serial_autodetect(char *path, size_t pathsz, char *err, size_t errsz)
{
    DIR *d = opendir("/dev");
    if (!d) {
        snprintf(err, errsz, "cannot open /dev: %s", strerror(errno));
        return -1;
    }
    char found[8][300];
    int count = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!name_matches(de->d_name))
            continue;
        if (count < 8)
            snprintf(found[count], sizeof(found[count]), "/dev/%s", de->d_name);
        count++;
    }
    closedir(d);

    if (count == 0) {
        snprintf(err, errsz, "no serial ports detected (use --addr)");
        return -1;
    }
    if (count > 1) {
        snprintf(err, errsz, "multiple serial ports found, pick one with --addr:");
        size_t used = strlen(err);
        for (int i = 0; i < count && i < 8; i++) {
            int n = snprintf(err + used, errsz - used, "\n- %s", found[i]);
            if (n < 0 || (size_t)n >= errsz - used)
                break;
            used += (size_t)n;
        }
        return -1;
    }
    snprintf(path, pathsz, "%s", found[0]);
    return 0;
}

int transport_open_serial(struct transport *t, const char *path, char *err,
                          size_t errsz)
{
    int fd = open(path, O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (fd < 0) {
        snprintf(err, errsz, "cannot open %s: %s", path, strerror(errno));
        return -1;
    }

    struct termios tio;
    if (tcgetattr(fd, &tio) != 0) {
        snprintf(err, errsz, "%s is not a serial port: %s", path, strerror(errno));
        close(fd);
        return -1;
    }
    cfmakeraw(&tio);
    cfsetispeed(&tio, B115200);
    cfsetospeed(&tio, B115200);
    tio.c_cflag |= CLOCAL | CREAD;
    tio.c_cflag &= ~(PARENB | CSTOPB | CSIZE);
    tio.c_cflag |= CS8;
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 5; /* 0.5 s read timeout */
    if (tcsetattr(fd, TCSANOW, &tio) != 0) {
        snprintf(err, errsz, "cannot configure %s: %s", path, strerror(errno));
        close(fd);
        return -1;
    }

    t->fd = fd;
    t->is_bluetooth = 0;
    return 0;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return c - 'a' + 10;
}

static int parse_mac(const char *mac, uint8_t addr[6], char *err, size_t errsz)
{
    if (strlen(mac) != 17) {
        snprintf(err, errsz, "bad Bluetooth MAC address: %s", mac);
        return -1;
    }
    for (int i = 0; i < 6; i++) {
        char hi = mac[i * 3], lo = mac[i * 3 + 1];
        if (!isxdigit((unsigned char)hi) || !isxdigit((unsigned char)lo) ||
            (i < 5 && mac[i * 3 + 2] != ':')) {
            snprintf(err, errsz, "bad Bluetooth MAC address: %s", mac);
            return -1;
        }
        addr[5 - i] = (uint8_t)((hexval(hi) << 4) | hexval(lo));
    }
    return 0;
}

int transport_open_bluetooth(struct transport *t, const char *mac, char *err,
                             size_t errsz)
{
    struct sockaddr_rc sa;
    memset(&sa, 0, sizeof(sa));
    sa.rc_family = AF_BLUETOOTH;
    sa.rc_channel = 1;
    if (parse_mac(mac, sa.rc_bdaddr, err, errsz) != 0)
        return -1;

    int fd = socket(AF_BLUETOOTH, SOCK_STREAM | SOCK_CLOEXEC, BTPROTO_RFCOMM);
    if (fd < 0) {
        snprintf(err, errsz, "cannot create RFCOMM socket: %s", strerror(errno));
        return -1;
    }

    struct timeval tv = {.tv_sec = 0, .tv_usec = 500000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    tv.tv_sec = 10;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        snprintf(err, errsz, "RFCOMM connect to %s failed: %s", mac,
                 strerror(errno));
        close(fd);
        return -1;
    }

    t->fd = fd;
    t->is_bluetooth = 1;
    return 0;
}

void transport_close(struct transport *t)
{
    if (t->fd >= 0) {
        close(t->fd);
        t->fd = -1;
    }
}

int transport_write_all(struct transport *t, const void *buf, size_t len)
{
    const uint8_t *p = buf;
    while (len > 0) {
        ssize_t n = write(t->fd, p, len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

ssize_t transport_read(struct transport *t, void *buf, size_t len)
{
    for (;;) {
        ssize_t n = read(t->fd, buf, len);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return 0;
        return n;
    }
}

ssize_t transport_console_command(struct transport *t, const char *cmd, int eol,
                                  char *err, size_t errsz)
{
    const char *term;
    size_t termlen;
    switch (eol) {
    case 1:
        term = "\r";
        termlen = 1;
        break;
    case 2:
        term = "\n";
        termlen = 1;
        break;
    case 3:
        term = "";
        termlen = 0;
        break;
    default:
        term = "\r\n";
        termlen = 2;
        break;
    }

    size_t len = strlen(cmd);
    char *line = malloc(len + termlen);
    if (!line) {
        snprintf(err, errsz, "out of memory");
        return -1;
    }
    memcpy(line, cmd, len);
    memcpy(line + len, term, termlen);
    if (transport_write_all(t, line, len + termlen) != 0) {
        snprintf(err, errsz, "transport write failed");
        free(line);
        return -1;
    }
    free(line);

    char buf[512];
    ssize_t total = 0;
    int idle = 0;
    char last = '\n';
    while (idle < 4 && total < 65536) {
        ssize_t n = transport_read(t, buf, sizeof(buf));
        if (n > 0) {
            fwrite(buf, 1, (size_t)n, stdout);
            fflush(stdout);
            last = buf[n - 1];
            total += n;
            idle = 0;
        } else if (n < 0) {
            snprintf(err, errsz, "transport read failed");
            return -1;
        } else {
            idle++;
        }
    }
    if (total > 0 && last != '\n')
        fputc('\n', stdout);
    return total;
}
