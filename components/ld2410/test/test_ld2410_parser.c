#include "ld2410_parser.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #expr); \
        return false; \
    } \
} while (0)

typedef struct {
    unsigned count;
    ld2410_event_t last;
} event_sink_t;

static void capture_event(const ld2410_event_t *event, void *user_data)
{
    event_sink_t *sink = (event_sink_t *)user_data;
    sink->count++;
    sink->last = *event;
}

static size_t make_frame(uint8_t *out, const uint8_t header[4],
                         const uint8_t footer[4], const uint8_t *payload,
                         uint16_t payload_length)
{
    memcpy(out, header, 4U);
    out[4] = (uint8_t)(payload_length & 0xffU);
    out[5] = (uint8_t)(payload_length >> 8U);
    memcpy(out + 6U, payload, payload_length);
    memcpy(out + 6U + payload_length, footer, 4U);
    return (size_t)payload_length + 10U;
}

static size_t make_periodic(uint8_t *out, const uint8_t *payload, uint16_t length)
{
    static const uint8_t header[4] = {0xf4, 0xf3, 0xf2, 0xf1};
    static const uint8_t footer[4] = {0xf8, 0xf7, 0xf6, 0xf5};
    return make_frame(out, header, footer, payload, length);
}

static size_t make_ack(uint8_t *out, const uint8_t *payload, uint16_t length)
{
    static const uint8_t header[4] = {0xfd, 0xfc, 0xfb, 0xfa};
    static const uint8_t footer[4] = {0x04, 0x03, 0x02, 0x01};
    return make_frame(out, header, footer, payload, length);
}

static const uint8_t normal_payload[13] = {
    0x02, 0xaa, 0x03, 0x34, 0x12, 77, 0x78, 0x56, 66, 0xbc, 0x9a, 0x55, 0x00
};

static bool test_valid_normal_frame(void)
{
    uint8_t frame[64];
    event_sink_t sink = {0};
    ld2410_parser_t parser;
    const size_t length = make_periodic(frame, normal_payload, sizeof(normal_payload));

    ld2410_parser_init(&parser, capture_event, &sink);
    ld2410_parser_feed(&parser, frame, length);

    CHECK(sink.count == 1U);
    CHECK(sink.last.type == LD2410_EVENT_PERIODIC);
    CHECK(!sink.last.data.periodic.engineering);
    CHECK(sink.last.data.periodic.target_state == 3U);
    CHECK(sink.last.data.periodic.presence);
    CHECK(sink.last.data.periodic.moving_target);
    CHECK(sink.last.data.periodic.stationary_target);
    CHECK(sink.last.data.periodic.moving_distance_cm == 0x1234U);
    CHECK(sink.last.data.periodic.moving_energy == 77U);
    CHECK(sink.last.data.periodic.stationary_distance_cm == 0x5678U);
    CHECK(sink.last.data.periodic.stationary_energy == 66U);
    CHECK(sink.last.data.periodic.detection_distance_cm == 0x9abcU);
    CHECK(parser.counters.valid_frames == 1U);
    CHECK(parser.counters.malformed_frames == 0U);
    return true;
}

static bool test_valid_engineering_frame(void)
{
    uint8_t payload[37] = {0};
    uint8_t frame[64];
    event_sink_t sink = {0};
    ld2410_parser_t parser;
    size_t i;

    payload[0] = 0x01; payload[1] = 0xaa; payload[2] = 0x01;
    payload[3] = 0x2c; payload[4] = 0x01; payload[5] = 91;
    payload[6] = 0x90; payload[7] = 0x01; payload[8] = 42;
    payload[9] = 0xf4; payload[10] = 0x01;
    payload[11] = 8; payload[12] = 7;
    for (i = 0; i < LD2410_GATE_COUNT; ++i) {
        payload[13U + i] = (uint8_t)(10U + i);
        payload[22U + i] = (uint8_t)(30U + i);
    }
    payload[31] = 99; /* firmware-defined engineering/reserved data */
    payload[32] = 1;
    payload[33] = 0xde; /* future reserved bytes before the markers */
    payload[34] = 0xad;
    payload[35] = 0x55; payload[36] = 0x00;

    ld2410_parser_init(&parser, capture_event, &sink);
    ld2410_parser_feed(&parser, frame, make_periodic(frame, payload, sizeof(payload)));

    CHECK(sink.count == 1U);
    CHECK(sink.last.data.periodic.engineering);
    CHECK(sink.last.data.periodic.max_moving_gate == 8U);
    CHECK(sink.last.data.periodic.max_stationary_gate == 7U);
    for (i = 0; i < LD2410_GATE_COUNT; ++i) {
        CHECK(sink.last.data.periodic.moving_gate_energy[i] == 10U + i);
        CHECK(sink.last.data.periodic.stationary_gate_energy[i] == 30U + i);
    }
    return true;
}

static bool test_chunked_byte_input(void)
{
    uint8_t frame[64];
    event_sink_t sink = {0};
    ld2410_parser_t parser;
    const size_t length = make_periodic(frame, normal_payload, sizeof(normal_payload));
    size_t i;

    ld2410_parser_init(&parser, capture_event, &sink);
    for (i = 0; i < length; ++i) {
        ld2410_parser_feed_byte(&parser, frame[i]);
    }
    CHECK(sink.count == 1U);
    CHECK(parser.counters.valid_frames == 1U);
    return true;
}

static bool test_junk_before_header(void)
{
    static const uint8_t junk[] = {0x00, 0xf4, 0xf3, 0x99, 0xfd, 0x11};
    uint8_t stream[96];
    event_sink_t sink = {0};
    ld2410_parser_t parser;
    const size_t frame_length = make_periodic(stream + sizeof(junk), normal_payload,
                                               sizeof(normal_payload));
    memcpy(stream, junk, sizeof(junk));

    ld2410_parser_init(&parser, capture_event, &sink);
    ld2410_parser_feed(&parser, stream, sizeof(junk) + frame_length);
    CHECK(sink.count == 1U);
    CHECK(parser.counters.dropped_bytes == sizeof(junk));
    return true;
}

static bool test_bad_length_resynchronizes(void)
{
    uint8_t stream[96] = {0xf4, 0xf3, 0xf2, 0xf1, 0x02, 0x00, 0xaa, 0x55};
    event_sink_t sink = {0};
    ld2410_parser_t parser;
    const size_t valid_length = make_periodic(stream + 8U, normal_payload,
                                               sizeof(normal_payload));

    ld2410_parser_init(&parser, capture_event, &sink);
    ld2410_parser_feed(&parser, stream, 8U + valid_length);
    CHECK(sink.count == 1U);
    CHECK(parser.counters.malformed_frames == 1U);
    return true;
}

static bool test_bad_footer_resynchronizes(void)
{
    uint8_t stream[128];
    event_sink_t sink = {0};
    ld2410_parser_t parser;
    size_t bad_length = make_periodic(stream, normal_payload, sizeof(normal_payload));
    const size_t valid_length = make_periodic(stream + bad_length, normal_payload,
                                               sizeof(normal_payload));
    stream[bad_length - 1U] ^= 0x01U;

    ld2410_parser_init(&parser, capture_event, &sink);
    ld2410_parser_feed(&parser, stream, bad_length + valid_length);
    CHECK(sink.count == 1U);
    CHECK(parser.counters.valid_frames == 1U);
    CHECK(parser.counters.malformed_frames == 1U);
    return true;
}

static bool test_bad_internal_markers(void)
{
    uint8_t frame[64];
    uint8_t payload[sizeof(normal_payload)];
    event_sink_t sink = {0};
    ld2410_parser_t parser;

    memcpy(payload, normal_payload, sizeof(payload));
    payload[1] = 0xab;
    ld2410_parser_init(&parser, capture_event, &sink);
    ld2410_parser_feed(&parser, frame, make_periodic(frame, payload, sizeof(payload)));
    CHECK(sink.count == 0U);
    CHECK(parser.counters.malformed_frames == 1U);

    memcpy(payload, normal_payload, sizeof(payload));
    payload[11] = 0x54;
    ld2410_parser_feed(&parser, frame, make_periodic(frame, payload, sizeof(payload)));
    CHECK(sink.count == 0U);
    CHECK(parser.counters.malformed_frames == 2U);

    memcpy(payload, normal_payload, sizeof(payload));
    payload[12] = 0x01;
    ld2410_parser_feed(&parser, frame, make_periodic(frame, payload, sizeof(payload)));
    CHECK(sink.count == 0U);
    CHECK(parser.counters.malformed_frames == 3U);
    return true;
}

static bool test_truncated_stream_then_new_valid_frame(void)
{
    uint8_t stream[128] = {0xf4, 0xf3, 0xf2, 0xf1, 60, 0, 0x02, 0xaa, 0x01};
    event_sink_t sink = {0};
    ld2410_parser_t parser;
    const size_t valid_length = make_periodic(stream + 9U, normal_payload,
                                               sizeof(normal_payload));

    ld2410_parser_init(&parser, capture_event, &sink);
    ld2410_parser_feed(&parser, stream, 9U + valid_length);
    CHECK(sink.count == 1U);
    CHECK(parser.counters.valid_frames == 1U);
    CHECK(parser.counters.malformed_frames == 1U);
    return true;
}

static bool test_oversized_frame(void)
{
    uint8_t stream[96] = {0xf4, 0xf3, 0xf2, 0xf1,
                          (uint8_t)(LD2410_MAX_PAYLOAD_SIZE + 1U), 0x00};
    event_sink_t sink = {0};
    ld2410_parser_t parser;
    const size_t valid_length = make_periodic(stream + 6U, normal_payload,
                                               sizeof(normal_payload));

    ld2410_parser_init(&parser, capture_event, &sink);
    ld2410_parser_feed(&parser, stream, 6U + valid_length);
    CHECK(sink.count == 1U);
    CHECK(parser.counters.malformed_frames == 1U);
    CHECK(parser.counters.overflows == 1U);
    return true;
}

static bool test_ack_frame(void)
{
    static const uint8_t payload[] = {0xff, 0x00, 0x00, 0x00, 0x42, 0x7e};
    uint8_t frame[64];
    event_sink_t sink = {0};
    ld2410_parser_t parser;

    ld2410_parser_init(&parser, capture_event, &sink);
    ld2410_parser_feed(&parser, frame, make_ack(frame, payload, sizeof(payload)));

    CHECK(sink.count == 1U);
    CHECK(sink.last.type == LD2410_EVENT_ACK);
    CHECK(sink.last.data.ack.command == 0x00ffU);
    CHECK(sink.last.data.ack.status == 0x0000U);
    CHECK(sink.last.data.ack.payload_length == sizeof(payload));
    CHECK(memcmp(sink.last.data.ack.payload, payload, sizeof(payload)) == 0);
    CHECK(parser.counters.valid_frames == 1U);
    return true;
}

typedef bool (*test_fn_t)(void);
typedef struct { const char *name; test_fn_t function; } test_case_t;

int main(void)
{
    static const test_case_t tests[] = {
        {"valid normal frame", test_valid_normal_frame},
        {"valid engineering frame", test_valid_engineering_frame},
        {"chunked byte input", test_chunked_byte_input},
        {"junk before header", test_junk_before_header},
        {"bad length", test_bad_length_resynchronizes},
        {"bad footer", test_bad_footer_resynchronizes},
        {"bad internal markers", test_bad_internal_markers},
        {"truncated then valid", test_truncated_stream_then_new_valid_frame},
        {"oversized frame", test_oversized_frame},
        {"ACK frame", test_ack_frame},
    };
    size_t i;

    for (i = 0; i < ARRAY_SIZE(tests); ++i) {
        if (!tests[i].function()) {
            fprintf(stderr, "FAIL: %s\n", tests[i].name);
            return EXIT_FAILURE;
        }
        printf("PASS: %s\n", tests[i].name);
    }
    printf("All %zu LD2410 parser tests passed.\n", ARRAY_SIZE(tests));
    return EXIT_SUCCESS;
}
