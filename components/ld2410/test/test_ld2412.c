#include "ld2410_parser.h"
#include "ld2412_core.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static unsigned count;
static ld2410_periodic_data_t sample;
static void capture(const ld2410_event_t *event, void *context)
{
    (void)context;
    if (event->type == LD2410_EVENT_PERIODIC) {
        sample = event->data.periodic;
        count++;
    }
}

int main(void)
{
    /* Hi-Link V1.06 normal frame, distance changed to a nonzero stationary value. */
    uint8_t normal[] = {0xf4,0xf3,0xf2,0xf1,11,0,2,0xaa,2,81,0,0,
                        0x2c,1,59,0x55,0,0xf8,0xf7,0xf6,0xf5};
    ld2410_parser_t parser;
    ld2410_parser_init_ld2412(&parser, capture, NULL);
    for (size_t i = 0; i < sizeof(normal); i++)
        ld2410_parser_feed_byte(&parser, normal[i]);
    assert(count == 1 && sample.presence && sample.stationary_target);
    assert(!sample.moving_target && sample.stationary_distance_cm == 300);
    assert(sample.detection_distance_cm == 300);
    /* Reserved byte is not a checksum and need not be zero. */
    normal[16] = 7;
    normal[8] = 3;
    ld2410_parser_feed(&parser, normal, sizeof(normal));
    assert(count == 2 && sample.detection_distance_cm == 81);
    /* Calibration states must never masquerade as presence measurements. */
    for (uint8_t state = 4; state <= 6; state++) {
        normal[8] = state;
        ld2410_parser_feed(&parser, normal, sizeof(normal));
    }
    assert(count == 2);
    normal[8] = 0;
    normal[17] = 0; /* broken footer */
    ld2410_parser_feed(&parser, normal, sizeof(normal));
    assert(count == 2);
    normal[17] = 0xf8;
    ld2410_parser_feed(&parser, normal, sizeof(normal));
    assert(count == 3 && !sample.presence && sample.detection_distance_cm == 0);

    uint8_t engineering[53] = {0xf4,0xf3,0xf2,0xf1,43,0,1,0xaa,3,90,0,50,100,0,60,13,13};
    engineering[17] = 11; engineering[30] = 22;
    engineering[31] = 33; engineering[44] = 44;
    engineering[45] = 123;
    engineering[47] = 0x55;
    memcpy(engineering + 49, "\xf8\xf7\xf6\xf5", 4);
    ld2410_parser_feed(&parser, engineering, sizeof(engineering));
    assert(count == 4 && sample.engineering);
    assert(sample.moving_gate_energy[13] == 22 && sample.stationary_gate_energy[13] == 44);
    /* A normal LD2410 parser must not accept LD2412 telemetry. */
    ld2410_parser_init(&parser, capture, NULL);
    ld2410_parser_feed(&parser, normal, sizeof(normal));
    assert(count == 4);

    ld2410_ack_data_t ack = {.command = 0x0112, .status = 0, .payload_length = 9,
                            .payload = {0x12,1,0,0,1,14,5,0,1}};
    ld2412_basic_config_t config;
    assert(ld2412_decode_basic_config(&ack, &config));
    assert(config.minimum_gate == 1 && config.maximum_gate == 13);
    assert(config.timeout_seconds == 5 && config.out_polarity == 1);
    uint8_t value[5];
    assert(ld2412_encode_basic_config(&config, value));
    assert(memcmp(value, ack.payload + 4, 5) == 0);
    ack.payload_length = 8;
    assert(!ld2412_decode_basic_config(&ack, &config));
    config.timeout_seconds = 4;
    assert(!ld2412_encode_basic_config(&config, value));
    config.timeout_seconds = 5; config.minimum_gate = 14;
    assert(!ld2412_encode_basic_config(&config, value));
    puts("PASS: LD2412 fragmented telemetry, engineering, calibration filtering, configuration wire bounds");
    return 0;
}
