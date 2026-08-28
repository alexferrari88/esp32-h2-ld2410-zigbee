#include "ld2410_driver_core.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #expr); \
        return false; \
    } \
} while (0)

static bool test_build_command_frame(void)
{
    static const uint8_t value[] = {0x01U, 0x00U};
    static const uint8_t expected[] = {
        0xfdU, 0xfcU, 0xfbU, 0xfaU, 0x04U, 0x00U,
        0xffU, 0x00U, 0x01U, 0x00U,
        0x04U, 0x03U, 0x02U, 0x01U,
    };
    uint8_t frame[sizeof(expected)];
    const size_t length = ld2410_build_command_frame(
        frame, sizeof(frame), LD2410_COMMAND_ENTER_CONFIGURATION,
        value, sizeof(value));
    CHECK(length == sizeof(expected));
    CHECK(memcmp(frame, expected, sizeof(expected)) == 0);
    return true;
}

static bool test_frame_construction_bounds(void)
{
    uint8_t frame[LD2410_MAX_COMMAND_FRAME_SIZE];
    uint8_t value[LD2410_MAX_COMMAND_VALUE_SIZE + 1U] = {0};
    CHECK(ld2410_build_command_frame(frame, 11U, 0x1234U, NULL, 0U) == 0U);
    CHECK(ld2410_build_command_frame(frame, sizeof(frame), 0x1234U, NULL, 1U) == 0U);
    CHECK(ld2410_build_command_frame(frame, sizeof(frame), 0x1234U,
                                     value, sizeof(value)) == 0U);
    CHECK(ld2410_build_command_frame(NULL, sizeof(frame), 0x1234U, NULL, 0U) == 0U);
    CHECK(ld2410_build_command_frame(frame, sizeof(frame), 0x1234U,
                                     value, LD2410_MAX_COMMAND_VALUE_SIZE) ==
          LD2410_MAX_COMMAND_FRAME_SIZE);
    return true;
}

static bool test_parameter_bounds(void)
{
    CHECK(ld2410_gate_is_valid(0U));
    CHECK(ld2410_gate_is_valid(8U));
    CHECK(!ld2410_gate_is_valid(9U));
    CHECK(!ld2410_max_gate_is_valid(1U));
    CHECK(ld2410_max_gate_is_valid(2U));
    CHECK(ld2410_max_gate_is_valid(8U));
    CHECK(!ld2410_max_gate_is_valid(9U));
    CHECK(ld2410_sensitivity_is_valid(0U));
    CHECK(ld2410_sensitivity_is_valid(100U));
    CHECK(!ld2410_sensitivity_is_valid(101U));
    return true;
}

static bool test_sensitivity_parameter_payload(void)
{
    const ld2410_parameter_write_t parameters[] = {
        {.parameter = 0x0000U, .value = 3U},
        {.parameter = 0x0001U, .value = 40U},
        {.parameter = 0x0002U, .value = 40U},
    };
    static const uint8_t expected[] = {
        0x00U, 0x00U, 0x03U, 0x00U, 0x00U, 0x00U,
        0x01U, 0x00U, 0x28U, 0x00U, 0x00U, 0x00U,
        0x02U, 0x00U, 0x28U, 0x00U, 0x00U, 0x00U,
    };
    uint8_t payload[sizeof(expected)];
    uint8_t frame[LD2410_MAX_COMMAND_FRAME_SIZE];
    CHECK(ld2410_build_parameter_values(payload, sizeof(payload), parameters,
                                         sizeof(parameters) / sizeof(parameters[0])) ==
          sizeof(expected));
    CHECK(memcmp(payload, expected, sizeof(expected)) == 0);
    CHECK(ld2410_build_command_frame(frame, sizeof(frame),
                                     LD2410_COMMAND_SET_SENSITIVITY,
                                     payload, sizeof(payload)) != 0U);
    CHECK(frame[6] == 0x64U && frame[7] == 0x00U);
    CHECK(ld2410_build_parameter_values(payload, sizeof(payload) - 1U,
                                         parameters, 3U) == 0U);
    return true;
}

static bool test_configuration_parameter_payload(void)
{
    const ld2410_parameter_write_t parameters[] = {
        {.parameter = 0x0000U, .value = 8U},
        {.parameter = 0x0001U, .value = 7U},
        {.parameter = 0x0002U, .value = 5U},
    };
    static const uint8_t expected[] = {
        0x00U, 0x00U, 0x08U, 0x00U, 0x00U, 0x00U,
        0x01U, 0x00U, 0x07U, 0x00U, 0x00U, 0x00U,
        0x02U, 0x00U, 0x05U, 0x00U, 0x00U, 0x00U,
    };
    uint8_t payload[sizeof(expected)];
    uint8_t frame[LD2410_MAX_COMMAND_FRAME_SIZE];
    CHECK(ld2410_build_parameter_values(payload, sizeof(payload), parameters,
                                         sizeof(parameters) / sizeof(parameters[0])) ==
          sizeof(expected));
    CHECK(memcmp(payload, expected, sizeof(expected)) == 0);
    CHECK(ld2410_build_command_frame(frame, sizeof(frame),
                                     LD2410_COMMAND_SET_PARAMETERS,
                                     payload, sizeof(payload)) != 0U);
    CHECK(frame[6] == 0x60U && frame[7] == 0x00U);
    return true;
}

static bool test_decode_parameter_ack(void)
{
    ld2410_ack_data_t ack = {
        .command = 0x0161U,
        .status = 0U,
        .payload_length = 28U,
        .payload = {
            0x61U, 0x01U, 0x00U, 0x00U, 0xaaU, 0x08U, 0x08U, 0x07U,
            20U, 21U, 22U, 23U, 24U, 25U, 26U, 27U, 28U,
            30U, 31U, 32U, 33U, 34U, 35U, 36U, 37U, 38U,
            0x05U, 0x00U,
        },
    };
    ld2410_parameters_t parameters;
    CHECK(ld2410_decode_parameters_ack(&ack, &parameters));
    CHECK(parameters.max_moving_gate == 8U);
    CHECK(parameters.max_stationary_gate == 7U);
    CHECK(parameters.moving_sensitivity[0] == 20U);
    CHECK(parameters.moving_sensitivity[8] == 28U);
    CHECK(parameters.stationary_sensitivity[0] == 30U);
    CHECK(parameters.stationary_sensitivity[8] == 38U);
    CHECK(parameters.presence_clear_timeout_seconds == 5U);
    ack.payload[4] = 0U;
    CHECK(!ld2410_decode_parameters_ack(&ack, &parameters));
    return true;
}

static bool test_decode_firmware_ack(void)
{
    ld2410_ack_data_t ack = {
        .command = 0x01a0U,
        .status = 0U,
        .payload_length = 12U,
        .payload = {
            0xa0U, 0x01U, 0x00U, 0x00U, 0x00U, 0x00U,
            0x02U, 0x01U, 0x16U, 0x24U, 0x06U, 0x22U,
        },
    };
    ld2410_firmware_version_t version;
    CHECK(ld2410_decode_firmware_ack(&ack, &version));
    CHECK(version.type == 0U);
    CHECK(version.major == 1U);
    CHECK(version.minor == 2U);
    CHECK(version.bugfix == 0x22062416UL);
    ack.payload_length = 11U;
    CHECK(!ld2410_decode_firmware_ack(&ack, &version));
    return true;
}

static bool test_ack_matching(void)
{
    ld2410_ack_data_t ack = {.command = 0x0162U, .status = 0U};
    CHECK(ld2410_ack_matches(0x0062U, &ack));
    ack.command = 0x0163U;
    CHECK(!ld2410_ack_matches(0x0062U, &ack));
    ack.command = 0x0162U;
    ack.status = 1U;
    CHECK(!ld2410_ack_matches(0x0062U, &ack));
    CHECK(!ld2410_ack_matches(0x0062U, NULL));
    return true;
}

static bool test_retry_decisions(void)
{
    CHECK(ld2410_command_should_retry(LD2410_COMMAND_TIMEOUT, 1U, 3U));
    CHECK(ld2410_command_should_retry(LD2410_COMMAND_TRANSPORT_ERROR, 2U, 3U));
    CHECK(!ld2410_command_should_retry(LD2410_COMMAND_TIMEOUT, 3U, 3U));
    CHECK(!ld2410_command_should_retry(LD2410_COMMAND_REJECTED, 1U, 3U));
    CHECK(!ld2410_command_should_retry(LD2410_COMMAND_SUCCEEDED, 1U, 3U));
    CHECK(!ld2410_command_should_retry(LD2410_COMMAND_TIMEOUT, 0U, 0U));
    return true;
}

static bool test_online_offline_state(void)
{
    ld2410_link_state_t state;
    ld2410_link_state_init(&state, 3000U);
    CHECK(!state.online);
    CHECK(!state.has_valid_frame);
    CHECK(ld2410_link_on_valid_frame(&state, 100U) == LD2410_LINK_BECAME_ONLINE);
    CHECK(state.online);
    CHECK(state.last_valid_frame_ms == 100U);
    CHECK(ld2410_link_on_valid_frame(&state, 200U) == LD2410_LINK_UNCHANGED);
    CHECK(ld2410_link_poll(&state, 3199U) == LD2410_LINK_UNCHANGED);
    CHECK(ld2410_link_poll(&state, 3200U) == LD2410_LINK_BECAME_OFFLINE);
    CHECK(!state.online);
    CHECK(ld2410_link_poll(&state, 9000U) == LD2410_LINK_UNCHANGED);
    CHECK(ld2410_link_on_valid_frame(&state, 9001U) == LD2410_LINK_BECAME_ONLINE);
    return true;
}

static bool test_online_state_handles_clock_wrap(void)
{
    ld2410_link_state_t state;
    ld2410_link_state_init(&state, 32U);
    CHECK(ld2410_link_on_valid_frame(&state, UINT32_MAX - 15U) ==
          LD2410_LINK_BECAME_ONLINE);
    CHECK(ld2410_link_poll(&state, 15U) == LD2410_LINK_UNCHANGED);
    CHECK(ld2410_link_poll(&state, 16U) == LD2410_LINK_BECAME_OFFLINE);
    return true;
}

int main(void)
{
    const struct {
        const char *name;
        bool (*run)(void);
    } tests[] = {
        {"command frame", test_build_command_frame},
        {"frame bounds", test_frame_construction_bounds},
        {"parameter bounds", test_parameter_bounds},
        {"sensitivity payload", test_sensitivity_parameter_payload},
        {"configuration payload", test_configuration_parameter_payload},
        {"parameter ACK decode", test_decode_parameter_ack},
        {"firmware ACK decode", test_decode_firmware_ack},
        {"ACK matching", test_ack_matching},
        {"retry decisions", test_retry_decisions},
        {"online/offline state", test_online_offline_state},
        {"clock wrap", test_online_state_handles_clock_wrap},
    };
    for (size_t i = 0U; i < sizeof(tests) / sizeof(tests[0]); ++i) {
        if (!tests[i].run()) {
            return 1;
        }
        printf("PASS: %s\n", tests[i].name);
    }
    puts("All 11 LD2410 driver-core tests passed.");
    return 0;
}
