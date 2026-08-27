#ifndef LD2410_DRIVER_CORE_H
#define LD2410_DRIVER_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ld2410_parser.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LD2410_MAX_COMMAND_VALUE_SIZE 64U
#define LD2410_COMMAND_FRAME_OVERHEAD 12U
#define LD2410_MAX_COMMAND_FRAME_SIZE \
    (LD2410_MAX_COMMAND_VALUE_SIZE + LD2410_COMMAND_FRAME_OVERHEAD)

#define LD2410_COMMAND_ENTER_CONFIGURATION 0x00ffU
#define LD2410_COMMAND_EXIT_CONFIGURATION 0x00feU
#define LD2410_COMMAND_SET_PARAMETERS 0x0060U
#define LD2410_COMMAND_READ_PARAMETERS 0x0061U
#define LD2410_COMMAND_ENABLE_ENGINEERING 0x0062U
#define LD2410_COMMAND_DISABLE_ENGINEERING 0x0063U
#define LD2410_COMMAND_SET_SENSITIVITY 0x0064U
#define LD2410_COMMAND_READ_FIRMWARE 0x00a0U
#define LD2410_COMMAND_BLUETOOTH 0x00a4U
#define LD2410_COMMAND_FACTORY_RESET 0x00a2U
#define LD2410_COMMAND_RESTART 0x00a3U

typedef enum {
    LD2410_COMMAND_SUCCEEDED = 0,
    LD2410_COMMAND_TIMEOUT,
    LD2410_COMMAND_TRANSPORT_ERROR,
    LD2410_COMMAND_REJECTED
} ld2410_command_outcome_t;

typedef enum {
    LD2410_LINK_UNCHANGED = 0,
    LD2410_LINK_BECAME_ONLINE,
    LD2410_LINK_BECAME_OFFLINE
} ld2410_link_transition_t;

typedef struct {
    bool online;
    bool has_valid_frame;
    uint32_t last_valid_frame_ms;
    uint32_t offline_timeout_ms;
} ld2410_link_state_t;

typedef struct {
    uint8_t max_moving_gate;
    uint8_t max_stationary_gate;
    uint8_t moving_sensitivity[LD2410_GATE_COUNT];
    uint8_t stationary_sensitivity[LD2410_GATE_COUNT];
    uint16_t presence_clear_timeout_seconds;
} ld2410_parameters_t;

typedef struct {
    uint16_t type;
    uint8_t major;
    uint8_t minor;
    uint32_t bugfix;
} ld2410_firmware_version_t;

typedef struct {
    uint16_t parameter;
    uint32_t value;
} ld2410_parameter_write_t;

size_t ld2410_build_command_frame(uint8_t *frame,
                                  size_t capacity,
                                  uint16_t command,
                                  const uint8_t *value,
                                  size_t value_length);
size_t ld2410_build_parameter_values(uint8_t *output,
                                     size_t capacity,
                                     const ld2410_parameter_write_t *parameters,
                                     size_t parameter_count);

bool ld2410_gate_is_valid(uint8_t gate);
bool ld2410_max_gate_is_valid(uint8_t gate);
bool ld2410_sensitivity_is_valid(uint8_t sensitivity);
bool ld2410_ack_matches(uint16_t command, const ld2410_ack_data_t *ack);
bool ld2410_decode_parameters_ack(const ld2410_ack_data_t *ack,
                                  ld2410_parameters_t *out_parameters);
bool ld2410_decode_firmware_ack(const ld2410_ack_data_t *ack,
                                ld2410_firmware_version_t *out_version);
bool ld2410_command_should_retry(ld2410_command_outcome_t outcome,
                                 unsigned completed_attempts,
                                 unsigned max_attempts);

void ld2410_link_state_init(ld2410_link_state_t *state,
                            uint32_t offline_timeout_ms);
ld2410_link_transition_t ld2410_link_on_valid_frame(ld2410_link_state_t *state,
                                                     uint32_t now_ms);
ld2410_link_transition_t ld2410_link_poll(ld2410_link_state_t *state,
                                          uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif
