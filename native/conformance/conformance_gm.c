#include "omnibuf_gm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CONF_WIRE_FORMAT_OMNIBUF 1u
#define CONF_WIRE_FORMAT_JSON 2u

#define CONF_TIER_ANNOTATED_STRUCT 3u
#define CONF_TIER_BLIND 4u

#define CONF_MAX_FRAME_BYTES (16u * 1024u * 1024u)

typedef struct conf_req {
    char *test_name;
    size_t test_name_len;
    char *message_type;
    size_t message_type_len;
    uint32_t tier;
    uint32_t requested_output_format;
    uint8_t *omnibuf_payload;
    size_t omnibuf_payload_len;
    char *json_payload;
    size_t json_payload_len;
    bool self_describing;
    bool test_opaque_splice;
    bool test_opaque_splice_shrink;
} conf_req_t;

typedef struct conf_resp {
    const char *parse_error;
    const char *serialize_error;
    const char *runtime_error;
    const char *skipped;
    ob_buf_t omnibuf_payload;
    ob_buf_t json_payload;
} conf_resp_t;

static void conf_req_free(conf_req_t *r) {
    free(r->test_name);
    free(r->message_type);
    free(r->omnibuf_payload);
    free(r->json_payload);
    memset(r, 0, sizeof(*r));
}

static bool copy_str_field(const uint8_t *src, size_t len, char **dst, size_t *dst_len) {
    char *p = (char *)malloc(len + 1u);
    if (p == NULL) {
        return false;
    }
    if (len > 0) {
        memcpy(p, src, len);
    }
    p[len] = '\0';
    free(*dst);
    *dst = p;
    *dst_len = len;
    return true;
}

static ob_status_t decode_conf_req(const uint8_t *data, size_t len, conf_req_t *req) {
    memset(req, 0, sizeof(*req));
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        ob_status_t err = OB_OK;
        size_t tn = ob_varint_decode(data + pos, len - pos, &tag, &err);
        if (tn == 0) {
            conf_req_free(req);
            return err;
        }
        pos += tn;
        uint32_t fnum = (uint32_t)(tag >> 4);
        uint8_t wt = (uint8_t)(tag & 0x0Fu);
        if (fnum == 0) {
            err = ob_skip_value_fast(data, len, pos, wt, &pos);
            if (err != OB_OK) {
                conf_req_free(req);
                return err;
            }
            continue;
        }
        switch (fnum) {
        case 1u:
        case 2u:
        case 6u: {
            uint64_t slen = 0;
            size_t vn = ob_varint_decode(data + pos, len - pos, &slen, &err);
            if (vn == 0 || slen > (uint64_t)(len - pos - vn)) {
                conf_req_free(req);
                return OB_ERR_TRUNCATED;
            }
            pos += vn;
            char **dst = (fnum == 1u)   ? &req->test_name
                         : (fnum == 2u) ? &req->message_type
                                        : &req->json_payload;
            size_t *dlen = (fnum == 1u)   ? &req->test_name_len
                           : (fnum == 2u) ? &req->message_type_len
                                          : &req->json_payload_len;
            if (!copy_str_field(data + pos, (size_t)slen, dst, dlen)) {
                conf_req_free(req);
                return OB_ERR_OUT_OF_MEMORY;
            }
            pos += (size_t)slen;
            break;
        }
        case 3u:
        case 4u: {
            uint64_t v = 0;
            size_t vn = ob_varint_decode(data + pos, len - pos, &v, &err);
            if (vn == 0) {
                conf_req_free(req);
                return err;
            }
            pos += vn;
            if (fnum == 3u) {
                req->tier = (uint32_t)v;
            } else {
                req->requested_output_format = (uint32_t)v;
            }
            break;
        }
        case 5u: {
            uint64_t blen = 0;
            size_t vn = ob_varint_decode(data + pos, len - pos, &blen, &err);
            if (vn == 0 || blen > (uint64_t)(len - pos - vn)) {
                conf_req_free(req);
                return OB_ERR_TRUNCATED;
            }
            pos += vn;
            free(req->omnibuf_payload);
            req->omnibuf_payload = NULL;
            req->omnibuf_payload_len = (size_t)blen;
            if (blen > 0) {
                req->omnibuf_payload = (uint8_t *)malloc((size_t)blen);
                if (req->omnibuf_payload == NULL) {
                    conf_req_free(req);
                    return OB_ERR_OUT_OF_MEMORY;
                }
                memcpy(req->omnibuf_payload, data + pos, (size_t)blen);
            }
            pos += (size_t)blen;
            break;
        }
        case 7u:
            req->self_describing = (wt == OB_WIRE_BOOL_TRUE);
            break;
        case 8u:
            req->test_opaque_splice = (wt == OB_WIRE_BOOL_TRUE);
            break;
        case 9u:
            req->test_opaque_splice_shrink = (wt == OB_WIRE_BOOL_TRUE);
            break;
        default:
            err = ob_skip_value_fast(data, len, pos, wt, &pos);
            if (err != OB_OK) {
                conf_req_free(req);
                return err;
            }
            break;
        }
    }
    return OB_OK;
}

static bool encode_conf_resp(const conf_resp_t *resp, ob_buf_t *out) {
    if (resp->parse_error != NULL && resp->parse_error[0] != '\0') {
        if (!ob_buf_append_tag(out, 1u, OB_WIRE_STRING) ||
            !ob_buf_append_string_payload(out, resp->parse_error, strlen(resp->parse_error))) {
            return false;
        }
    }
    if (resp->serialize_error != NULL && resp->serialize_error[0] != '\0') {
        if (!ob_buf_append_tag(out, 2u, OB_WIRE_STRING) ||
            !ob_buf_append_string_payload(out, resp->serialize_error,
                                          strlen(resp->serialize_error))) {
            return false;
        }
    }
    if (resp->runtime_error != NULL && resp->runtime_error[0] != '\0') {
        if (!ob_buf_append_tag(out, 3u, OB_WIRE_STRING) ||
            !ob_buf_append_string_payload(out, resp->runtime_error, strlen(resp->runtime_error))) {
            return false;
        }
    }
    if (resp->skipped != NULL && resp->skipped[0] != '\0') {
        if (!ob_buf_append_tag(out, 4u, OB_WIRE_STRING) ||
            !ob_buf_append_string_payload(out, resp->skipped, strlen(resp->skipped))) {
            return false;
        }
    }
    if (resp->omnibuf_payload.len > 0) {
        if (!ob_buf_append_tag(out, 5u, OB_WIRE_BYTES) ||
            !ob_buf_append_bytes_payload(out, resp->omnibuf_payload.data,
                                         resp->omnibuf_payload.len)) {
            return false;
        }
    }
    if (resp->json_payload.len > 0) {
        if (!ob_buf_append_tag(out, 6u, OB_WIRE_STRING) ||
            !ob_buf_append_string_payload(out, (const char *)resp->json_payload.data,
                                          resp->json_payload.len)) {
            return false;
        }
    }
    return true;
}

static void handle_blind(const conf_req_t *req, conf_resp_t *resp) {
    ob_status_t err =
        ob_blind_decode_json(req->omnibuf_payload, req->omnibuf_payload_len, &resp->json_payload);
    if (err == OB_ERR_NON_FINITE_FLOAT) {
        ob_buf_reset(&resp->json_payload);
        if (req->requested_output_format == CONF_WIRE_FORMAT_JSON) {
            (void)ob_buf_append_str(&resp->json_payload, "{}");
        }
        return;
    }
    if (err != OB_OK) {
        ob_buf_reset(&resp->json_payload);
        resp->parse_error = ob_status_string(err);
    }
}

static void handle_struct(const conf_req_t *req, conf_resp_t *resp) {
    const char *mtype = (req->message_type != NULL) ? req->message_type : "";
    if (strcmp(mtype, "omnibuf.bench.PeerUpdate") == 0) {
        ob_peer_update_t msg;
        ob_status_t err =
            ob_peer_update_decode(req->omnibuf_payload, req->omnibuf_payload_len, &msg);
        if (err != OB_OK) {
            resp->parse_error = ob_status_string(err);
            return;
        }
        err = ob_peer_update_encode(&msg, req->self_describing, &resp->omnibuf_payload);
        ob_peer_update_free(&msg);
        if (err != OB_OK) {
            resp->serialize_error = ob_status_string(err);
        }
        return;
    }
    if (strcmp(mtype, "omnibuf.conformance.TestAllTypes") == 0) {
        ob_test_all_types_t msg;
        ob_status_t err =
            ob_test_all_types_decode(req->omnibuf_payload, req->omnibuf_payload_len, &msg);
        if (err != OB_OK) {
            resp->parse_error = ob_status_string(err);
            return;
        }
        err = ob_test_all_types_encode(&msg, req->self_describing, &resp->omnibuf_payload);
        ob_test_all_types_free(&msg);
        if (err != OB_OK) {
            resp->serialize_error = ob_status_string(err);
        }
        return;
    }
    if (strcmp(mtype, "omnibuf.conformance.TreeNode") == 0) {
        ob_tree_node_t msg;
        ob_status_t err = ob_tree_node_decode(req->omnibuf_payload, req->omnibuf_payload_len, &msg);
        if (err != OB_OK) {
            resp->parse_error = ob_status_string(err);
            return;
        }
        err = ob_tree_node_encode(&msg, req->self_describing, &resp->omnibuf_payload);
        ob_tree_node_free(&msg);
        if (err != OB_OK) {
            resp->serialize_error = ob_status_string(err);
        }
        return;
    }
    if (strcmp(mtype, "omnibuf.conformance.NestedCluster") == 0) {
        ob_nested_cluster_t msg;
        ob_status_t err =
            ob_nested_cluster_decode(req->omnibuf_payload, req->omnibuf_payload_len, &msg);
        if (err != OB_OK) {
            resp->parse_error = ob_status_string(err);
            return;
        }
        err = ob_nested_cluster_encode(&msg, req->self_describing, &resp->omnibuf_payload);
        ob_nested_cluster_free(&msg);
        if (err != OB_OK) {
            resp->serialize_error = ob_status_string(err);
        }
        return;
    }
    resp->skipped = "unsupported message_type in GameMaker struct tier";
}

int main(void) {
    for (;;) {
        uint8_t len_hdr[4];
        size_t got = fread(len_hdr, 1u, 4u, stdin);
        if (got == 0) {
            break;
        }
        if (got != 4u) {
            fprintf(stderr, "conformance-gm: truncated frame header\n");
            return 1;
        }
        uint32_t frame_len = ob_read_u32_le(len_hdr);
        if (frame_len > CONF_MAX_FRAME_BYTES) {
            fprintf(stderr, "conformance-gm: frame exceeds max bytes\n");
            return 1;
        }
        uint8_t *frame_buf = NULL;
        if (frame_len > 0) {
            frame_buf = (uint8_t *)malloc(frame_len);
            if (frame_buf == NULL) {
                fprintf(stderr, "conformance-gm: out of memory\n");
                return 1;
            }
            if (fread(frame_buf, 1u, frame_len, stdin) != frame_len) {
                free(frame_buf);
                fprintf(stderr, "conformance-gm: truncated frame payload\n");
                return 1;
            }
        }

        conf_req_t req;
        conf_resp_t resp;
        memset(&resp, 0, sizeof(resp));
        ob_buf_init(&resp.omnibuf_payload);
        ob_buf_init(&resp.json_payload);

        ob_status_t rerr = decode_conf_req(frame_buf, frame_len, &req);
        free(frame_buf);
        if (rerr != OB_OK) {
            resp.runtime_error = ob_status_string(rerr);
        } else if (req.tier == CONF_TIER_BLIND) {
            handle_blind(&req, &resp);
        } else if (req.tier == CONF_TIER_ANNOTATED_STRUCT) {
            handle_struct(&req, &resp);
        } else {
            resp.skipped = "tier not enabled in omnibuf-gamemaker";
        }
        conf_req_free(&req);

        ob_buf_t out_frame;
        ob_buf_init(&out_frame);
        if (!encode_conf_resp(&resp, &out_frame)) {
            ob_buf_free(&resp.omnibuf_payload);
            ob_buf_free(&resp.json_payload);
            ob_buf_free(&out_frame);
            fprintf(stderr, "conformance-gm: failed to encode response\n");
            return 1;
        }
        ob_buf_free(&resp.omnibuf_payload);
        ob_buf_free(&resp.json_payload);

        uint32_t out_len = (uint32_t)out_frame.len;
        uint8_t out_hdr[4] = {(uint8_t)(out_len & 0xFFu), (uint8_t)((out_len >> 8) & 0xFFu),
                              (uint8_t)((out_len >> 16) & 0xFFu),
                              (uint8_t)((out_len >> 24) & 0xFFu)};
        if (fwrite(out_hdr, 1u, 4u, stdout) != 4u ||
            (out_len > 0 && fwrite(out_frame.data, 1u, out_len, stdout) != out_len)) {
            ob_buf_free(&out_frame);
            fprintf(stderr, "conformance-gm: failed to write response\n");
            return 1;
        }
        fflush(stdout);
        ob_buf_free(&out_frame);
    }
    return 0;
}
