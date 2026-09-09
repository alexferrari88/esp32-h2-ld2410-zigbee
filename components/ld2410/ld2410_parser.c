#include "ld2410_parser.h"

#include <string.h>

static const uint8_t periodic_header[4] = {0xf4U, 0xf3U, 0xf2U, 0xf1U};
static const uint8_t periodic_footer[4] = {0xf8U, 0xf7U, 0xf6U, 0xf5U};
static const uint8_t ack_header[4] = {0xfdU, 0xfcU, 0xfbU, 0xfaU};
static const uint8_t ack_footer[4] = {0x04U, 0x03U, 0x02U, 0x01U};

typedef enum {
    FRAME_NONE = 0,
    FRAME_PERIODIC,
    FRAME_ACK
} frame_kind_t;

static uint16_t read_le16(const uint8_t *bytes)
{
    return (uint16_t)((uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8U));
}

static frame_kind_t header_kind(const uint8_t *bytes)
{
    if (memcmp(bytes, periodic_header, sizeof(periodic_header)) == 0) {
        return FRAME_PERIODIC;
    }
    if (memcmp(bytes, ack_header, sizeof(ack_header)) == 0) {
        return FRAME_ACK;
    }
    return FRAME_NONE;
}

static size_t find_header(const uint8_t *bytes, size_t length, size_t start)
{
    size_t i;

    if (length < sizeof(periodic_header) || start > length - sizeof(periodic_header)) {
        return length;
    }
    for (i = start; i <= length - sizeof(periodic_header); ++i) {
        if (header_kind(bytes + i) != FRAME_NONE) {
            return i;
        }
    }
    return length;
}

static bool payload_length_valid(frame_kind_t kind, uint16_t payload_length, bool ld2412)
{
    if (payload_length > LD2410_MAX_PAYLOAD_SIZE) {
        return false;
    }
    if (kind == FRAME_ACK) {
        return payload_length >= 4U;
    }
    return payload_length >= (ld2412 ? 11U : 13U);
}

static bool periodic_payload_valid(const uint8_t *payload, uint16_t length, bool ld2412)
{
    if (payload[1] != 0xaaU || payload[2] > 3U ||
        payload[length - 2U] != 0x55U || (!ld2412 && payload[length - 1U] != 0x00U)) {
        return false;
    }
    if (payload[0] == 0x02U) {
        return length == (ld2412 ? 11U : 13U);
    }
    if (payload[0] == 0x01U) {
        return ld2412 ? (length == 43U && payload[9] == 13U && payload[10] == 13U)
                      : length >= 33U;
    }
    return false;
}

static bool frame_valid(const uint8_t *frame, size_t available, bool ld2412)
{
    const frame_kind_t kind = header_kind(frame);
    uint16_t payload_length;
    size_t frame_length;
    const uint8_t *footer;

    if (kind == FRAME_NONE || available < 6U) {
        return false;
    }
    payload_length = read_le16(frame + 4U);
    if (!payload_length_valid(kind, payload_length, ld2412)) {
        return false;
    }
    frame_length = (size_t)payload_length + 10U;
    if (available < frame_length) {
        return false;
    }
    footer = kind == FRAME_PERIODIC ? periodic_footer : ack_footer;
    if (memcmp(frame + 6U + payload_length, footer, 4U) != 0) {
        return false;
    }
    return kind != FRAME_PERIODIC || periodic_payload_valid(frame + 6U, payload_length, ld2412);
}

static void discard_prefix(ld2410_parser_t *parser, size_t count, bool dropped)
{
    if (count == 0U) {
        return;
    }
    if (dropped) {
        parser->counters.dropped_bytes += (uint32_t)count;
    }
    parser->buffered_length -= count;
    memmove(parser->buffer, parser->buffer + count, parser->buffered_length);
}

static size_t partial_header_suffix(const uint8_t *bytes, size_t length)
{
    size_t keep;

    for (keep = 3U; keep > 0U; --keep) {
        if (length >= keep &&
            (memcmp(bytes + length - keep, periodic_header, keep) == 0 ||
             memcmp(bytes + length - keep, ack_header, keep) == 0)) {
            return keep;
        }
    }
    return 0U;
}

static void emit_periodic(ld2410_parser_t *parser,
                          const uint8_t *payload,
                          uint16_t payload_length)
{
    ld2410_event_t event;
    ld2410_periodic_data_t *data = &event.data.periodic;
    size_t i;

    (void)payload_length;
    memset(&event, 0, sizeof(event));
    event.type = LD2410_EVENT_PERIODIC;
    data->engineering = payload[0] == 0x01U;
    data->target_state = payload[2];
    data->presence = payload[2] != 0U;
    data->moving_target = (payload[2] & 0x01U) != 0U;
    data->stationary_target = (payload[2] & 0x02U) != 0U;
    data->moving_distance_cm = read_le16(payload + 3U);
    data->moving_energy = payload[5];
    data->stationary_distance_cm = read_le16(payload + 6U);
    data->stationary_energy = payload[8];
    /* LD2412 has no independent detection-distance field. Prefer the moving
     * distance when both targets exist, matching the upstream LD2412 component. */
    data->detection_distance_cm = parser->ld2412
        ? (data->moving_target ? data->moving_distance_cm
           : data->stationary_target ? data->stationary_distance_cm : 0U)
        : read_le16(payload + 9U);
    if (data->engineering) {
        data->max_moving_gate = payload[parser->ld2412 ? 9U : 11U];
        data->max_stationary_gate = payload[parser->ld2412 ? 10U : 12U];
        for (i = 0U; i < (parser->ld2412 ? LD2412_GATE_COUNT : LD2410_GATE_COUNT); ++i) {
            data->moving_gate_energy[i] = payload[(parser->ld2412 ? 11U : 13U) + i];
            data->stationary_gate_energy[i] = payload[(parser->ld2412 ? 25U : 22U) + i];
        }
    }
    if (parser->callback != NULL) {
        parser->callback(&event, parser->callback_user_data);
    }
}

static void emit_ack(ld2410_parser_t *parser,
                     const uint8_t *payload,
                     uint16_t payload_length)
{
    ld2410_event_t event;

    memset(&event, 0, sizeof(event));
    event.type = LD2410_EVENT_ACK;
    event.data.ack.command = read_le16(payload);
    event.data.ack.status = read_le16(payload + 2U);
    event.data.ack.payload_length = payload_length;
    memcpy(event.data.ack.payload, payload, payload_length);
    if (parser->callback != NULL) {
        parser->callback(&event, parser->callback_user_data);
    }
}

static bool later_complete_frame_exists(const ld2410_parser_t *parser,
                                        size_t *position)
{
    size_t candidate = find_header(parser->buffer, parser->buffered_length, 1U);

    while (candidate < parser->buffered_length) {
        if (frame_valid(parser->buffer + candidate,
                        parser->buffered_length - candidate, parser->ld2412)) {
            *position = candidate;
            return true;
        }
        candidate = find_header(parser->buffer, parser->buffered_length,
                                candidate + 1U);
    }
    return false;
}

static void process_buffer(ld2410_parser_t *parser)
{
    for (;;) {
        frame_kind_t kind;
        uint16_t payload_length;
        size_t frame_length;
        size_t position;

        if (parser->buffered_length < 4U) {
            return;
        }
        position = find_header(parser->buffer, parser->buffered_length, 0U);
        if (position == parser->buffered_length) {
            const size_t keep = partial_header_suffix(parser->buffer,
                                                      parser->buffered_length);
            discard_prefix(parser, parser->buffered_length - keep, true);
            return;
        }
        if (position != 0U) {
            discard_prefix(parser, position, true);
        }
        if (parser->buffered_length < 6U) {
            return;
        }

        kind = header_kind(parser->buffer);
        payload_length = read_le16(parser->buffer + 4U);
        if (!payload_length_valid(kind, payload_length, parser->ld2412)) {
            parser->counters.malformed_frames++;
            if (payload_length > LD2410_MAX_PAYLOAD_SIZE) {
                parser->counters.overflows++;
            }
            discard_prefix(parser, 1U, true);
            continue;
        }

        frame_length = (size_t)payload_length + 10U;
        if (parser->buffered_length < frame_length) {
            if (later_complete_frame_exists(parser, &position)) {
                parser->counters.malformed_frames++;
                discard_prefix(parser, position, true);
                continue;
            }
            return;
        }

        if (!frame_valid(parser->buffer, parser->buffered_length, parser->ld2412)) {
            parser->counters.malformed_frames++;
            discard_prefix(parser, 1U, true);
            continue;
        }

        if (kind == FRAME_PERIODIC) {
            emit_periodic(parser, parser->buffer + 6U, payload_length);
        } else {
            emit_ack(parser, parser->buffer + 6U, payload_length);
        }
        parser->counters.valid_frames++;
        discard_prefix(parser, frame_length, false);
    }
}

void ld2410_parser_init(ld2410_parser_t *parser,
                        ld2410_event_callback_t callback,
                        void *user_data)
{
    if (parser == NULL) {
        return;
    }
    memset(parser, 0, sizeof(*parser));
    parser->callback = callback;
    parser->callback_user_data = user_data;
}

void ld2410_parser_feed(ld2410_parser_t *parser,
                        const uint8_t *data,
                        size_t length)
{
    size_t i;

    if (parser == NULL || (data == NULL && length != 0U)) {
        return;
    }
    for (i = 0U; i < length; ++i) {
        if (parser->buffered_length == sizeof(parser->buffer)) {
            parser->counters.overflows++;
            discard_prefix(parser, 1U, true);
        }
        parser->buffer[parser->buffered_length++] = data[i];
        process_buffer(parser);
    }
}

void ld2410_parser_feed_byte(ld2410_parser_t *parser, uint8_t byte)
{
    ld2410_parser_feed(parser, &byte, 1U);
}

void ld2410_parser_clear_buffer(ld2410_parser_t *parser)
{
    if (parser == NULL) {
        return;
    }
    parser->counters.dropped_bytes += (uint32_t)parser->buffered_length;
    parser->buffered_length = 0U;
}

void ld2410_parser_init_ld2412(ld2410_parser_t *parser,
                              ld2410_event_callback_t callback, void *user_data)
{
    ld2410_parser_init(parser, callback, user_data);
    if (parser != NULL) parser->ld2412 = true;
}
