/// @description Single-pass OmniBuf v1 DRAFT-1 encoder with length backpatching and Field #0 support.

/// @function OmniBufEncoder(_initial_capacity)
/// @param {Real} [_initial_capacity=256]
function OmniBufEncoder(_initial_capacity = 256) constructor {
    buf = buffer_create(max(64, _initial_capacity), buffer_grow, 1);
    length = 0;

    /// @function destroy()
    static destroy = function() {
        if (buffer_exists(buf)) {
            buffer_delete(buf);
        }
        length = 0;
    };

    /// @function reset()
    static reset = function() {
        buffer_seek(buf, buffer_seek_start, 0);
        length = 0;
    };

    /// @function tell()
    /// @return {Real}
    static tell = function() {
        return buffer_tell(buf);
    };

    /// @function finish_buffer()
    /// @return {Id.Buffer} Tightly sized copy of the encoded OmniBuf bytes
    static finish_buffer = function() {
        var _sz = buffer_tell(buf);
        length = _sz;
        var _out = buffer_create(max(1, _sz), buffer_fixed, 1);
        if (_sz > 0) {
            buffer_copy(buf, 0, _sz, _out, 0);
        }
        buffer_seek(_out, buffer_seek_start, 0);
        return _out;
    };

    /// @function begin_container()
    /// @return {Real} Offset of the 2-byte length placeholder
    static begin_container = function() {
        var _pos = buffer_tell(buf);
        buffer_write(buf, buffer_u8, 0);
        buffer_write(buf, buffer_u8, 0);
        return _pos;
    };

    /// @function end_container(_len_pos)
    /// @param {Real} _len_pos
    static end_container = function(_len_pos) {
        var _end_pos = buffer_tell(buf);
        var _body_len = _end_pos - (_len_pos + 2);
        if (_body_len <= 16383) {
            var _w2 = (_body_len << 2) | 2;
            buffer_poke(buf, _len_pos, buffer_u8, _w2 & 0xFF);
            buffer_poke(buf, _len_pos + 1, buffer_u8, (_w2 >> 8) & 0xFF);
            return;
        }
        var _hdr_buf = buffer_create(9, buffer_fixed, 1);
        var _hdr_len = omnibuf_write_varint(_hdr_buf, int64(_body_len));
        var _shift = _hdr_len - 2;

        /* Copy body to a temporary slice, shift right, and write the real header. */
        var _body_copy = buffer_create(_body_len, buffer_fixed, 1);
        buffer_copy(buf, _len_pos + 2, _body_len, _body_copy, 0);
        var _new_end = _end_pos + _shift;
        if (buffer_get_size(buf) < _new_end) {
            buffer_resize(buf, _new_end);
        }
        buffer_copy(_hdr_buf, 0, _hdr_len, buf, _len_pos);
        buffer_copy(_body_copy, 0, _body_len, buf, _len_pos + _hdr_len);
        buffer_seek(buf, buffer_seek_start, _new_end);

        buffer_delete(_body_copy);
        buffer_delete(_hdr_buf);
    };

    /// @function write_uint(_field_num, _val)
    static write_uint = function(_field_num, _val) {
        omnibuf_write_tag(buf, _field_num, OMNIBUF_WIRE_UINT);
        omnibuf_write_varint(buf, int64(_val));
    };

    /// @function write_sint(_field_num, _val)
    static write_sint = function(_field_num, _val) {
        omnibuf_write_tag(buf, _field_num, OMNIBUF_WIRE_SINT);
        omnibuf_write_varint(buf, omnibuf_zigzag_encode(int64(_val)));
    };

    /// @function write_bool(_field_num, _val)
    static write_bool = function(_field_num, _val) {
        var _wt = _val ? OMNIBUF_WIRE_BOOL_TRUE : OMNIBUF_WIRE_BOOL_FALSE;
        omnibuf_write_tag(buf, _field_num, _wt);
    };

    /// @function write_f32(_field_num, _val)
    static write_f32 = function(_field_num, _val) {
        omnibuf_write_tag(buf, _field_num, OMNIBUF_WIRE_FLOAT32);
        buffer_write(buf, buffer_f32, _val);
    };

    /// @function write_f64(_field_num, _val)
    static write_f64 = function(_field_num, _val) {
        omnibuf_write_tag(buf, _field_num, OMNIBUF_WIRE_FLOAT64);
        buffer_write(buf, buffer_f64, _val);
    };

    /// @function write_fixed32(_field_num, _val)
    static write_fixed32 = function(_field_num, _val) {
        omnibuf_write_tag(buf, _field_num, OMNIBUF_WIRE_FIXED32);
        buffer_write(buf, buffer_u32, _val);
    };

    /// @function write_fixed64(_field_num, _val)
    static write_fixed64 = function(_field_num, _val) {
        omnibuf_write_tag(buf, _field_num, OMNIBUF_WIRE_FIXED64);
        buffer_write(buf, buffer_u64, int64(_val));
    };

    /// @function write_string_payload(_str)
    static write_string_payload = function(_str) {
        var _byte_len = string_byte_length(_str);
        omnibuf_write_varint(buf, int64(_byte_len));
        if (_byte_len > 0) {
            buffer_write(buf, buffer_text, _str);
        }
    };

    /// @function write_string(_field_num, _str)
    static write_string = function(_field_num, _str) {
        omnibuf_write_tag(buf, _field_num, OMNIBUF_WIRE_STRING);
        write_string_payload(_str);
    };

    /// @function write_bytes(_field_num, _src_buf, _offset, _len)
    static write_bytes = function(_field_num, _src_buf, _offset, _len) {
        omnibuf_write_tag(buf, _field_num, OMNIBUF_WIRE_BYTES);
        omnibuf_write_varint(buf, int64(_len));
        if (_len > 0) {
            var _pos = buffer_tell(buf);
            var _need = _pos + _len;
            if (buffer_get_size(buf) < _need) {
                buffer_resize(buf, _need);
            }
            buffer_copy(_src_buf, _offset, _len, buf, _pos);
            buffer_seek(buf, buffer_seek_start, _need);
        }
    };

    /// @function write_field0_schema(_type_name, _field_entries)
    /// @param {String} _type_name
    /// @param {Array<Struct>} _field_entries Array of { num: real, name: string }
    static write_field0_schema = function(_type_name, _field_entries) {
        buffer_write(buf, buffer_u8, OMNIBUF_FIELD0_TAG_BYTE);
        var _f0_lp = begin_container();

        if (_type_name != "") {
            /* Field #1: type_name (WireString) -> tag (1<<4)|10 = 26 -> 0x35 */
            buffer_write(buf, buffer_u8, 0x35);
            write_string_payload(_type_name);
        }

        var _n = array_length(_field_entries);
        if (_n > 0) {
            /* Field #2: fields map<uint32, string> -> tag (2<<4)|14 = 46 -> 0x5D */
            buffer_write(buf, buffer_u8, 0x5D);
            var _map_lp = begin_container();
            buffer_write(buf, buffer_u8, OMNIBUF_WIRE_UINT);
            buffer_write(buf, buffer_u8, OMNIBUF_WIRE_STRING);
            omnibuf_write_varint(buf, int64(_n));
            for (var _i = 0; _i < _n; _i++) {
                var _e = _field_entries[_i];
                omnibuf_write_varint(buf, int64(_e.num));
                write_string_payload(_e.name);
            }
            end_container(_map_lp);
        }

        end_container(_f0_lp);
    };

    /// @function write_string_map(_field_num, _val_wt, _struct_map)
    /// @param {Real} _field_num
    /// @param {Real} _val_wt
    /// @param {Struct} _struct_map
    static write_string_map = function(_field_num, _val_wt, _struct_map) {
        var _keys = struct_get_names(_struct_map);
        /* Sort keys in canonical UTF-8 byte order for deterministic encoding. */
        array_sort(_keys, function(_a, _b) {
            var _la = string_byte_length(_a);
            var _lb = string_byte_length(_b);
            var _m = min(_la, _lb);
            for (var _i = 1; _i <= _m; _i++) {
                var _ba = string_byte_at(_a, _i);
                var _bb = string_byte_at(_b, _i);
                if (_ba != _bb) {
                    return _ba - _bb;
                }
            }
            return _la - _lb;
        });

        omnibuf_write_tag(buf, _field_num, OMNIBUF_WIRE_MAP);
        var _lp = begin_container();
        buffer_write(buf, buffer_u8, OMNIBUF_WIRE_STRING);
        buffer_write(buf, buffer_u8, _val_wt);
        var _count = array_length(_keys);
        omnibuf_write_varint(buf, int64(_count));
        for (var _i = 0; _i < _count; _i++) {
            var _k = _keys[_i];
            var _v = struct_get(_struct_map, _k);
            write_string_payload(_k);
            switch (_val_wt) {
                case OMNIBUF_WIRE_UINT:
                    omnibuf_write_varint(buf, int64(_v));
                    break;
                case OMNIBUF_WIRE_SINT:
                    omnibuf_write_varint(buf, omnibuf_zigzag_encode(int64(_v)));
                    break;
                case OMNIBUF_WIRE_BOOL_FALSE:
                    buffer_write(buf, buffer_u8, _v ? 1 : 0);
                    break;
                case OMNIBUF_WIRE_FLOAT64:
                    buffer_write(buf, buffer_f64, _v);
                    break;
                case OMNIBUF_WIRE_STRING:
                    write_string_payload(string(_v));
                    break;
                default:
                    omnibuf_write_varint(buf, int64(_v));
                    break;
            }
        }
        end_container(_lp);
    };
}
