#include "sd16w.h"
#include "http_server.h"
#include "usb_camera.h"

#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static volatile int running = 1;
static sd16w_t cam;
static pthread_mutex_t cam_lock = PTHREAD_MUTEX_INITIALIZER;

static void on_sig(int sig) {
    (void)sig;
    running = 0;
}

static void *capture_thread(void *arg) {
    (void)arg;

    uint16_t copy[SD16W_PIXELS];
    uint64_t last = 0;
    uint64_t id = 0;
    unsigned long err_count = 0;
    unsigned long ok_count = 0;

    while (running) {
        pthread_mutex_lock(&cam_lock);
        int r = sd16w_read_one_packet(&cam);

        if (r == 0) {
            ok_count++;

            if (sd16w_copy_frame(&cam, copy, SD16W_PIXELS, &id) == 0 && id != last) {
                last = id;

                fprintf(stderr,
                        "frame ok: id=%llu ok_packets=%lu\n",
                        (unsigned long long)id,
                        ok_count);

                http_server_set_frame(copy, id, cam.output == SD16W_OUTPUT_TEMP);
            } else if (ok_count % 100 == 0) {
                fprintf(stderr,
                        "packet ok but no full frame yet: rows=%d frame_id=%llu ok_packets=%lu\n",
                        cam.rows_collected,
                        (unsigned long long)cam.frame_id,
                        ok_count);
            }
        } else {
            err_count++;

            if (err_count % 100 == 0) {
                fprintf(stderr,
                        "read packet failed: r=%d rows=%d frame_id=%llu err_count=%lu\n",
                        r,
                        cam.rows_collected,
                        (unsigned long long)cam.frame_id,
                        err_count);
            }
        }

        pthread_mutex_unlock(&cam_lock);

        if (r != 0) {
            usleep(1000);
        }
    }

    return NULL;
}

static void print_usage(const char *prog) {
    fprintf(stderr,
            "Usage: %s "
            "[--dev /dev/ttyUSB0] "
            "[--baud 8000000] "
            "[--port 8080] "
            "[--gray|--temp] "
            "[--usb-cam] "
            "[--usb-dev /dev/video0] "
            "[--usb-port 8090] "
            "[--usb-width 640] "
            "[--usb-height 480]\n",
            prog);
}

int main(int argc, char **argv) {
    const char *dev = "/dev/ttyUSB0";
    int baud = 8000000;
    int port = 8080;
    sd16w_output_t mode = SD16W_OUTPUT_GRAY;

    int usb_cam_enable = 0;
    const char *usb_cam_dev = "/dev/video0";
    int usb_cam_port = 8090;
    int usb_cam_width = 640;
    int usb_cam_height = 480;

    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--dev") && i + 1 < argc) {
            dev = argv[++i];
        } else if (!strcmp(argv[i], "--baud") && i + 1 < argc) {
            baud = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--port") && i + 1 < argc) {
            port = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--temp")) {
            mode = SD16W_OUTPUT_TEMP;
        } else if (!strcmp(argv[i], "--gray")) {
            mode = SD16W_OUTPUT_GRAY;
        } else if (!strcmp(argv[i], "--usb-cam")) {
            usb_cam_enable = 1;
        } else if (!strcmp(argv[i], "--usb-dev") && i + 1 < argc) {
            usb_cam_dev = argv[++i];
        } else if (!strcmp(argv[i], "--usb-port") && i + 1 < argc) {
            usb_cam_port = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--usb-width") && i + 1 < argc) {
            usb_cam_width = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--usb-height") && i + 1 < argc) {
            usb_cam_height = atoi(argv[++i]);
        } else {
            print_usage(argv[0]);
            return 1;
        }
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    fprintf(stderr,
            "opening SD16W: dev=%s baud=%d mode=%s port=%d\n",
            dev,
            baud,
            mode == SD16W_OUTPUT_TEMP ? "temperature" : "gray",
            port);

    int ret = sd16w_open(&cam, dev, baud, mode);
    if (ret != 0) {
        fprintf(stderr, "open %s failed: %d\n", dev, ret);
        return 2;
    }

    fprintf(stderr, "serial opened successfully\n");

    if (sd16w_set_output(&cam, mode) != 0) {
        fprintf(stderr, "warn: set output failed, continue...\n");
    } else {
        fprintf(stderr, "set output ok\n");
    }

    if (sd16w_start_stream(&cam) != 0) {
        fprintf(stderr, "warn: start stream failed, continue reading...\n");
    } else {
        fprintf(stderr, "start stream ok\n");
    }

    if (http_server_start(port) != 0) {
        fprintf(stderr, "http server start failed\n");
        sd16w_close(&cam);
        return 3;
    }

    if (usb_cam_enable) {
        if (usb_camera_server_start(usb_cam_dev,
                                    usb_cam_port,
                                    usb_cam_width,
                                    usb_cam_height) != 0) {
            fprintf(stderr, "warn: usb camera server start failed\n");
        } else {
            fprintf(stderr,
                    "usb camera enabled: dev=%s port=%d size=%dx%d\n",
                    usb_cam_dev,
                    usb_cam_port,
                    usb_cam_width,
                    usb_cam_height);
        }
    }

    pthread_t th;
    if (pthread_create(&th, NULL, capture_thread, NULL) != 0) {
        fprintf(stderr, "capture thread start failed\n");
        sd16w_close(&cam);
        return 4;
    }

    fprintf(stderr,
            "SD16W running: dev=%s baud=%d mode=%s port=%d\n",
            dev,
            baud,
            mode == SD16W_OUTPUT_TEMP ? "temperature" : "gray",
            port);

    if (usb_cam_enable) {
        fprintf(stderr,
                "USB camera running: dev=%s port=%d size=%dx%d\n",
                usb_cam_dev,
                usb_cam_port,
                usb_cam_width,
                usb_cam_height);
    }

    while (running) {
        sleep(1);
    }

    pthread_join(th, NULL);
    sd16w_close(&cam);

    return 0;
}