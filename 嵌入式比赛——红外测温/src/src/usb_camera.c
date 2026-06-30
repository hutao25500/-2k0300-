#define _GNU_SOURCE
#include "usb_camera.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define USB_CAM_BUFFER_COUNT 3

typedef struct {
    void *start;
    size_t length;
} usb_cam_buffer_t;

typedef struct {
    char dev[128];
    int port;
    int width;
    int height;
} usb_cam_config_t;

typedef struct {
    int fd;
    int width;
    int height;
    uint32_t pixfmt;
    usb_cam_buffer_t *buffers;
    unsigned int nbufs;
} usb_cam_t;

static pthread_mutex_t g_stream_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_stream_active = 0;

static int xioctl(int fd, unsigned long req, void *arg) {
    int r;
    do {
        r = ioctl(fd, req, arg);
    } while (r == -1 && errno == EINTR);
    return r;
}

static int send_all(int fd, const void *buf, size_t len) {
    const char *p = (const char *)buf;

    while (len > 0) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n <= 0) return -1;
        p += n;
        len -= (size_t)n;
    }

    return 0;
}

static void close_usb_camera(usb_cam_t *cam) {
    if (!cam) return;

    if (cam->fd >= 0) {
        enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        xioctl(cam->fd, VIDIOC_STREAMOFF, &type);
    }

    if (cam->buffers) {
        for (unsigned int i = 0; i < cam->nbufs; ++i) {
            if (cam->buffers[i].start && cam->buffers[i].start != MAP_FAILED) {
                munmap(cam->buffers[i].start, cam->buffers[i].length);
            }
        }
        free(cam->buffers);
    }

    if (cam->fd >= 0) {
        close(cam->fd);
    }

    memset(cam, 0, sizeof(*cam));
    cam->fd = -1;
}

static int open_usb_camera(usb_cam_t *cam, const char *dev, int width, int height) {
    memset(cam, 0, sizeof(*cam));
    cam->fd = -1;

    cam->fd = open(dev, O_RDWR | O_NONBLOCK);
    if (cam->fd < 0) {
        perror("open usb camera");
        return -1;
    }

    struct v4l2_capability cap;
    memset(&cap, 0, sizeof(cap));
    if (xioctl(cam->fd, VIDIOC_QUERYCAP, &cap) < 0) {
        perror("VIDIOC_QUERYCAP");
        close_usb_camera(cam);
        return -1;
    }

    fprintf(stderr, "USB camera: %s\n", cap.card);

    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    fmt.fmt.pix.width = (uint32_t)width;
    fmt.fmt.pix.height = (uint32_t)height;
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_MJPEG;
    fmt.fmt.pix.field = V4L2_FIELD_ANY;

    if (xioctl(cam->fd, VIDIOC_S_FMT, &fmt) < 0 ||
        fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_MJPEG) {
        fprintf(stderr, "USB camera does not accept MJPEG %dx%d\n", width, height);
        close_usb_camera(cam);
        return -1;
    }

    cam->width = (int)fmt.fmt.pix.width;
    cam->height = (int)fmt.fmt.pix.height;
    cam->pixfmt = fmt.fmt.pix.pixelformat;

    fprintf(stderr, "USB camera stream on demand: %dx%d MJPEG\n", cam->width, cam->height);

    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof(req));
    req.count = USB_CAM_BUFFER_COUNT;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;

    if (xioctl(cam->fd, VIDIOC_REQBUFS, &req) < 0 || req.count < 2) {
        perror("VIDIOC_REQBUFS");
        close_usb_camera(cam);
        return -1;
    }

    cam->buffers = calloc(req.count, sizeof(usb_cam_buffer_t));
    if (!cam->buffers) {
        close_usb_camera(cam);
        return -1;
    }

    cam->nbufs = req.count;

    for (unsigned int i = 0; i < req.count; ++i) {
        struct v4l2_buffer buf;
        memset(&buf, 0, sizeof(buf));
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;

        if (xioctl(cam->fd, VIDIOC_QUERYBUF, &buf) < 0) {
            perror("VIDIOC_QUERYBUF");
            close_usb_camera(cam);
            return -1;
        }

        cam->buffers[i].length = buf.length;
        cam->buffers[i].start = mmap(NULL,
                                     buf.length,
                                     PROT_READ | PROT_WRITE,
                                     MAP_SHARED,
                                     cam->fd,
                                     buf.m.offset);

        if (cam->buffers[i].start == MAP_FAILED) {
            perror("mmap");
            close_usb_camera(cam);
            return -1;
        }

        if (xioctl(cam->fd, VIDIOC_QBUF, &buf) < 0) {
            perror("VIDIOC_QBUF");
            close_usb_camera(cam);
            return -1;
        }
    }

    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (xioctl(cam->fd, VIDIOC_STREAMON, &type) < 0) {
        perror("VIDIOC_STREAMON");
        close_usb_camera(cam);
        return -1;
    }

    return 0;
}

static int dequeue_frame(usb_cam_t *cam, struct v4l2_buffer *buf) {
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(cam->fd, &fds);

    struct timeval tv;
    tv.tv_sec = 1;
    tv.tv_usec = 0;

    int r = select(cam->fd + 1, &fds, NULL, NULL, &tv);
    if (r <= 0) return -1;

    memset(buf, 0, sizeof(*buf));
    buf->type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf->memory = V4L2_MEMORY_MMAP;

    if (xioctl(cam->fd, VIDIOC_DQBUF, buf) < 0) {
        if (errno == EAGAIN) return -1;
        perror("VIDIOC_DQBUF");
        return -1;
    }

    return 0;
}

static void handle_root(int c, const usb_cam_config_t *cfg) {
    char html[1024];

    snprintf(html,
             sizeof(html),
             "HTTP/1.1 200 OK\r\n"
             "Content-Type: text/html; charset=utf-8\r\n"
             "Cache-Control: no-store\r\n\r\n"
             "<!doctype html>"
             "<meta charset='utf-8'>"
             "<meta name='viewport' content='width=device-width,initial-scale=1'>"
             "<title>USB Camera Viewer</title>"
             "<style>"
             "body{font-family:sans-serif;margin:20px;background:#111;color:#eee}"
             "img{width:min(95vw,960px);border:1px solid #555}"
             ".row{margin:10px 0}"
             "</style>"
             "<h2>USB Camera Viewer</h2>"
             "<div class='row'>on-demand %dx%d MJPEG</div>"
             "<img src='/stream'>",
             cfg->width,
             cfg->height);

    send_all(c, html, strlen(html));
}

static int try_enter_stream(void) {
    int ok = 0;

    pthread_mutex_lock(&g_stream_lock);
    if (!g_stream_active) {
        g_stream_active = 1;
        ok = 1;
    }
    pthread_mutex_unlock(&g_stream_lock);

    return ok;
}

static void leave_stream(void) {
    pthread_mutex_lock(&g_stream_lock);
    g_stream_active = 0;
    pthread_mutex_unlock(&g_stream_lock);
}

static void handle_stream(int c, const usb_cam_config_t *cfg) {
    if (!try_enter_stream()) {
        const char *busy =
            "HTTP/1.1 503 Busy\r\n"
            "Content-Type: text/plain; charset=utf-8\r\n"
            "Cache-Control: no-store\r\n\r\n"
            "USB camera stream is already active.\n";
        send_all(c, busy, strlen(busy));
        return;
    }

    usb_cam_t cam;
    if (open_usb_camera(&cam, cfg->dev, cfg->width, cfg->height) != 0) {
        const char *err =
            "HTTP/1.1 500 Internal Server Error\r\n"
            "Content-Type: text/plain; charset=utf-8\r\n"
            "Cache-Control: no-store\r\n\r\n"
            "open usb camera failed\n";
        send_all(c, err, strlen(err));
        leave_stream();
        return;
    }

    const char *hdr =
        "HTTP/1.1 200 OK\r\n"
        "Cache-Control: no-store\r\n"
        "Pragma: no-cache\r\n"
        "Connection: close\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n\r\n";

    if (send_all(c, hdr, strlen(hdr)) != 0) {
        close_usb_camera(&cam);
        leave_stream();
        return;
    }

    while (1) {
        struct v4l2_buffer buf;
        if (dequeue_frame(&cam, &buf) != 0) {
            continue;
        }

        char part[256];
        int n = snprintf(part,
                         sizeof(part),
                         "--frame\r\n"
                         "Content-Type: image/jpeg\r\n"
                         "Content-Length: %u\r\n\r\n",
                         buf.bytesused);

        int send_failed =
            send_all(c, part, (size_t)n) != 0 ||
            send_all(c, cam.buffers[buf.index].start, buf.bytesused) != 0 ||
            send_all(c, "\r\n", 2) != 0;

        xioctl(cam.fd, VIDIOC_QBUF, &buf);

        if (send_failed) {
            break;
        }

        usleep(1000);
    }

    close_usb_camera(&cam);
    leave_stream();
    fprintf(stderr, "USB camera stream closed\n");
}

static void *usb_camera_thread(void *arg) {
    usb_cam_config_t *cfg = (usb_cam_config_t *)arg;

    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) {
        perror("usb camera socket");
        free(cfg);
        return NULL;
    }

    int opt = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = INADDR_ANY;
    a.sin_port = htons((uint16_t)cfg->port);

    if (bind(s, (struct sockaddr *)&a, sizeof(a)) < 0) {
        perror("usb camera bind");
        close(s);
        free(cfg);
        return NULL;
    }

    if (listen(s, 4) < 0) {
        perror("usb camera listen");
        close(s);
        free(cfg);
        return NULL;
    }

    fprintf(stderr,
            "USB camera viewer on demand: http://<board-ip>:%d/ dev=%s size=%dx%d\n",
            cfg->port,
            cfg->dev,
            cfg->width,
            cfg->height);

    for (;;) {
        int c = accept(s, NULL, NULL);
        if (c < 0) continue;

        char req[512];
        ssize_t r = recv(c, req, sizeof(req) - 1, 0);
        if (r <= 0) {
            close(c);
            continue;
        }

        req[r] = 0;

        if (strncmp(req, "GET /stream", 11) == 0) {
            handle_stream(c, cfg);
        } else {
            handle_root(c, cfg);
        }

        close(c);
    }

    close(s);
    free(cfg);
    return NULL;
}

int usb_camera_server_start(const char *dev, int port, int width, int height) {
    pthread_t th;
    usb_cam_config_t *cfg = calloc(1, sizeof(*cfg));
    if (!cfg) return -1;

    snprintf(cfg->dev, sizeof(cfg->dev), "%s", dev ? dev : "/dev/video0");
    cfg->port = port;
    cfg->width = width;
    cfg->height = height;

    if (pthread_create(&th, NULL, usb_camera_thread, cfg) != 0) {
        free(cfg);
        return -1;
    }

    pthread_detach(th);
    return 0;
}