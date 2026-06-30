#ifndef SD16W_H
#define SD16W_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SD16W_WIDTH 160
#define SD16W_HEIGHT 120
#define SD16W_PIXELS (SD16W_WIDTH * SD16W_HEIGHT)
#define SD16W_ROW_PAYLOAD_LEN (1 + SD16W_WIDTH * 2)

typedef enum {
    SD16W_OUTPUT_GRAY = 0x24,
    SD16W_OUTPUT_TEMP = 0x25
} sd16w_output_t;

typedef struct {
    int fd;
    sd16w_output_t output;

    uint16_t frame[SD16W_PIXELS];
    uint16_t build_frame[SD16W_PIXELS];

    uint8_t rows_seen[SD16W_HEIGHT];
    int rows_collected;
    int expected_row;

    int frame_ready;
    uint64_t frame_id;
} sd16w_t;

int sd16w_open(sd16w_t *dev, const char *device, int baud, sd16w_output_t output);
void sd16w_close(sd16w_t *dev);
int sd16w_send_command(sd16w_t *dev, uint8_t cmd, const uint8_t *data, uint16_t len);
int sd16w_start_stream(sd16w_t *dev);
int sd16w_set_output(sd16w_t *dev, sd16w_output_t output);
int sd16w_read_one_packet(sd16w_t *dev);
int sd16w_copy_frame(sd16w_t *dev, uint16_t *out, size_t pixels, uint64_t *frame_id);
float sd16w_raw_to_celsius(uint16_t raw);

#ifdef __cplusplus
}
#endif

#endif