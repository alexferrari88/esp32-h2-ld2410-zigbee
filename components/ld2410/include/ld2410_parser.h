#ifndef LD2410_PARSER_H
#define LD2410_PARSER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LD2410_GATE_COUNT 9U
#define LD2412_GATE_COUNT 14U
#define LD2410_MAX_PAYLOAD_SIZE 64U
#define LD2410_STREAM_BUFFER_SIZE ((LD2410_MAX_PAYLOAD_SIZE + 10U) * 2U)

typedef struct {
    bool engineering;
    uint8_t target_state;
    bool presence;
    bool moving_target;
    bool stationary_target;
    uint16_t moving_distance_cm;
    uint8_t moving_energy;
    uint16_t stationary_distance_cm;
    uint8_t stationary_energy;
    uint16_t detection_distance_cm;
    uint8_t max_moving_gate;
    uint8_t max_stationary_gate;
    uint8_t moving_gate_energy[LD2412_GATE_COUNT];
    uint8_t stationary_gate_energy[LD2412_GATE_COUNT];
} ld2410_periodic_data_t;

typedef struct {
    uint16_t command;
    uint16_t status;
    uint16_t payload_length;
    uint8_t payload[LD2410_MAX_PAYLOAD_SIZE];
} ld2410_ack_data_t;

typedef enum {
    LD2410_EVENT_PERIODIC = 0,
    LD2410_EVENT_ACK = 1
} ld2410_event_type_t;

typedef struct {
    ld2410_event_type_t type;
    union {
        ld2410_periodic_data_t periodic;
        ld2410_ack_data_t ack;
    } data;
} ld2410_event_t;

typedef void (*ld2410_event_callback_t)(const ld2410_event_t *event,
                                        void *user_data);

typedef struct {
    uint32_t valid_frames;
    uint32_t malformed_frames;
    uint32_t dropped_bytes;
    uint32_t overflows;
} ld2410_parser_counters_t;

typedef struct {
    uint8_t buffer[LD2410_STREAM_BUFFER_SIZE];
    bool ld2412;
    size_t buffered_length;
    ld2410_parser_counters_t counters;
    ld2410_event_callback_t callback;
    void *callback_user_data;
} ld2410_parser_t;

/* Initializes all state and counters. The callback runs synchronously from feed(). */
void ld2410_parser_init(ld2410_parser_t *parser,
                        ld2410_event_callback_t callback,
                        void *user_data);

void ld2410_parser_init_ld2412(ld2410_parser_t *parser,
                              ld2410_event_callback_t callback, void *user_data);

/* Feeds an arbitrary UART chunk. Null data is ignored, including when length is zero. */
void ld2410_parser_feed(ld2410_parser_t *parser,
                        const uint8_t *data,
                        size_t length);

void ld2410_parser_feed_byte(ld2410_parser_t *parser, uint8_t byte);

/* Discards an incomplete frame while preserving callback registration and counters. */
void ld2410_parser_clear_buffer(ld2410_parser_t *parser);

#ifdef __cplusplus
}
#endif

#endif
