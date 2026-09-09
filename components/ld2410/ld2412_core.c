#include "ld2412_core.h"

bool ld2412_basic_config_valid(const ld2412_basic_config_t *config)
{
    return config != NULL && config->minimum_gate <= config->maximum_gate &&
           config->maximum_gate <= 13U && config->timeout_seconds >= 5U &&
           config->out_polarity <= 1U;
}

bool ld2412_decode_basic_config(const ld2410_ack_data_t *ack,
                                ld2412_basic_config_t *config)
{
    if (config == NULL || !ld2410_ack_matches(LD2412_COMMAND_READ_BASIC, ack) ||
        ack->payload_length != 9U || ack->payload[5] == 0U) {
        return false;
    }
    const ld2412_basic_config_t decoded = {
        .minimum_gate = ack->payload[4],
        .maximum_gate = (uint8_t)(ack->payload[5] - 1U),
        .timeout_seconds = (uint16_t)(ack->payload[6] | ((uint16_t)ack->payload[7] << 8U)),
        .out_polarity = ack->payload[8],
    };
    if (!ld2412_basic_config_valid(&decoded)) return false;
    *config = decoded;
    return true;
}

bool ld2412_encode_basic_config(const ld2412_basic_config_t *config,
                                uint8_t value[5])
{
    if (value == NULL || !ld2412_basic_config_valid(config)) return false;
    value[0] = config->minimum_gate;
    value[1] = (uint8_t)(config->maximum_gate + 1U);
    value[2] = (uint8_t)config->timeout_seconds;
    value[3] = (uint8_t)(config->timeout_seconds >> 8U);
    value[4] = config->out_polarity;
    return true;
}
