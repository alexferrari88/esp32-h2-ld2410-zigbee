import {Zcl} from 'zigbee-herdsman';
import * as m from 'zigbee-herdsman-converters/lib/modernExtend';

const clusterName = 'manuSpecificAlexRadar';
const unavailableDistance = 0xffff;

const confirmedNumeric = (args) => {
    const extension = m.numeric({...args, access: 'ALL'});
    return {
        ...extension,
        toZigbee: extension.toZigbee.map((converter) => ({
            ...converter,
            convertSet: async (...callArgs) => {
                await converter.convertSet(...callArgs);
                await new Promise((resolve) => setTimeout(resolve, 1000));
                await converter.convertGet(callArgs[0], callArgs[1], callArgs[3]);
            },
        })),
    };
};

const nullableDistance = (name, attribute, description) => m.numeric({
    name,
    cluster: clusterName,
    attribute,
    description,
    unit: 'cm',
    access: 'STATE_GET',
    reporting: false,
    valueMin: 0,
    valueMax: 1000,
    valueStep: 1,
    fzConvert: (model, msg) => {
        const value = msg.data[attribute];
        if (value === undefined) return;
        return {[name]: value === unavailableDistance ? null : value};
    },
});

// Keep the commissioned Zigbee model and filename stable through the radar swap.
export default {
    fingerprint: [{
        modelID: 'ESP32-H2-LD2410C',
        manufacturerName: 'Alex',
    }],
    model: 'ESP32-H2-LD2410C',
    vendor: 'Alex',
    description: 'ESP32-H2 Zigbee presence sensor with HLK-LD2412S radar (preserved device identity)',
    configure: async (device, coordinatorEndpoint) => {
        const endpoint = device.getEndpoint(1);
        await endpoint.bind(clusterName, coordinatorEndpoint);
        await endpoint.read(clusterName, [
            'presenceClearTimeout', 'minimumDistanceGate', 'maximumDistanceGate',
        ]);
    },
    extend: [
        m.deviceAddCustomCluster(clusterName, {
            name: clusterName,
            ID: 0xfc00,
            attributes: {
                movingTarget: {name: 'movingTarget', ID: 0x0000, type: Zcl.DataType.BOOLEAN},
                stationaryTarget: {name: 'stationaryTarget', ID: 0x0001, type: Zcl.DataType.BOOLEAN},
                movingDistance: {name: 'movingDistance', ID: 0x0002, type: Zcl.DataType.UINT16},
                stationaryDistance: {name: 'stationaryDistance', ID: 0x0003, type: Zcl.DataType.UINT16},
                detectionDistance: {name: 'detectionDistance', ID: 0x0004, type: Zcl.DataType.UINT16},
                movingEnergy: {name: 'movingEnergy', ID: 0x0005, type: Zcl.DataType.UINT8},
                stationaryEnergy: {name: 'stationaryEnergy', ID: 0x0006, type: Zcl.DataType.UINT8},
                presenceClearTimeout: {
                    name: 'presenceClearTimeout', ID: 0x0100, type: Zcl.DataType.UINT16, write: true,
                },
                minimumDistanceGate: {
                    name: 'minimumDistanceGate', ID: 0x0103, type: Zcl.DataType.UINT8, write: true,
                },
                maximumDistanceGate: {
                    name: 'maximumDistanceGate', ID: 0x0104, type: Zcl.DataType.UINT8, write: true,
                },
            },
            commands: {},
            commandsResponse: {},
        }),
        m.occupancy({reporting: false}),
        m.binary({
            name: 'moving_target',
            cluster: clusterName,
            attribute: 'movingTarget',
            valueOn: [true, 1],
            valueOff: [false, 0],
            description: 'Whether the radar currently detects a moving target',
            access: 'STATE_GET',
            reporting: false,
        }),
        m.binary({
            name: 'stationary_target',
            cluster: clusterName,
            attribute: 'stationaryTarget',
            valueOn: [true, 1],
            valueOff: [false, 0],
            description: 'Whether the radar currently detects a stationary target',
            access: 'STATE_GET',
            reporting: false,
        }),
        nullableDistance(
            'moving_target_distance', 'movingDistance',
            'Moving-target distance; unavailable when no moving target is present',
        ),
        nullableDistance(
            'stationary_target_distance', 'stationaryDistance',
            'Stationary-target distance; unavailable when no stationary target is present',
        ),
        nullableDistance(
            'detection_distance', 'detectionDistance',
            'Overall detection distance; unavailable when occupancy is clear',
        ),
        m.numeric({
            name: 'moving_energy',
            cluster: clusterName,
            attribute: 'movingEnergy',
            description: 'Dimensionless LD2412 moving-target signal energy',
            access: 'STATE_GET',
            reporting: false,
            valueMin: 0,
            valueMax: 100,
            valueStep: 1,
        }),
        m.numeric({
            name: 'stationary_energy',
            cluster: clusterName,
            attribute: 'stationaryEnergy',
            description: 'Dimensionless LD2412 stationary-target signal energy',
            access: 'STATE_GET',
            reporting: false,
            valueMin: 0,
            valueMax: 100,
            valueStep: 1,
        }),
        confirmedNumeric({
            name: 'presence_clear_timeout',
            cluster: clusterName,
            attribute: 'presenceClearTimeout',
            description: 'Seconds before presence clears after the radar no longer detects a target',
            unit: 's',
            reporting: false,
            valueMin: 5,
            valueMax: 65535,
            valueStep: 1,
        }),
        confirmedNumeric({
            name: 'minimum_distance_gate',
            cluster: clusterName,
            attribute: 'minimumDistanceGate',
            description: 'Nearest LD2412 distance gate, shared by moving and stationary detection',
            reporting: false,
            valueMin: 0,
            valueMax: 13,
            valueStep: 1,
        }),
        confirmedNumeric({
            name: 'maximum_distance_gate',
            cluster: clusterName,
            attribute: 'maximumDistanceGate',
            description: 'Farthest LD2412 distance gate (inclusive), shared by moving and stationary detection',
            reporting: false,
            valueMin: 0,
            valueMax: 13,
            valueStep: 1,
        }),
    ],
};
