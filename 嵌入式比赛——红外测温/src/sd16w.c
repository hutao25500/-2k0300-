#define _GNU_SOURCE
#include "sd16w.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#ifdef __linux__
#include <asm/ioctls.h>
#ifdef TCGETS2
#undef TCGETS2
#endif
#ifdef TCSETS2
#undef TCSETS2
#endif
#define TCGETS2 0x802C542A
#define TCSETS2 0x402C542B
#ifndef BOTHER
#define BOTHER 0010000
#endif
#ifndef CBAUD
#define CBAUD 0010017
#endif
struct termios2_compat {
    unsigned int c_iflag;
    unsigned int c_oflag;
    unsigned int c_cflag;
    unsigned int c_lflag;
    unsigned char c_line;
    unsigned char c_cc[19];
    unsigned int c_ispeed;
    unsigned int c_ospeed;
};
#endif

#define SD16W_HEAD_H 0xAA
#define SD16W_HEAD_L 0x55
#define SD16W_TAIL_H 0x0D
#define SD16W_TAIL_L 0x0A
#define SD16W_CMD_START_STOP 0x00
#define SD16W_CMD_OUTPUT_MODE 0x09
#define SD16W_CMD_GRAY_ROW 0x24
#define SD16W_CMD_TEMP_ROW 0x25
#define SD16W_MAX_PAYLOAD_LEN SD16W_ROW_PAYLOAD_LEN

static uint16_t be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static void put_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static uint16_t crc16_ccitt_false(const uint8_t *data, size_t len) {
    uint16_t crc = 0xFFFF;

    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint16_t)data[i] << 8;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x8000)
                      ? (uint16_t)((crc << 1) ^ 0x1021)
                      : (uint16_t)(crc << 1);
        }
    }

    return crc;
}

static int set_baud(int fd, int baud) {
#ifdef TCGETS2
    struct termios2_compat tio;
    if (ioctl(fd, TCGETS2, &tio) == 0) {
        tio.c_cflag &= ~CBAUD;
        tio.c_cflag |= BOTHER | CS8 | CLOCAL | CREAD;
        tio.c_iflag = 0;
        tio.c_oflag = 0;
        tio.c_lflag = 0;
        tio.c_ispeed = (unsigned int)baud;
        tio.c_ospeed = (unsigned int)baud;
        tio.c_cc[VMIN] = 0;
        tio.c_cc[VTIME] = 1;
        return ioctl(fd, TCSETS2, &tio);
    }
#endif

    struct termios t;
    if (tcgetattr(fd, &t) != 0) return -1;

    cfmakeraw(&t);
    t.c_cflag |= CLOCAL | CREAD | CS8;

    speed_t spd = B115200;

#ifdef B460800
    if (baud == 460800) spd = B460800;
#endif
#ifdef B921600
    if (baud == 921600) spd = B921600;
#endif
#ifdef B1000000
    if (baud == 1000000) spd = B1000000;
#endif
#ifdef B2000000
    if (baud == 2000000) spd = B2000000;
#endif
#ifdef B3000000
    if (baud == 3000000) spd = B3000000;
#endif
#ifdef B4000000
    if (baud == 4000000) spd = B4000000;
#endif

    cfsetispeed(&t, spd);
    cfsetospeed(&t, spd);
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 1;

    return tcsetattr(fd, TCSANOW, &t);
}

static int read_exact_timeout(int fd, uint8_t *buf, size_t len, int timeout_ms) {
    size_t got = 0;

    while (got < len) {
        struct pollfd p = {.fd = fd, .events = POLLIN};
        int pr = poll(&p, 1, timeout_ms);

        if (pr == 0) return -1;
        if (pr < 0) {
            if (errno == EINTR) continue;
            return -2;
        }

        ssize_t r = read(fd, buf + got, len - got);
        if (r > 0) {
            got += (size_t)r;
        } else if (r < 0 && errno != EAGAIN && errno != EINTR) {
            return -2;
        }
    }

    return 0;
}

int sd16w_open(sd16w_t *dev, const char *device, int baud, sd16w_output_t output) {
    memset(dev, 0, sizeof(*dev));

    dev->fd = open(device, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (dev->fd < 0) return -1;

    if (set_baud(dev->fd, baud) != 0) {
        close(dev->fd);
        dev->fd = -1;
        return -2;
    }

    tcflush(dev->fd, TCIOFLUSH);
    dev->output = output;
    dev->expected_row = 0;

    return 0;
}

void sd16w_close(sd16w_t *dev) {
    if (dev && dev->fd >= 0) close(dev->fd);
    if (dev) dev->fd = -1;
}

int sd16w_send_command(sd16w_t *dev, uint8_t cmd, const uint8_t *data, uint16_t len) {
    uint8_t pkt[12 + 321];
    size_t total;

    if (!dev || dev->fd < 0 || (len && !data) || len > 321) return -1;

    pkt[0] = SD16W_HEAD_H;
    pkt[1] = SD16W_HEAD_L;
    pkt[2] = 0x00;
    pkt[3] = cmd;
    put_be16(&pkt[4], len);
    put_be16(&pkt[6], crc16_ccitt_false(pkt, 6));

    if (len) memcpy(&pkt[8], data, len);

    put_be16(&pkt[8 + len], crc16_ccitt_false(pkt, 8u + len));
    pkt[10 + len] = SD16W_TAIL_H;
    pkt[11 + len] = SD16W_TAIL_L;

    total = 12u + len;

    ssize_t w = write(dev->fd, pkt, total);
    tcdrain(dev->fd);

    return (w == (ssize_t)total) ? 0 : -1;
}

int sd16w_set_output(sd16w_t *dev, sd16w_output_t output) {
    uint8_t v = (output == SD16W_OUTPUT_TEMP) ? 0x00 : 0xFF;
    int r = sd16w_send_command(dev, SD16W_CMD_OUTPUT_MODE, &v, 1);

    if (r == 0) dev->output = output;

    return r;
}

int sd16w_start_stream(sd16w_t *dev) {
    uint8_t v = 0x00;
    return sd16w_send_command(dev, SD16W_CMD_START_STOP, &v, 1);
}

int sd16w_read_one_packet(sd16w_t *dev) {
    uint8_t b = 0;
    uint8_t header[8];
    uint8_t rest[SD16W_MAX_PAYLOAD_LEN + 4];
    uint16_t len;
    uint16_t crc1;
    uint16_t crc2;

    if (!dev || dev->fd < 0) return -10;

    do {
        if (read_exact_timeout(dev->fd, &b, 1, 1000) != 0) return -1;
    } while (b != SD16W_HEAD_H);

    if (read_exact_timeout(dev->fd, &b, 1, 1000) != 0) return -2;
    if (b != SD16W_HEAD_L) return -3;

    header[0] = SD16W_HEAD_H;
    header[1] = SD16W_HEAD_L;

    if (read_exact_timeout(dev->fd, &header[2], 6, 1000) != 0) return -4;

    len = be16(&header[4]);
    if (len > SD16W_MAX_PAYLOAD_LEN) return -5;

    if (read_exact_timeout(dev->fd, rest, (size_t)len + 4u, 1000) != 0) return -6;

    if (rest[len + 2u] != SD16W_TAIL_H || rest[len + 3u] != SD16W_TAIL_L) {
        return -7;
    }

    crc1 = be16(&header[6]);
    if (crc1 != 0x0000 && crc1 != crc16_ccitt_false(header, 6)) {
        return -8;
    }

    crc2 = be16(&rest[len]);
    if (crc2 != 0x0000) {
        uint8_t check[8 + SD16W_MAX_PAYLOAD_LEN];

        memcpy(check, header, 8);
        if (len) memcpy(&check[8], rest, len);

        if (crc2 != crc16_ccitt_false(check, 8u + len)) {
            return -9;
        }
    }

    if ((header[3] == SD16W_CMD_GRAY_ROW || header[3] == SD16W_CMD_TEMP_ROW) &&
        len == SD16W_ROW_PAYLOAD_LEN) {
        uint8_t row = rest[0];

        if (row >= SD16W_HEIGHT) return -11;

        if (row == 0) {
            dev->expected_row = 0;
            dev->rows_collected = 0;
            memset(dev->rows_seen, 0, sizeof(dev->rows_seen));
        }

        if (row != dev->expected_row) {
            dev->expected_row = 0;
            dev->rows_collected = 0;
            memset(dev->rows_seen, 0, sizeof(dev->rows_seen));
            return -12;
        }

        for (int x = 0; x < SD16W_WIDTH; ++x) {
            dev->build_frame[row * SD16W_WIDTH + x] =
                (uint16_t)(be16(&rest[1 + x * 2]) & 0x3FFF);
        }

        dev->rows_seen[row] = 1;
        dev->rows_collected++;
        dev->expected_row++;

        if (dev->rows_collected == SD16W_HEIGHT) {
            memcpy(dev->frame, dev->build_frame, sizeof(dev->frame));

            dev->frame_ready = 1;
            dev->frame_id++;

            dev->expected_row = 0;
            dev->rows_collected = 0;
            memset(dev->rows_seen, 0, sizeof(dev->rows_seen));
        }
    }

    return 0;
}

int sd16w_copy_frame(sd16w_t *dev, uint16_t *out, size_t pixels, uint64_t *frame_id) {
    if (!dev || !out || !dev->frame_ready || pixels < SD16W_PIXELS) return -1;

    memcpy(out, dev->frame, SD16W_PIXELS * sizeof(uint16_t));

    if (frame_id) *frame_id = dev->frame_id;

    return 0;
}

float sd16w_raw_to_celsius(uint16_t raw) {
    return (float)raw / 10.0f - 273.0f;
}