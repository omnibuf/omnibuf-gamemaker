#ifndef OMNIBUF_GM_H
#define OMNIBUF_GM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Export macro for GameMaker native extension ABI */
#if defined(_WIN32) || defined(__CYGWIN__)
#if defined(OMNIBUF_GM_BUILDING_DLL)
#define OMNIBUF_GM_EXPORT __declspec(dllexport)
#else
#define OMNIBUF_GM_EXPORT
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define OMNIBUF_GM_EXPORT __attribute__((visibility("default")))
#else
#define OMNIBUF_GM_EXPORT
#endif

/* =========================================================================
 * OmniBuf v1 DRAFT-1 Wire Constants (must match scr_omnibuf_wire.gml)
 * ========================================================================= */

#define OB_SPEC_VERSION "v1 DRAFT-1"
#define OB_GM_VERSION "0.1.0"

#define OB_MAX_NESTING_DEPTH 32u
#define OB_MAX_FIELD_NUM 536870911u
#define OB_MAX_MESSAGE_BYTES (64u * 1024u * 1024u)
#define OB_MAX_TOTAL_ELEMENTS (16u * 1024u * 1024u)
#define OB_ARENA_MAX_OVERFLOW_BYTES OB_MAX_MESSAGE_BYTES

#define OB_WIRE_UINT 0u
#define OB_WIRE_SINT 1u
#define OB_WIRE_BOOL_FALSE 2u
#define OB_WIRE_BOOL_TRUE 3u
#define OB_WIRE_FIXED32 4u
#define OB_WIRE_FIXED64 5u
#define OB_WIRE_SFIXED32 6u
#define OB_WIRE_SFIXED64 7u
#define OB_WIRE_FLOAT32 8u
#define OB_WIRE_FLOAT64 9u
#define OB_WIRE_STRING 10u
#define OB_WIRE_BYTES 11u
#define OB_WIRE_SUBMSG 12u
#define OB_WIRE_ARRAY 13u
#define OB_WIRE_MAP 14u
#define OB_WIRE_EXTENDED 15u

/* Pre-encoded 1-byte tag for Field #0 (WireSubMsg = 12): (12 << 1) | 1 = 0x19 */
#define OB_FIELD0_TAG_BYTE 0x19u

/* Error codes */
typedef enum ob_status {
    OB_OK = 0,
    OB_ERR_TRUNCATED = 1,
    OB_ERR_RESERVED_VARINT = 2,
    OB_ERR_INVALID_TAG = 3,
    OB_ERR_INVALID_UTF8 = 4,
    OB_ERR_INVALID_BOOL = 5,
    OB_ERR_INVALID_CONTAINER = 6,
    OB_ERR_DEPTH_EXCEEDED = 7,
    OB_ERR_TRAILING_BYTES = 8,
    OB_ERR_FIELD0_INVALID = 9,
    OB_ERR_WIRE_EXTENDED = 10,
    OB_ERR_SHAPE_MISMATCH = 11,
    OB_ERR_NAME_COLLISION = 12,
    OB_ERR_NON_FINITE_FLOAT = 13,
    OB_ERR_LIMIT_EXCEEDED = 14,
    OB_ERR_JSON_SYNTAX = 15,
    OB_ERR_BUFFER_TOO_SMALL = 16,
    OB_ERR_OUT_OF_MEMORY = 17,
    OB_ERR_INVALID_ARG = 18
} ob_status_t;

const char *ob_status_string(ob_status_t status);

/* =========================================================================
 * Growable Byte Buffer (single-pass length backpatching)
 * ========================================================================= */

typedef struct ob_buf {
    uint8_t *data;
    size_t len;
    size_t cap;
    bool oom;
} ob_buf_t;

void ob_buf_init(ob_buf_t *b);
void ob_buf_free(ob_buf_t *b);
void ob_buf_reset(ob_buf_t *b);
bool ob_buf_reserve(ob_buf_t *b, size_t additional);
bool ob_buf_push(ob_buf_t *b, uint8_t byte);
bool ob_buf_append(ob_buf_t *b, const void *src, size_t len);
bool ob_buf_append_str(ob_buf_t *b, const char *s);
bool ob_buf_append_varint(ob_buf_t *b, uint64_t v);
bool ob_buf_append_tag(ob_buf_t *b, uint32_t field_num, uint8_t wire_type);
bool ob_buf_append_u32_le(ob_buf_t *b, uint32_t v);
bool ob_buf_append_u64_le(ob_buf_t *b, uint64_t v);
bool ob_buf_append_f32_le(ob_buf_t *b, float v);
bool ob_buf_append_f64_le(ob_buf_t *b, double v);
bool ob_buf_append_string_payload(ob_buf_t *b, const char *s, size_t len);
bool ob_buf_append_bytes_payload(ob_buf_t *b, const uint8_t *p, size_t len);
size_t ob_buf_begin_container(ob_buf_t *b);
bool ob_buf_end_container(ob_buf_t *b, size_t len_pos);

/* =========================================================================
 * Wire Primitives (zero-malloc)
 * ========================================================================= */

size_t ob_varint_size(uint64_t v);
size_t ob_varint_encode(uint64_t v, uint8_t out[9]);
size_t ob_varint_decode(const uint8_t *buf, size_t len, uint64_t *out, ob_status_t *err);

uint64_t ob_zigzag_encode(int64_t n);
int64_t ob_zigzag_decode(uint64_t u);

uint32_t ob_read_u32_le(const uint8_t *p);
uint64_t ob_read_u64_le(const uint8_t *p);
uint32_t ob_f32_to_bits(float f);
float ob_bits_to_f32(uint32_t bits);
uint64_t ob_f64_to_bits(double d);
double ob_bits_to_f64(uint64_t bits);

bool ob_valid_utf8(const uint8_t *buf, size_t len);
bool ob_is_valid_map_key_wt(uint8_t wt);
bool ob_is_valid_map_val_wt(uint8_t wt);

typedef struct ob_array_hdr {
    uint8_t elem_wt;
    size_t count;
    size_t body_pos;
} ob_array_hdr_t;

typedef struct ob_map_hdr {
    uint8_t key_wt;
    uint8_t val_wt;
    size_t count;
    size_t body_pos;
} ob_map_hdr_t;

typedef struct ob_decode_state {
    uint32_t max_depth;
    size_t max_message_bytes;
    size_t max_total_elements;
    size_t total_elements;
} ob_decode_state_t;

void ob_decode_state_init(ob_decode_state_t *st);
bool ob_parse_array_header(const uint8_t *body, size_t body_len, ob_array_hdr_t *hdr);
bool ob_parse_map_header(const uint8_t *body, size_t body_len, ob_map_hdr_t *hdr);
ob_status_t ob_skip_value_fast(const uint8_t *buf, size_t len, size_t pos, uint8_t wt,
                               size_t *next_pos);
ob_status_t ob_validate_value(const uint8_t *buf, size_t len, size_t pos, uint8_t wt,
                              uint32_t depth, ob_decode_state_t *st, size_t *next_pos);
ob_status_t ob_validate_field0(const uint8_t *buf, size_t len, size_t pos, uint8_t wt,
                               uint32_t depth, ob_decode_state_t *st, size_t *next_pos);
ob_status_t ob_validate_message(const uint8_t *buf, size_t len, uint32_t depth,
                                ob_decode_state_t *st);

/* =========================================================================
 * Opaque Lazy View & In-Place Field Splicing (zero-decode header-hopping)
 * ========================================================================= */

typedef struct ob_opaque_field {
    uint32_t field_num;
    uint8_t wire_type;
    size_t tag_offset;
    size_t payload_offset;
    size_t end_offset;
} ob_opaque_field_t;

/* Finds the last occurrence of field_num using fast header hopping. */
bool ob_opaque_find_field(const uint8_t *packet, size_t packet_len, uint32_t field_num,
                          ob_opaque_field_t *out);

/* Single-pass multi-field header-hop lookup (populates found[i] and out[i] for each field_nums[i]). */
bool ob_opaque_find_two(const uint8_t *packet, size_t packet_len, uint32_t fnum_a,
                        ob_opaque_field_t *out_a, bool *found_a, uint32_t fnum_b,
                        ob_opaque_field_t *out_b, bool *found_b, bool *dup_b);

bool ob_opaque_get_u64(const uint8_t *packet, size_t packet_len, uint32_t field_num, uint64_t *out);
bool ob_opaque_get_string(const uint8_t *packet, size_t packet_len, uint32_t field_num,
                          const uint8_t **ptr_out, size_t *len_out);
bool ob_opaque_get_submsg(const uint8_t *packet, size_t packet_len, uint32_t field_num,
                          const uint8_t **ptr_out, size_t *len_out);

/* Replaces all occurrences of field_num with raw_replacement (complete encoded field bytes,
 * or empty when raw_replacement_len == 0 to remove the field). Appends if not found. */
ob_status_t ob_opaque_splice(const uint8_t *packet, size_t packet_len, uint32_t field_num,
                             const uint8_t *raw_replacement, size_t raw_replacement_len,
                             ob_buf_t *out);

/* Single-pass nested splice: replaces inner_fnum inside outer_fnum (WireSubMsg) with
 * inner_repl, re-encoding only outer_fnum's length varint and copying all sibling fields
 * verbatim with zero intermediate allocations. */
ob_status_t ob_opaque_splice_submsg_field(const uint8_t *packet, size_t packet_len,
                                          uint32_t outer_fnum, uint32_t inner_fnum,
                                          const uint8_t *inner_repl, size_t inner_repl_len,
                                          ob_buf_t *out);

/* =========================================================================
 * Blind Decoder & Canonical JSON Bridge (with Field #0 pre-scan)
 * ========================================================================= */

/* Decodes packet without a schema and writes canonical RFC 8259 JSON to json_out.
 * Returns OB_ERR_NON_FINITE_FLOAT if packet is valid wire format but contains NaN/Inf. */
ob_status_t ob_blind_decode_json(const uint8_t *packet, size_t packet_len, ob_buf_t *json_out);

/* Encodes a JSON object into OmniBuf wire format (optionally emitting Field #0 SchemaMeta). */
ob_status_t ob_blind_encode_json(const char *json_str, size_t json_len, bool self_describing,
                                 ob_buf_t *wire_out);

/* =========================================================================
 * Canonical Struct Codecs (PeerUpdate, TestAllTypes, TreeNode, NestedCluster)
 * ========================================================================= */

typedef struct ob_str {
    char *data;
    size_t len;
} ob_str_t;

typedef struct ob_bytes {
    uint8_t *data;
    size_t len;
} ob_bytes_t;

typedef struct ob_map_str_u64_entry {
    ob_str_t key;
    uint64_t val;
} ob_map_str_u64_entry_t;

typedef struct ob_map_str_u64 {
    ob_map_str_u64_entry_t *items;
    size_t len;
    size_t cap;
} ob_map_str_u64_t;

typedef struct ob_location {
    ob_str_t region;
    ob_str_t datacenter;
    ob_str_t city;
    uint32_t rack;
    float latitude;
    float longitude;
} ob_location_t;

typedef struct ob_neighbor {
    uint32_t peer_asn;
    ob_str_t router;
    uint32_t latency_us;
    bool established;
} ob_neighbor_t;

typedef struct ob_peer_update {
    uint32_t asn;
    ob_str_t router_id;
    bool active;
    uint64_t uptime_sec;
    int32_t rssi_dbm;
    double cpu_load;
    ob_str_t *tags;
    size_t tags_len;
    uint32_t *prefixes;
    size_t prefixes_len;
    bool has_location;
    ob_location_t location;
    ob_neighbor_t *neighbors;
    size_t neighbors_len;
    uint64_t sequence;
} ob_peer_update_t;

typedef struct ob_all_types_submsg {
    uint32_t id;
    ob_str_t label;
    bool flag;
    int64_t score;
} ob_all_types_submsg_t;

typedef struct ob_test_all_types {
    uint32_t f1_uint32;
    uint64_t f2_uint64;
    int32_t f3_sint32;
    int64_t f4_sint64;
    bool f5_bool;
    ob_str_t f6_string;
    ob_bytes_t f7_bytes;
    bool has_f8_sub_msg;
    ob_all_types_submsg_t f8_sub_msg;
    ob_str_t *f9_string_arr;
    size_t f9_string_arr_len;
    uint32_t *f10_uint32_arr;
    size_t f10_uint32_arr_len;
    ob_all_types_submsg_t *f11_sub_msg_arr;
    size_t f11_sub_msg_arr_len;
    ob_map_str_u64_t f12_map_str_uint;
    float f13_float32;
    double f14_float64;
    uint32_t f15_fixed32;
    uint64_t f16_fixed64;
    ob_str_t f20_overflow_str;
} ob_test_all_types_t;

typedef struct ob_tree_node ob_tree_node_t;
struct ob_tree_node {
    uint32_t id;
    ob_str_t name;
    int64_t weight;
    ob_tree_node_t *primary;
    bool has_children;
    ob_tree_node_t *children;
    size_t children_len;
    bool has_branches;
    ob_tree_node_t **branches;
    size_t branches_len;
    bool has_labels;
    ob_map_str_u64_t labels;
};

typedef struct ob_nested_nic {
    uint32_t if_index;
    ob_str_t mac;
    uint32_t *ips;
    size_t ips_len;
} ob_nested_nic_t;

typedef struct ob_nested_server {
    uint32_t server_id;
    ob_str_t hostname;
    ob_nested_nic_t *nics;
    size_t nics_len;
} ob_nested_server_t;

typedef struct ob_nested_rack {
    uint32_t rack_id;
    ob_str_t zone;
    ob_nested_server_t *servers;
    size_t servers_len;
} ob_nested_rack_t;

typedef struct ob_nested_cluster {
    ob_str_t cluster_name;
    ob_nested_rack_t *racks;
    size_t racks_len;
    uint64_t epoch;
} ob_nested_cluster_t;

void ob_peer_update_free(ob_peer_update_t *m);
ob_status_t ob_peer_update_decode(const uint8_t *data, size_t len, ob_peer_update_t *out);
ob_status_t ob_peer_update_encode(const ob_peer_update_t *m, bool self_describing, ob_buf_t *out);
ob_status_t ob_location_encode(const ob_location_t *loc, ob_buf_t *out);

/* Stack-backed bump arena with tracked heap overflow for zero-malloc view decoding. */
typedef struct ob_arena {
    uint8_t *buf;
    size_t pos;
    size_t cap;
    void **overflow;
    size_t overflow_len;
    size_t overflow_cap;
    size_t overflow_bytes;
} ob_arena_t;

void ob_arena_init(ob_arena_t *a, uint8_t *backing, size_t backing_cap);
void ob_arena_reset(ob_arena_t *a);
void ob_arena_free(ob_arena_t *a);
void *ob_arena_alloc(ob_arena_t *a, size_t size, size_t align);

/* Zero-copy borrowed views into an OmniBuf packet buffer (valid while packet stays alive). */
typedef struct ob_str_view {
    const char *data;
    size_t len;
} ob_str_view_t;

typedef struct ob_location_view {
    ob_str_view_t region;
    ob_str_view_t datacenter;
    ob_str_view_t city;
    uint32_t rack;
    float latitude;
    float longitude;
} ob_location_view_t;

typedef struct ob_neighbor_view {
    uint32_t peer_asn;
    ob_str_view_t router;
    uint32_t latency_us;
    bool established;
} ob_neighbor_view_t;

typedef struct ob_peer_update_view {
    uint32_t asn;
    ob_str_view_t router_id;
    bool active;
    uint64_t uptime_sec;
    int32_t rssi_dbm;
    double cpu_load;
    ob_str_view_t *tags;
    size_t tags_len;
    uint32_t *prefixes;
    size_t prefixes_len;
    bool has_location;
    ob_location_view_t location;
    ob_neighbor_view_t *neighbors;
    size_t neighbors_len;
    uint64_t sequence;
} ob_peer_update_view_t;

ob_status_t ob_peer_update_decode_view(const uint8_t *data, size_t len, ob_arena_t *arena,
                                       ob_peer_update_view_t *out);

void ob_test_all_types_free(ob_test_all_types_t *m);
ob_status_t ob_test_all_types_decode(const uint8_t *data, size_t len, ob_test_all_types_t *out);
ob_status_t ob_test_all_types_encode(const ob_test_all_types_t *m, bool self_describing,
                                     ob_buf_t *out);

void ob_tree_node_free(ob_tree_node_t *m);
ob_status_t ob_tree_node_decode(const uint8_t *data, size_t len, ob_tree_node_t *out);
ob_status_t ob_tree_node_encode(const ob_tree_node_t *m, bool self_describing, ob_buf_t *out);

void ob_nested_cluster_free(ob_nested_cluster_t *m);
ob_status_t ob_nested_cluster_decode(const uint8_t *data, size_t len, ob_nested_cluster_t *out);
ob_status_t ob_nested_cluster_encode(const ob_nested_cluster_t *m, bool self_describing,
                                     ob_buf_t *out);

/* =========================================================================
 * GameMaker Native Extension FFI ABI (double / const char* / buffer_get_address)
 * ========================================================================= */

OMNIBUF_GM_EXPORT const char *omnibuf_gm_version(void);
OMNIBUF_GM_EXPORT const char *omnibuf_gm_last_error(void);
OMNIBUF_GM_EXPORT double omnibuf_gm_validate(const char *buf_ptr, double buf_len);
OMNIBUF_GM_EXPORT const char *omnibuf_gm_decode_blind_json(const char *buf_ptr, double buf_len);
OMNIBUF_GM_EXPORT double omnibuf_gm_decode_blind_json_into(const char *in_ptr, double in_len,
                                                           char *out_ptr, double out_cap);
OMNIBUF_GM_EXPORT double omnibuf_gm_encode_blind_json(const char *json_str, char *out_ptr,
                                                      double out_cap, double self_describing);
OMNIBUF_GM_EXPORT double omnibuf_gm_opaque_has_field(const char *buf_ptr, double buf_len,
                                                     double field_num);
OMNIBUF_GM_EXPORT double omnibuf_gm_opaque_field_offset(const char *buf_ptr, double buf_len,
                                                        double field_num);
OMNIBUF_GM_EXPORT double omnibuf_gm_opaque_field_wire_type(const char *buf_ptr, double buf_len,
                                                           double field_num);
OMNIBUF_GM_EXPORT double omnibuf_gm_opaque_splice(const char *in_ptr, double in_len,
                                                  double field_num, const char *replacement_ptr,
                                                  double replacement_len, char *out_ptr,
                                                  double out_cap);
OMNIBUF_GM_EXPORT double omnibuf_gm_varint_encode(double value, char *out_ptr, double out_cap);
OMNIBUF_GM_EXPORT double omnibuf_gm_varint_decode(const char *buf_ptr, double buf_len);

#ifdef __cplusplus
}
#endif

#endif /* OMNIBUF_GM_H */
