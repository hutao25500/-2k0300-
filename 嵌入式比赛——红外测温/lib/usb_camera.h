#ifndef USB_CAMERA_H
#define USB_CAMERA_H

#ifdef __cplusplus
extern "C" {
#endif

int usb_camera_server_start(const char *dev, int port, int width, int height);

#ifdef __cplusplus
}
#endif

#endif