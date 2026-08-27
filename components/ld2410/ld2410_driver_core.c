#include "ld2410_driver_core.h"

#include <string.h>

static const uint8_t command_header[4] = {0xfdU, 0xfcU, 0xfbU, 0xfaU};
static const uint8_t command_footer[4] = {0x04U, 0x03U, 0x02U, 0x01U};

size_t ld2410_build_command_frame(uint8_t *frame,
                                  size_t capacity,
                                  uint16_t command,
                                  const uint8_t *value,
                                  size_t value_length)
{
    size_t frame_length;
    uint16_t payload_length;

    if (frame == NULL || value_length > LD2410_MAX_COMMAND_VALUE_SIZE ||
        (value == NULL && value_length != 0U)) {
        return 0U;
    }
    frame_length = value_length + LD2410_COMMAND_FRAME_OVERHEAD;
    if (capacity < frame_length) {
        return 0U;
    }

    payload_length = (uint16_t)(value_length + 2U);
    memcpy(frame, command_header, sizeof(command_header));
    frame[4] = (uint8_t)(payload_length & 0xffU);
    frame[5] = (uint8_t)(payload_length >> 8U);
    frame[6] = (uint8_t)(command & 0xffU);
    frame[7] = (uint8_t)(command >> 8U);
    if (value_length != 0U) {
        memcpy(frame + 8U, value, value_length);
    }
    memcpy(frame + 8U + value_length, command_footer, sizeof(command_footer));
    return frame_length;
}

size_t ld2410_build_parameter_values(uint8_t *output,
                                     size_t capacity,
                                     const ld2410_parameter_write_t *parameters,
                                     size_t parameter_count)
{
    size_t length;
    size_t offset = 0U;
    if (output == NULL || (parameters == NULL && parameter_count != 0U) ||
        parameter_count > (SIZE_MAX / 6U)) {
        return 0U;
    }
    length = parameter_count * 6U;
    if (capacity < length) {
        return 0U;
    }
    for (size_t i = 0U; i < parameter_count; ++i) {
        const uint16_t parameter = parameters[i].parameter;
        const uint32_t value = parameters[i].value;
        output[offset++] = (uint8_t)(parameter & 0xffU);
        output[offset++] = (uint8_t)(parameter >> 8U);
        output[offset++] = (uint8_t)(value & 0xffU);
        output[offset++] = (uint8_t)((value >> 8U) & 0xffU);
        output[offset++] = (uint8_t)((value >> 16U) & 0xffU);
        output[offset++] = (uint8_t)(value >> 24U);
    }
    return length;
}

bool ld2410_gate_is_valid(uint8_t gate)
{
    return gate < LD2410_GATE_COUNT;
}

bool ld2410_max_gate_is_valid(uint8_t gate)
{
    return gate >= 2U && gate < LD2410_GATE_COUNT;
}

bool ld2410_sensitivity_is_valid(uint8_t sensitivity)
{
    return sensitivity <= 100U;
}

bool ld2410_ack_matches(uint16_t command, const ld2410_ack_data_t *ack)
{
    return ack != NULL && ack->command == (uint16_t)(command | 0x0100U) &&
           ack->status == 0U;
}

bool ld2410_decode_parameters_ack(const ld2410_ack_data_t *ack,
                                  ld2410_parameters_t *out_parameters)
{
    if (!ld2410_ack_matches(LD2410_COMMAND_READ_PARAMETERS, ack) ||
        out_parameters == NULL || ack->payload_length < 28U ||
        ack->payload[4] != 0xaaU || ack->payload[5] != 8U) {
        return false;
    }
    out_parameters->max_moving_gate = ack->payload[6];
    out_parameters->max_stationary_gate = ack->payload[7];
    memcpy(out_parameters->moving_sensitivity, ack->payload + 8U,
           LD2410_GATE_COUNT);
    memcpy(out_parameters->stationary_sensitivity, ack->payload + 17U,
           LD2410_GATE_COUNT);
    out_parameters->presence_clear_timeout_seconds =
        (uint16_t)((uint16_t)ack->payload[26] |
                   ((uint16_t)ack->payload[27] << 8U));
    return true;
}

bool ld2410_decode_firmware_ack(const ld2410_ack_data_t *ack,
                                ld2410_firmware_version_t *out_version)
{
    uint16_t version;
    if (!ld2410_ack_matches(LD2410_COMMAND_READ_FIRMWARE, ack) ||
        out_version == NULL || ack->payload_length < 12U) {
        return false;
    }
    out_version->type = (uint16_t)((uint16_t)ack->payload[4] |
                                   ((uint16_t)ack->payload[5] << 8U));
    version = (uint16_t)((uint16_t)ack->payload[6] |
                         ((uint16_t)ack->payload[7] << 8U));
    out_version->major = (uint8_t)(version >> 8U);
    out_version->minor = (uint8_t)(version & 0xffU);
    out_version->bugfix = (uint32_t)ack->payload[8] |
                          ((uint32_t)ack->payload[9] << 8U) |
                          ((uint32_t)ack->payload[10] << 16U) |
                          ((uint32_t)ack->payload[11] << 24U);
    return true;
}

bool ld2410_command_should_retry(ld2410_command_outcome_t outcome,
                                 unsigned completed_attempts,
                                 unsigned max_attempts)
{
    if (completed_attempts == 0U || completed_attempts >= max_attempts) {
        return false;
    }
    return outcome == LD2410_COMMAND_TIMEOUT ||
           outcome == LD2410_COMMAND_TRANSPORT_ERROR;
}

void ld2410_link_state_init(ld2410_link_state_t *state,
                            uint32_t offline_timeout_ms)
{
    if (state == NULL) {
        return;
    }
    memset(state, 0, sizeof(*state));
    state->offline_timeout_ms = offline_timeout_ms;
}

ld2410_link_transition_t ld2410_link_on_valid_frame(ld2410_link_state_t *state,
                                                     uint32_t now_ms)
{
    bool was_online;
    if (state == NULL) {
        return LD2410_LINK_UNCHANGED;
    }
    was_online = state->online;
    state->online = true;
    state->has_valid_frame = true;
    state->last_valid_frame_ms = now_ms;
    return was_online ? LD2410_LINK_UNCHANGED : LD2410_LINK_BECAME_ONLINE;
}

ld2410_link_transition_t ld2410_link_poll(ld2410_link_state_t *state,
                                          uint32_t now_ms)
{
    if (state == NULL || !state->online || !state->has_valid_frame) {
        return LD2410_LINK_UNCHANGED;
    }
    if ((uint32_t)(now_ms - state->last_valid_frame_ms) <
        state->offline_timeout_ms) {
        return LD2410_LINK_UNCHANGED;
    }
    state->online = false;
    return LD2410_LINK_BECAME_OFFLINE;
}
