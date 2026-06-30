#ifndef HTTP_SERVER_H
#define HTTP_SERVER_H
#include <stdint.h>
int http_server_start(int port);
void http_server_set_frame(const uint16_t *frame, uint64_t frame_id, int temp_mode);
#endif
