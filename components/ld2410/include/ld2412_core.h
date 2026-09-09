#ifndef LD2412_CORE_H
#define LD2412_CORE_H

#include "ld2410_driver_core.h"

#define LD2412_COMMAND_READ_BASIC 0x0012U
#define LD2412_COMMAND_SET_BASIC 0x0002U

typedef struct {
    uint8_t minimum_gate;
    uint8_t maximum_gate; /* inclusive index; wire maximum is exclusive */
    uint16_t timeout_seconds;
    uint8_t out_polarity;
} ld2412_basic_config_t;

bool ld2412_basic_config_valid(const ld2412_basic_config_t *config);
bool ld2412_decode_basic_config(const ld2410_ack_data_t *ack,
                                ld2412_basic_config_t *config);
bool ld2412_encode_basic_config(const ld2412_basic_config_t *config,
                                uint8_t value[5]);
#endif
