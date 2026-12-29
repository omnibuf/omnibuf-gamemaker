/* Generated for protobuf-c v1.5.2 from omnibuf/bench/peer.proto (syntax = "proto3") */
/* Do not modify by hand unless peer.proto changes. */

#define PROTOBUF_C__NO_DEPRECATED
#include "peer.pb-c.h"

void omnibuf__bench__location__init(Omnibuf__Bench__Location *message) {
    static const Omnibuf__Bench__Location init_value = OMNIBUF__BENCH__LOCATION__INIT;
    *message = init_value;
}
size_t omnibuf__bench__location__get_packed_size(const Omnibuf__Bench__Location *message) {
    assert(message->base.descriptor == &omnibuf__bench__location__descriptor);
    return protobuf_c_message_get_packed_size((const ProtobufCMessage *)(message));
}
size_t omnibuf__bench__location__pack(const Omnibuf__Bench__Location *message, uint8_t *out) {
    assert(message->base.descriptor == &omnibuf__bench__location__descriptor);
    return protobuf_c_message_pack((const ProtobufCMessage *)message, out);
}
size_t omnibuf__bench__location__pack_to_buffer(const Omnibuf__Bench__Location *message,
                                                ProtobufCBuffer *buffer) {
    assert(message->base.descriptor == &omnibuf__bench__location__descriptor);
    return protobuf_c_message_pack_to_buffer((const ProtobufCMessage *)message, buffer);
}
Omnibuf__Bench__Location *omnibuf__bench__location__unpack(ProtobufCAllocator *allocator,
                                                           size_t len, const uint8_t *data) {
    return (Omnibuf__Bench__Location *)protobuf_c_message_unpack(
        &omnibuf__bench__location__descriptor, allocator, len, data);
}
void omnibuf__bench__location__free_unpacked(Omnibuf__Bench__Location *message,
                                             ProtobufCAllocator *allocator) {
    if (!message)
        return;
    assert(message->base.descriptor == &omnibuf__bench__location__descriptor);
    protobuf_c_message_free_unpacked((ProtobufCMessage *)message, allocator);
}

void omnibuf__bench__neighbor__init(Omnibuf__Bench__Neighbor *message) {
    static const Omnibuf__Bench__Neighbor init_value = OMNIBUF__BENCH__NEIGHBOR__INIT;
    *message = init_value;
}
size_t omnibuf__bench__neighbor__get_packed_size(const Omnibuf__Bench__Neighbor *message) {
    assert(message->base.descriptor == &omnibuf__bench__neighbor__descriptor);
    return protobuf_c_message_get_packed_size((const ProtobufCMessage *)(message));
}
size_t omnibuf__bench__neighbor__pack(const Omnibuf__Bench__Neighbor *message, uint8_t *out) {
    assert(message->base.descriptor == &omnibuf__bench__neighbor__descriptor);
    return protobuf_c_message_pack((const ProtobufCMessage *)message, out);
}
size_t omnibuf__bench__neighbor__pack_to_buffer(const Omnibuf__Bench__Neighbor *message,
                                                ProtobufCBuffer *buffer) {
    assert(message->base.descriptor == &omnibuf__bench__neighbor__descriptor);
    return protobuf_c_message_pack_to_buffer((const ProtobufCMessage *)message, buffer);
}
Omnibuf__Bench__Neighbor *omnibuf__bench__neighbor__unpack(ProtobufCAllocator *allocator,
                                                           size_t len, const uint8_t *data) {
    return (Omnibuf__Bench__Neighbor *)protobuf_c_message_unpack(
        &omnibuf__bench__neighbor__descriptor, allocator, len, data);
}
void omnibuf__bench__neighbor__free_unpacked(Omnibuf__Bench__Neighbor *message,
                                             ProtobufCAllocator *allocator) {
    if (!message)
        return;
    assert(message->base.descriptor == &omnibuf__bench__neighbor__descriptor);
    protobuf_c_message_free_unpacked((ProtobufCMessage *)message, allocator);
}

void omnibuf__bench__peer_update__init(Omnibuf__Bench__PeerUpdate *message) {
    static const Omnibuf__Bench__PeerUpdate init_value = OMNIBUF__BENCH__PEER_UPDATE__INIT;
    *message = init_value;
}
size_t omnibuf__bench__peer_update__get_packed_size(const Omnibuf__Bench__PeerUpdate *message) {
    assert(message->base.descriptor == &omnibuf__bench__peer_update__descriptor);
    return protobuf_c_message_get_packed_size((const ProtobufCMessage *)(message));
}
size_t omnibuf__bench__peer_update__pack(const Omnibuf__Bench__PeerUpdate *message, uint8_t *out) {
    assert(message->base.descriptor == &omnibuf__bench__peer_update__descriptor);
    return protobuf_c_message_pack((const ProtobufCMessage *)message, out);
}
size_t omnibuf__bench__peer_update__pack_to_buffer(const Omnibuf__Bench__PeerUpdate *message,
                                                   ProtobufCBuffer *buffer) {
    assert(message->base.descriptor == &omnibuf__bench__peer_update__descriptor);
    return protobuf_c_message_pack_to_buffer((const ProtobufCMessage *)message, buffer);
}
Omnibuf__Bench__PeerUpdate *omnibuf__bench__peer_update__unpack(ProtobufCAllocator *allocator,
                                                                size_t len, const uint8_t *data) {
    return (Omnibuf__Bench__PeerUpdate *)protobuf_c_message_unpack(
        &omnibuf__bench__peer_update__descriptor, allocator, len, data);
}
void omnibuf__bench__peer_update__free_unpacked(Omnibuf__Bench__PeerUpdate *message,
                                                ProtobufCAllocator *allocator) {
    if (!message)
        return;
    assert(message->base.descriptor == &omnibuf__bench__peer_update__descriptor);
    protobuf_c_message_free_unpacked((ProtobufCMessage *)message, allocator);
}

static const ProtobufCFieldDescriptor omnibuf__bench__location__field_descriptors[6] = {
    {
        "region",
        1,
        PROTOBUF_C_LABEL_NONE,
        PROTOBUF_C_TYPE_STRING,
        0, /* quantifier_offset */
        offsetof(Omnibuf__Bench__Location, region),
        NULL,
        &protobuf_c_empty_string,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
    {
        "datacenter",
        2,
        PROTOBUF_C_LABEL_NONE,
        PROTOBUF_C_TYPE_STRING,
        0, /* quantifier_offset */
        offsetof(Omnibuf__Bench__Location, datacenter),
        NULL,
        &protobuf_c_empty_string,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
    {
        "city",
        3,
        PROTOBUF_C_LABEL_NONE,
        PROTOBUF_C_TYPE_STRING,
        0, /* quantifier_offset */
        offsetof(Omnibuf__Bench__Location, city),
        NULL,
        &protobuf_c_empty_string,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
    {
        "rack",
        4,
        PROTOBUF_C_LABEL_NONE,
        PROTOBUF_C_TYPE_UINT32,
        0, /* quantifier_offset */
        offsetof(Omnibuf__Bench__Location, rack),
        NULL,
        NULL,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
    {
        "latitude",
        5,
        PROTOBUF_C_LABEL_NONE,
        PROTOBUF_C_TYPE_FLOAT,
        0, /* quantifier_offset */
        offsetof(Omnibuf__Bench__Location, latitude),
        NULL,
        NULL,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
    {
        "longitude",
        6,
        PROTOBUF_C_LABEL_NONE,
        PROTOBUF_C_TYPE_FLOAT,
        0, /* quantifier_offset */
        offsetof(Omnibuf__Bench__Location, longitude),
        NULL,
        NULL,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
};
static const unsigned omnibuf__bench__location__field_indices_by_name[] = {
    2, /* field[2] = city */
    1, /* field[1] = datacenter */
    4, /* field[4] = latitude */
    5, /* field[5] = longitude */
    3, /* field[3] = rack */
    0, /* field[0] = region */
};
static const ProtobufCIntRange omnibuf__bench__location__number_ranges[1 + 1] = {
    {1, 0},
    {0, 6}
};
const ProtobufCMessageDescriptor omnibuf__bench__location__descriptor = {
    PROTOBUF_C__MESSAGE_DESCRIPTOR_MAGIC,
    "omnibuf.bench.Location",
    "Location",
    "Omnibuf__Bench__Location",
    "omnibuf.bench",
    sizeof(Omnibuf__Bench__Location),
    6,
    omnibuf__bench__location__field_descriptors,
    omnibuf__bench__location__field_indices_by_name,
    1,
    omnibuf__bench__location__number_ranges,
    (ProtobufCMessageInit)omnibuf__bench__location__init,
    NULL, NULL, NULL /* reserved[123] */
};

static const ProtobufCFieldDescriptor omnibuf__bench__neighbor__field_descriptors[4] = {
    {
        "peer_asn",
        1,
        PROTOBUF_C_LABEL_NONE,
        PROTOBUF_C_TYPE_UINT32,
        0, /* quantifier_offset */
        offsetof(Omnibuf__Bench__Neighbor, peer_asn),
        NULL,
        NULL,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
    {
        "router",
        2,
        PROTOBUF_C_LABEL_NONE,
        PROTOBUF_C_TYPE_STRING,
        0, /* quantifier_offset */
        offsetof(Omnibuf__Bench__Neighbor, router),
        NULL,
        &protobuf_c_empty_string,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
    {
        "latency_us",
        3,
        PROTOBUF_C_LABEL_NONE,
        PROTOBUF_C_TYPE_UINT32,
        0, /* quantifier_offset */
        offsetof(Omnibuf__Bench__Neighbor, latency_us),
        NULL,
        NULL,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
    {
        "established",
        4,
        PROTOBUF_C_LABEL_NONE,
        PROTOBUF_C_TYPE_BOOL,
        0, /* quantifier_offset */
        offsetof(Omnibuf__Bench__Neighbor, established),
        NULL,
        NULL,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
};
static const unsigned omnibuf__bench__neighbor__field_indices_by_name[] = {
    3, /* field[3] = established */
    2, /* field[2] = latency_us */
    0, /* field[0] = peer_asn */
    1, /* field[1] = router */
};
static const ProtobufCIntRange omnibuf__bench__neighbor__number_ranges[1 + 1] = {
    {1, 0},
    {0, 4}
};
const ProtobufCMessageDescriptor omnibuf__bench__neighbor__descriptor = {
    PROTOBUF_C__MESSAGE_DESCRIPTOR_MAGIC,
    "omnibuf.bench.Neighbor",
    "Neighbor",
    "Omnibuf__Bench__Neighbor",
    "omnibuf.bench",
    sizeof(Omnibuf__Bench__Neighbor),
    4,
    omnibuf__bench__neighbor__field_descriptors,
    omnibuf__bench__neighbor__field_indices_by_name,
    1,
    omnibuf__bench__neighbor__number_ranges,
    (ProtobufCMessageInit)omnibuf__bench__neighbor__init,
    NULL, NULL, NULL /* reserved[123] */
};

static const ProtobufCFieldDescriptor omnibuf__bench__peer_update__field_descriptors[11] = {
    {
        "asn",
        1,
        PROTOBUF_C_LABEL_NONE,
        PROTOBUF_C_TYPE_UINT32,
        0, /* quantifier_offset */
        offsetof(Omnibuf__Bench__PeerUpdate, asn),
        NULL,
        NULL,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
    {
        "router_id",
        2,
        PROTOBUF_C_LABEL_NONE,
        PROTOBUF_C_TYPE_STRING,
        0, /* quantifier_offset */
        offsetof(Omnibuf__Bench__PeerUpdate, router_id),
        NULL,
        &protobuf_c_empty_string,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
    {
        "active",
        3,
        PROTOBUF_C_LABEL_NONE,
        PROTOBUF_C_TYPE_BOOL,
        0, /* quantifier_offset */
        offsetof(Omnibuf__Bench__PeerUpdate, active),
        NULL,
        NULL,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
    {
        "uptime_sec",
        4,
        PROTOBUF_C_LABEL_NONE,
        PROTOBUF_C_TYPE_UINT64,
        0, /* quantifier_offset */
        offsetof(Omnibuf__Bench__PeerUpdate, uptime_sec),
        NULL,
        NULL,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
    {
        "rssi_dbm",
        5,
        PROTOBUF_C_LABEL_NONE,
        PROTOBUF_C_TYPE_SINT32,
        0, /* quantifier_offset */
        offsetof(Omnibuf__Bench__PeerUpdate, rssi_dbm),
        NULL,
        NULL,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
    {
        "cpu_load",
        6,
        PROTOBUF_C_LABEL_NONE,
        PROTOBUF_C_TYPE_DOUBLE,
        0, /* quantifier_offset */
        offsetof(Omnibuf__Bench__PeerUpdate, cpu_load),
        NULL,
        NULL,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
    {
        "tags",
        7,
        PROTOBUF_C_LABEL_REPEATED,
        PROTOBUF_C_TYPE_STRING,
        offsetof(Omnibuf__Bench__PeerUpdate, n_tags),
        offsetof(Omnibuf__Bench__PeerUpdate, tags),
        NULL,
        &protobuf_c_empty_string,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
    {
        "prefixes",
        8,
        PROTOBUF_C_LABEL_REPEATED,
        PROTOBUF_C_TYPE_UINT32,
        offsetof(Omnibuf__Bench__PeerUpdate, n_prefixes),
        offsetof(Omnibuf__Bench__PeerUpdate, prefixes),
        NULL,
        NULL,
        PROTOBUF_C_FIELD_FLAG_PACKED, /* flags */
        0, NULL, NULL                  /* reserved1,reserved2, etc */
    },
    {
        "location",
        9,
        PROTOBUF_C_LABEL_NONE,
        PROTOBUF_C_TYPE_MESSAGE,
        0, /* quantifier_offset */
        offsetof(Omnibuf__Bench__PeerUpdate, location),
        &omnibuf__bench__location__descriptor,
        NULL,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
    {
        "neighbors",
        10,
        PROTOBUF_C_LABEL_REPEATED,
        PROTOBUF_C_TYPE_MESSAGE,
        offsetof(Omnibuf__Bench__PeerUpdate, n_neighbors),
        offsetof(Omnibuf__Bench__PeerUpdate, neighbors),
        &omnibuf__bench__neighbor__descriptor,
        NULL,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
    {
        "sequence",
        11,
        PROTOBUF_C_LABEL_NONE,
        PROTOBUF_C_TYPE_UINT64,
        0, /* quantifier_offset */
        offsetof(Omnibuf__Bench__PeerUpdate, sequence),
        NULL,
        NULL,
        0,           /* flags */
        0, NULL, NULL /* reserved1,reserved2, etc */
    },
};
static const unsigned omnibuf__bench__peer_update__field_indices_by_name[] = {
    2,  /* field[2] = active */
    0,  /* field[0] = asn */
    5,  /* field[5] = cpu_load */
    8,  /* field[8] = location */
    9,  /* field[9] = neighbors */
    7,  /* field[7] = prefixes */
    1,  /* field[1] = router_id */
    4,  /* field[4] = rssi_dbm */
    10, /* field[10] = sequence */
    6,  /* field[6] = tags */
    3,  /* field[3] = uptime_sec */
};
static const ProtobufCIntRange omnibuf__bench__peer_update__number_ranges[1 + 1] = {
    {1, 0},
    {0, 11}
};
const ProtobufCMessageDescriptor omnibuf__bench__peer_update__descriptor = {
    PROTOBUF_C__MESSAGE_DESCRIPTOR_MAGIC,
    "omnibuf.bench.PeerUpdate",
    "PeerUpdate",
    "Omnibuf__Bench__PeerUpdate",
    "omnibuf.bench",
    sizeof(Omnibuf__Bench__PeerUpdate),
    11,
    omnibuf__bench__peer_update__field_descriptors,
    omnibuf__bench__peer_update__field_indices_by_name,
    1,
    omnibuf__bench__peer_update__number_ranges,
    (ProtobufCMessageInit)omnibuf__bench__peer_update__init,
    NULL, NULL, NULL /* reserved[123] */
};
